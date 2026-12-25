#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;

using namespace vw;

TEST_CASE(
    "a longer frame gives streaming a proportional share", "[core][budget]"
) {
    CHECK(streaming_pace(1.0F) == 1.0F);
    CHECK(streaming_pace(2.0F * streaming_pace_frame_ms) == 2.0F);
    CHECK(streaming_pace(1000.0F) == streaming_pace_most);

    frame_budget budget;
    budget.start(2.0F, 3.0F);
    CHECK(budget.pace() == 3.0F);
    CHECK(budget.left() == std::chrono::milliseconds{6});
    budget.start(2.0F);
    CHECK(budget.pace() == 1.0F);
    CHECK(budget.left() == std::chrono::milliseconds{2});
}

TEST_CASE(
    "a budget nobody started never runs out", "[core][budget]"
) {
    frame_budget budget;
    REQUIRE(budget.has_time());

    budget_slice slice{budget, 1000.0F};
    slice.done_one();
    REQUIRE_FALSE(slice.exhausted());
}

TEST_CASE(
    "a slice always allows its first unit, even with no time at all", "[core][budget]"
) {
    frame_budget budget;
    budget.start(0.0F);
    REQUIRE_FALSE(budget.has_time());

    budget_slice slice{budget, 0.0F};
    REQUIRE_FALSE(slice.worked());
    REQUIRE_FALSE(slice.exhausted());

    slice.done_one();
    REQUIRE(slice.worked());
    REQUIRE(slice.exhausted());
}

TEST_CASE(
    "a slice stops when the frame runs out, however much of its own time is left", "[core][budget]"
) {
    frame_budget budget;
    budget.start(0.0F);

    budget_slice slice{budget, 1000.0F};
    slice.done_one();
    REQUIRE(slice.exhausted());
}

TEST_CASE(
    "a slice stops when its own time runs out, however much the frame has left", "[core][budget]"
) {
    frame_budget budget;
    budget.start(1000.0F);
    REQUIRE(budget.has_time());

    budget_slice slice{budget, 0.0F};
    slice.done_one();
    REQUIRE(slice.exhausted());
}

TEST_CASE(
    "starting the budget again gives the next frame its time back", "[core][budget]"
) {
    frame_budget budget;
    budget.start(0.0F);
    REQUIRE_FALSE(budget.has_time());

    budget.start(1000.0F);
    REQUIRE(budget.has_time());
}

TEST_CASE(
    "a slice charges the frame for the time it worked", "[core][budget]"
) {
    frame_budget budget;
    budget.start(1000.0F);
    {
        budget_slice slice{budget, 1000.0F};
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        slice.done_one();
    }
    REQUIRE(budget.spent_ms() >= 2.0F);
    REQUIRE(budget.has_time());
}

TEST_CASE(
    "time between slices is not loading work", "[core][budget]"
) {
    frame_budget budget;
    budget.start(5.0F);
    {
        budget_slice slice{budget, 1000.0F};
        slice.done_one();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));

    budget_slice later{budget, 1000.0F};
    later.done_one();
    REQUIRE(budget.has_time());
    REQUIRE_FALSE(later.exhausted());
}

TEST_CASE(
    "a later slice only gets what earlier ones left", "[core][budget]"
) {
    frame_budget budget;
    budget.start(2.0F);
    {
        budget_slice slice{budget, 1000.0F};
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
        slice.done_one();
    }
    REQUIRE_FALSE(budget.has_time());

    budget_slice later{budget, 1000.0F};
    REQUIRE_FALSE(later.exhausted());
    later.done_one();
    REQUIRE(later.exhausted());
}
