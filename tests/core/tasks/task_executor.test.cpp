#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using vw::int32;
using vw::task_error;
using vw::task_executor;
using vw::uint32;

namespace {

using job = std::function<void(uint32)>;

using job_group = vw::task_group<job>;

auto run_job(
    uint32 worker, job& work
) -> void {
    work(worker);
}

struct counted_delete {
    auto operator()(
        uint32* value
    ) const -> void {
        delete value;
        released->fetch_add(1);
    }

    std::atomic<uint32>* released;
};

struct held_job {
    std::unique_ptr<uint32, counted_delete> value;
};

}  // namespace

TEST_CASE(
    "every submitted task runs exactly once", "[tasks]"
) {
    task_executor tasks{4};
    constexpr uint32 count = 256;
    std::array<std::atomic<uint32>, count> visits{};
    job_group group{tasks, run_job};

    for (uint32 index = 0; index < count; ++index) {
        REQUIRE(group.submit([&visits, index](uint32) { visits[index].fetch_add(1); }));
    }
    group.wait();

    for (const auto& visited : visits) {
        REQUIRE(visited.load() == 1);
    }
}

TEST_CASE(
    "the worker index stays inside the pool", "[tasks]"
) {
    constexpr int32 workers = 3;
    task_executor tasks{workers};
    std::atomic<uint32> seen{0};
    job_group group{tasks, run_job};

    for (uint32 index = 0; index < 64; ++index) {
        REQUIRE(group.submit([&seen](uint32 worker) {
            if (worker < static_cast<uint32>(workers)) {
                seen.fetch_add(1);
            }
        }));
    }
    group.wait();

    REQUIRE(seen.load() == 64);
    REQUIRE(tasks.get_stats().workers == static_cast<uint32>(workers));
}

TEST_CASE(
    "a flooded task group does not starve another group", "[tasks]"
) {
    task_executor tasks{1};
    constexpr uint32 count = 64;
    std::atomic<uint32> ran{0};
    std::atomic<uint32> seen{count};
    std::promise<void> release;
    const auto gate = release.get_future().share();
    std::promise<void> started;
    auto started_future = started.get_future();
    job_group flooded{tasks, run_job};
    job_group other{tasks, run_job};

    bool accepted =
        flooded
            .submit([&started, gate](uint32) {
                started.set_value();
                gate.wait();
            })
            .has_value();
    const bool running =
        started_future.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    for (uint32 index = 0; index < count; ++index) {
        accepted &= flooded.submit([&ran](uint32) { ran.fetch_add(1); }).has_value();
    }
    accepted &= other.submit([&ran, &seen](uint32) { seen.store(ran.load()); }).has_value();
    release.set_value();
    other.wait();
    flooded.wait();

    REQUIRE(accepted);
    REQUIRE(running);
    REQUIRE(seen.load() == 0);
    REQUIRE(ran.load() == count);
}

TEST_CASE(
    "waiting for one task group ignores another group", "[tasks]"
) {
    task_executor tasks{2};
    std::promise<void> release;
    const auto gate = release.get_future().share();
    std::promise<void> completed;
    auto completed_future = completed.get_future();
    job_group blocked{tasks, run_job};
    job_group free{tasks, run_job};

    const bool first  = blocked.submit([gate](uint32) { gate.wait(); }).has_value();
    const bool second = free.submit([&completed](uint32) { completed.set_value(); }).has_value();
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
    REQUIRE(free.submit([](uint32) {}));
    free.wait();
}

TEST_CASE(
    "closing a task group rejects further submissions", "[tasks]"
) {
    task_executor tasks{2};
    std::atomic<uint32> ran{0};
    job_group group{tasks, run_job};

    REQUIRE(group.submit([&ran](uint32) { ran.fetch_add(1); }));
    group.close();
    group.close();
    const auto rejected = group.submit([&ran](uint32) { ran.fetch_add(1); });
    group.wait();

    REQUIRE_FALSE(rejected);
    REQUIRE(rejected.error() == task_error::closed_group);
    REQUIRE(ran.load() == 1);
}

TEST_CASE(
    "task group destruction finishes accepted work and releases captures", "[tasks]"
) {
    task_executor tasks{2};
    std::atomic<uint32> ran{0};
    std::atomic<uint32> released{0};

    {
        vw::task_group<held_job> group{
            tasks, [&ran](uint32, held_job& work) {
                if (*work.value < 128) {
                    ran.fetch_add(1);
                }
            }
        };
        for (uint32 index = 0; index < 128; ++index) {
            REQUIRE(group.submit(
                held_job{std::unique_ptr<uint32, counted_delete>{
                    new uint32{index}, counted_delete{&released}
                }}
            ));
        }
    }

    REQUIRE(ran.load() == 128);
    REQUIRE(released.load() == 128);
    REQUIRE(tasks.get_stats().queued == 0);
    REQUIRE(tasks.get_stats().running == 0);
}

TEST_CASE(
    "task statistics count running queued and peak work", "[tasks]"
) {
    task_executor tasks{1};
    std::promise<void> release;
    const auto gate = release.get_future().share();
    std::promise<void> started;
    auto started_future = started.get_future();
    job_group group{tasks, run_job};

    bool accepted =
        group
            .submit([gate, &started](uint32) {
                started.set_value();
                gate.wait();
            })
            .has_value();
    const bool running =
        started_future.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    for (uint32 index = 0; index < 8; ++index) {
        accepted &= group.submit([](uint32) {}).has_value();
    }
    const auto queued = group.get_stats();
    const auto total  = tasks.get_stats();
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
    "task group limits preserve workers for other groups", "[tasks]"
) {
    task_executor tasks{2};
    std::promise<void> release;
    const auto gate = release.get_future().share();
    std::promise<void> started;
    auto started_future = started.get_future();
    std::promise<void> other_ran;
    auto other_future = other_ran.get_future();
    job_group limited{tasks, run_job, 1};
    job_group other{tasks, run_job};

    bool accepted =
        limited
            .submit([gate, &started](uint32) {
                started.set_value();
                gate.wait();
            })
            .has_value();
    const bool running =
        started_future.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    accepted &= limited.submit([](uint32) {}).has_value();
    accepted &= other.submit([&other_ran](uint32) { other_ran.set_value(); }).has_value();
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
    "task worker counts are bounded for automatic negative and large requests", "[tasks]"
) {
    for (const int32 requested :
         {0, -1, std::numeric_limits<int32>::min(), 1, 2, std::numeric_limits<int32>::max()}) {
        CAPTURE(requested);
        task_executor tasks{requested};
        const auto workers = tasks.get_stats().workers;
        REQUIRE(workers >= 1);
        REQUIRE(workers <= 32);
        if (requested > 0) {
            REQUIRE(workers == static_cast<uint32>(std::min(requested, int32{32})));
        }
    }
}

TEST_CASE(
    "closing a task group accounts for concurrent accepted submissions", "[tasks]"
) {
    task_executor tasks{2};
    std::atomic<uint32> ran{0};
    std::atomic<uint32> accepted{0};
    std::barrier rendezvous{2};
    job_group group{tasks, run_job};

    std::jthread producer{[&] {
        for (uint32 index = 0; index < 256; ++index) {
            if (index == 128) {
                rendezvous.arrive_and_wait();
            }
            if (group.submit([&ran](uint32) { ran.fetch_add(1); })) {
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
    "destroyed task groups do not affect remaining group scheduling", "[tasks]"
) {
    task_executor tasks{1};
    std::atomic<uint32> ran{0};
    job_group first{tasks, run_job};
    auto middle = std::make_unique<job_group>(tasks, run_job);
    job_group last{tasks, run_job};

    REQUIRE(middle->submit([&ran](uint32) { ran.fetch_add(1); }));
    middle.reset();
    job_group added{tasks, run_job};
    REQUIRE(added.submit([&ran](uint32) { ran.fetch_add(1); }));
    REQUIRE(last.submit([&ran](uint32) { ran.fetch_add(1); }));
    REQUIRE(first.submit([&ran](uint32) { ran.fetch_add(1); }));
    first.wait();
    last.wait();
    added.wait();

    REQUIRE(ran.load() == 4);
}

TEST_CASE(
    "a task group without a handler is rejected and never joins the pool", "[tasks]"
) {
    task_executor tasks{1};

    REQUIRE_THROWS_AS(job_group(tasks, job_group::handler{}), std::invalid_argument);

    std::atomic<uint32> ran{0};
    job_group group{tasks, run_job};
    REQUIRE(group.submit([&ran](uint32) { ran.fetch_add(1); }));
    group.wait();

    REQUIRE(ran.load() == 1);
}
