#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;

using namespace vw;

TEST_CASE("a budget nobody started never runs out", "[core][budget]") {
    const frame_budget budget;
    REQUIRE(budget.has_time());

    budget_slice slice{budget, 1000.0F};
    slice.done_one();
    REQUIRE_FALSE(slice.exhausted());
}

TEST_CASE("a slice always allows its first unit, even with no time at all", "[core][budget]") {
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

TEST_CASE("a slice stops when the frame runs out, however much of its own time is left", "[core][budget]") {
    frame_budget budget;
    budget.start(0.0F);

    budget_slice slice{budget, 1000.0F};
    slice.done_one();
    REQUIRE(slice.exhausted());
}

TEST_CASE("a slice stops when its own time runs out, however much the frame has left", "[core][budget]") {
    frame_budget budget;
    budget.start(1000.0F);
    REQUIRE(budget.has_time());

    budget_slice slice{budget, 0.0F};
    slice.done_one();
    REQUIRE(slice.exhausted());
}

TEST_CASE("starting the budget again gives the next frame its time back", "[core][budget]") {
    frame_budget budget;
    budget.start(0.0F);
    REQUIRE_FALSE(budget.has_time());

    budget.start(1000.0F);
    REQUIRE(budget.has_time());
}
