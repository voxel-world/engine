#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.runtime.jobs;

using vw::int32;
using vw::job;
using vw::job_error;
using vw::job_group;
using vw::job_system;
using vw::uint32;

TEST_CASE(
    "every submitted job runs exactly once", "[jobs]"
) {
    job_system jobs{4};
    constexpr uint32 count = 256;
    std::array<std::atomic<uint32>, count> visits{};
    job_group group{jobs};

    for (uint32 index = 0; index < count; ++index) {
        REQUIRE(jobs.submit(group, [&visits, index](uint32) { visits[index].fetch_add(1); }));
    }
    group.wait();

    for (const auto& visited : visits) {
        REQUIRE(visited.load() == 1);
    }
}

TEST_CASE(
    "the worker index stays inside the pool", "[jobs]"
) {
    constexpr int32 workers = 3;
    job_system jobs{workers};
    std::atomic<uint32> seen{0};
    job_group group{jobs};

    for (uint32 index = 0; index < 64; ++index) {
        REQUIRE(jobs.submit(group, [&seen](uint32 worker) {
            if (worker < static_cast<uint32>(workers)) {
                seen.fetch_add(1);
            }
        }));
    }
    group.wait();

    REQUIRE(seen.load() == 64);
    REQUIRE(jobs.get_stats().workers == static_cast<uint32>(workers));
}

TEST_CASE(
    "a flooded job group does not starve another group", "[jobs]"
) {
    job_system jobs{1};
    constexpr uint32 count = 64;
    std::atomic<uint32> ran{0};
    std::atomic<uint32> seen{count};
    std::promise<void> release;
    const auto gate = release.get_future().share();
    std::promise<void> started;
    auto started_future = started.get_future();
    job_group flooded{jobs};
    job_group other{jobs};

    bool accepted =
        jobs.submit(
                flooded, [&started, gate](uint32) {
                    started.set_value();
                    gate.wait();
                }
        ).has_value();
    const bool running =
        started_future.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    for (uint32 index = 0; index < count; ++index) {
        accepted &= jobs.submit(flooded, [&ran](uint32) { ran.fetch_add(1); }).has_value();
    }
    accepted &= jobs.submit(other, [&ran, &seen](uint32) { seen.store(ran.load()); }).has_value();
    release.set_value();
    other.wait();
    flooded.wait();

    REQUIRE(accepted);
    REQUIRE(running);
    REQUIRE(seen.load() == 0);
    REQUIRE(ran.load() == count);
}

TEST_CASE(
    "waiting for one job group ignores another group", "[jobs]"
) {
    job_system jobs{2};
    std::promise<void> release;
    const auto gate = release.get_future().share();
    std::promise<void> completed;
    auto completed_future = completed.get_future();
    job_group blocked{jobs};
    job_group free{jobs};

    const bool first = jobs.submit(blocked, [gate](uint32) { gate.wait(); }).has_value();
    const bool second =
        jobs.submit(free, [&completed](uint32) { completed.set_value(); }).has_value();
    const bool ran =
        completed_future.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    if (ran) {
        free.wait();
    }
    const auto outstanding = blocked.get_stats();
    release.set_value();
    blocked.wait();
    free.wait();

    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(ran);
    REQUIRE(outstanding.queued + outstanding.running == 1);
    REQUIRE(jobs.submit(free, [](uint32) {}));
    free.wait();
}

TEST_CASE(
    "closing a job group rejects further submissions", "[jobs]"
) {
    job_system jobs{2};
    std::atomic<uint32> ran{0};
    job_group group{jobs};

    REQUIRE(jobs.submit(group, [&ran](uint32) { ran.fetch_add(1); }));
    group.close();
    group.close();
    const auto rejected = jobs.submit(group, [&ran](uint32) { ran.fetch_add(1); });
    group.wait();

    REQUIRE_FALSE(rejected);
    REQUIRE(rejected.error() == job_error::closed_group);
    REQUIRE(ran.load() == 1);
}

TEST_CASE(
    "job group destruction finishes accepted work and releases captures", "[jobs]"
) {
    job_system jobs{2};
    std::atomic<uint32> ran{0};
    std::atomic<uint32> released{0};

    {
        job_group group{jobs};
        for (uint32 index = 0; index < 128; ++index) {
            const auto deleter = [&released](uint32* value) {
                delete value;
                released.fetch_add(1);
            };
            std::unique_ptr<uint32, decltype(deleter)> held{new uint32{index}, deleter};
            REQUIRE(jobs.submit(group, [held = std::move(held), &ran](uint32) {
                if (*held < 128) {
                    ran.fetch_add(1);
                }
            }));
        }
    }

    REQUIRE(ran.load() == 128);
    REQUIRE(released.load() == 128);
    REQUIRE(jobs.get_stats().queued == 0);
    REQUIRE(jobs.get_stats().running == 0);
}

TEST_CASE(
    "job statistics count running queued and peak work", "[jobs]"
) {
    job_system jobs{1};
    std::promise<void> release;
    const auto gate = release.get_future().share();
    std::promise<void> started;
    auto started_future = started.get_future();
    job_group group{jobs};

    bool accepted =
        jobs.submit(
                group, [gate, &started](uint32) {
                    started.set_value();
                    gate.wait();
                }
        ).has_value();
    const bool running =
        started_future.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    for (uint32 index = 0; index < 8; ++index) {
        accepted &= jobs.submit(group, [](uint32) {}).has_value();
    }
    const auto queued = group.get_stats();
    const auto total  = jobs.get_stats();
    release.set_value();
    group.wait();
    const auto drained = group.get_stats();

    REQUIRE(accepted);
    REQUIRE(running);
    REQUIRE(queued.queued == 8);
    REQUIRE(queued.running == 1);
    REQUIRE(queued.peak == 9);
    REQUIRE(total.queued == queued.queued);
    REQUIRE(total.running == queued.running);
    REQUIRE(total.peak == queued.peak);
    REQUIRE(drained.queued == 0);
    REQUIRE(drained.running == 0);
    REQUIRE(drained.peak == 9);
}

TEST_CASE(
    "job group limits preserve workers for other groups", "[jobs]"
) {
    job_system jobs{2};
    std::promise<void> release;
    const auto gate = release.get_future().share();
    std::promise<void> started;
    auto started_future = started.get_future();
    std::promise<void> other_ran;
    auto other_future = other_ran.get_future();
    job_group limited{jobs, 1};
    job_group other{jobs};

    bool accepted =
        jobs.submit(
                limited, [gate, &started](uint32) {
                    started.set_value();
                    gate.wait();
                }
        ).has_value();
    const bool running =
        started_future.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    accepted &= jobs.submit(limited, [](uint32) {}).has_value();
    accepted &= jobs.submit(other, [&other_ran](uint32) { other_ran.set_value(); }).has_value();
    const bool independent =
        other_future.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    const auto held = limited.get_stats();
    release.set_value();
    limited.wait();
    other.wait();

    REQUIRE(accepted);
    REQUIRE(running);
    REQUIRE(independent);
    REQUIRE(held.running == 1);
    REQUIRE(held.queued == 1);
}

TEST_CASE(
    "job submission rejects empty work and foreign groups", "[jobs]"
) {
    job_system jobs{1};
    job_system other{1};
    job_group group{jobs};

    const auto empty   = jobs.submit(group, job{});
    const auto foreign = other.submit(group, [](uint32) {});

    REQUIRE_FALSE(empty);
    REQUIRE(empty.error() == job_error::empty_job);
    REQUIRE_FALSE(foreign);
    REQUIRE(foreign.error() == job_error::foreign_group);
    REQUIRE(jobs.get_stats().peak == 0);
    REQUIRE(other.get_stats().peak == 0);
}

TEST_CASE(
    "job worker counts are bounded for automatic negative and large requests", "[jobs]"
) {
    for (const int32 requested :
         {0, -1, std::numeric_limits<int32>::min(), 1, 2, std::numeric_limits<int32>::max()}) {
        CAPTURE(requested);
        job_system jobs{requested};
        const auto workers = jobs.get_stats().workers;
        REQUIRE(workers >= 1);
        REQUIRE(workers <= 32);
        if (requested > 0) {
            REQUIRE(workers == static_cast<uint32>(std::min(requested, int32{32})));
        }
    }
}

TEST_CASE(
    "closing a job group accounts for concurrent accepted submissions", "[jobs]"
) {
    job_system jobs{2};
    std::atomic<uint32> ran{0};
    std::atomic<uint32> accepted{0};
    std::barrier rendezvous{2};
    job_group group{jobs};

    std::jthread producer{[&] {
        for (uint32 index = 0; index < 256; ++index) {
            if (index == 128) {
                rendezvous.arrive_and_wait();
            }
            if (jobs.submit(group, [&ran](uint32) { ran.fetch_add(1); })) {
                accepted.fetch_add(1);
            }
        }
    }};
    rendezvous.arrive_and_wait();
    group.close();
    producer.join();
    group.wait();

    REQUIRE(ran.load() == accepted.load());
    REQUIRE(accepted.load() >= 128);
    REQUIRE(group.get_stats().queued == 0);
    REQUIRE(group.get_stats().running == 0);
}

TEST_CASE(
    "destroyed job groups do not affect remaining group scheduling", "[jobs]"
) {
    job_system jobs{1};
    std::atomic<uint32> ran{0};
    job_group first{jobs};
    auto middle = std::make_unique<job_group>(jobs);
    job_group last{jobs};

    REQUIRE(jobs.submit(*middle, [&ran](uint32) { ran.fetch_add(1); }));
    middle.reset();
    job_group added{jobs};
    REQUIRE(jobs.submit(added, [&ran](uint32) { ran.fetch_add(1); }));
    REQUIRE(jobs.submit(last, [&ran](uint32) { ran.fetch_add(1); }));
    REQUIRE(jobs.submit(first, [&ran](uint32) { ran.fetch_add(1); }));
    first.wait();
    last.wait();
    added.wait();

    REQUIRE(ran.load() == 4);
}
