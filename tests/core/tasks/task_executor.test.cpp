#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using vw::int32;
using vw::task;
using vw::task_error;
using vw::task_executor;
using vw::task_group;
using vw::uint32;

TEST_CASE(
    "every submitted task runs exactly once", "[tasks]"
) {
    task_executor tasks{4};
    constexpr uint32 count = 256;
    std::array<std::atomic<uint32>, count> visits{};
    task_group group{tasks};

    for (uint32 index = 0; index < count; ++index) {
        REQUIRE(tasks.submit(group, [&visits, index](uint32) { visits[index].fetch_add(1); }));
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
    task_group group{tasks};

    for (uint32 index = 0; index < 64; ++index) {
        REQUIRE(tasks.submit(group, [&seen](uint32 worker) {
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
    task_group flooded{tasks};
    task_group other{tasks};

    bool accepted =
        tasks
            .submit(
                flooded,
                [&started, gate](uint32) {
                    started.set_value();
                    gate.wait();
                }
            )
            .has_value();
    const bool running =
        started_future.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    for (uint32 index = 0; index < count; ++index) {
        accepted &= tasks.submit(flooded, [&ran](uint32) { ran.fetch_add(1); }).has_value();
    }
    accepted &= tasks.submit(other, [&ran, &seen](uint32) { seen.store(ran.load()); }).has_value();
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
    task_group blocked{tasks};
    task_group free{tasks};

    const bool first = tasks.submit(blocked, [gate](uint32) { gate.wait(); }).has_value();
    const bool second =
        tasks.submit(free, [&completed](uint32) { completed.set_value(); }).has_value();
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
    REQUIRE(tasks.submit(free, [](uint32) {}));
    free.wait();
}

TEST_CASE(
    "closing a task group rejects further submissions", "[tasks]"
) {
    task_executor tasks{2};
    std::atomic<uint32> ran{0};
    task_group group{tasks};

    REQUIRE(tasks.submit(group, [&ran](uint32) { ran.fetch_add(1); }));
    group.close();
    group.close();
    const auto rejected = tasks.submit(group, [&ran](uint32) { ran.fetch_add(1); });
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
        task_group group{tasks};
        for (uint32 index = 0; index < 128; ++index) {
            const auto deleter = [&released](uint32* value) {
                delete value;
                released.fetch_add(1);
            };
            std::unique_ptr<uint32, decltype(deleter)> held{new uint32{index}, deleter};
            REQUIRE(tasks.submit(group, [held = std::move(held), &ran](uint32) {
                if (*held < 128) {
                    ran.fetch_add(1);
                }
            }));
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
    task_group group{tasks};

    bool accepted =
        tasks
            .submit(
                group,
                [gate, &started](uint32) {
                    started.set_value();
                    gate.wait();
                }
            )
            .has_value();
    const bool running =
        started_future.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    for (uint32 index = 0; index < 8; ++index) {
        accepted &= tasks.submit(group, [](uint32) {}).has_value();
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
    task_group limited{tasks, 1};
    task_group other{tasks};

    bool accepted =
        tasks
            .submit(
                limited,
                [gate, &started](uint32) {
                    started.set_value();
                    gate.wait();
                }
            )
            .has_value();
    const bool running =
        started_future.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    accepted &= tasks.submit(limited, [](uint32) {}).has_value();
    accepted &= tasks.submit(other, [&other_ran](uint32) { other_ran.set_value(); }).has_value();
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
    "task submission rejects empty work and foreign groups", "[tasks]"
) {
    task_executor tasks{1};
    task_executor other{1};
    task_group group{tasks};

    void (*const none)(uint32) = nullptr;
    const auto empty           = tasks.submit(group, task{});
    const auto null_function   = tasks.submit(group, none);
    const auto foreign         = other.submit(group, [](uint32) {});

    REQUIRE_FALSE(empty);
    REQUIRE(empty.error() == task_error::empty_task);
    REQUIRE_FALSE(null_function);
    REQUIRE(null_function.error() == task_error::empty_task);
    REQUIRE_FALSE(foreign);
    REQUIRE(foreign.error() == task_error::foreign_group);
    REQUIRE(tasks.get_stats().peak == 0);
    REQUIRE(other.get_stats().peak == 0);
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
    task_group group{tasks};

    std::jthread producer{[&] {
        for (uint32 index = 0; index < 256; ++index) {
            if (index == 128) {
                rendezvous.arrive_and_wait();
            }
            if (tasks.submit(group, [&ran](uint32) { ran.fetch_add(1); })) {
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
    task_group first{tasks};
    auto middle = std::make_unique<task_group>(tasks);
    task_group last{tasks};

    REQUIRE(tasks.submit(*middle, [&ran](uint32) { ran.fetch_add(1); }));
    middle.reset();
    task_group added{tasks};
    REQUIRE(tasks.submit(added, [&ran](uint32) { ran.fetch_add(1); }));
    REQUIRE(tasks.submit(last, [&ran](uint32) { ran.fetch_add(1); }));
    REQUIRE(tasks.submit(first, [&ran](uint32) { ran.fetch_add(1); }));
    first.wait();
    last.wait();
    added.wait();

    REQUIRE(ran.load() == 4);
}
