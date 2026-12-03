#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using namespace vw;

TEST_CASE(
    "an executor runs independently of a world or application host", "[tasks][core]"
) {
    task_executor executor{2};
    REQUIRE(executor.get_stats().workers == 2);

    std::atomic<uint32> completed = 0;
    task_group<std::function<void()>> group{
        executor, [](uint32, std::function<void()>& work) { work(); }
    };
    for (uint32 i = 0; i < 64; ++i) {
        REQUIRE(group.submit([&completed] { completed.fetch_add(1, std::memory_order_relaxed); }));
    }
    group.wait();
    REQUIRE(completed.load(std::memory_order_relaxed) == 64);
}

TEST_CASE(
    "stopping an application does not stop its borrowed task executor", "[tasks][core]"
) {
    task_executor executor{1};
    std::stop_source application;
    REQUIRE_FALSE(application.stop_requested());
    std::thread requester{[&application] { application.request_stop(); }};
    requester.join();
    REQUIRE(application.stop_requested());
    std::atomic_bool completed = false;
    task_group<std::function<void()>> group{
        executor, [](uint32, std::function<void()>& work) { work(); }
    };
    REQUIRE(group.submit([&completed] { completed.store(true, std::memory_order_relaxed); }));
    group.wait();
    REQUIRE(completed.load(std::memory_order_relaxed));
}
