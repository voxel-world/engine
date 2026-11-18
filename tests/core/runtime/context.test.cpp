#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using namespace vw;

TEST_CASE(
    "a core runtime executes work without a world", "[runtime][core]"
) {
    runtime::context context{runtime::config{.workers = 2}};
    REQUIRE(context.get_jobs().get_stats().workers == 2);

    std::atomic<uint32> completed = 0;
    job_group group{context.get_jobs()};
    for (uint32 i = 0; i < 64; ++i) {
        REQUIRE(context.get_jobs().submit(group, [&completed](uint32) {
            completed.fetch_add(1, std::memory_order_relaxed);
        }));
    }
    group.wait();
    REQUIRE(completed.load(std::memory_order_relaxed) == 64);
}

TEST_CASE(
    "a core runtime accepts stop requests from another thread", "[runtime][core]"
) {
    runtime::context context{runtime::config{.workers = 1}};
    REQUIRE_FALSE(context.stop_requested());

    std::thread requester{[&context] {
        context.request_stop();
        context.request_stop();
    }};
    requester.join();
    REQUIRE(context.stop_requested());

    std::atomic_bool completed = false;
    job_group group{context.get_jobs()};
    REQUIRE(context.get_jobs().submit(group, [&completed](uint32) {
        completed.store(true, std::memory_order_relaxed);
    }));
    group.wait();
    REQUIRE(completed.load(std::memory_order_relaxed));
}
