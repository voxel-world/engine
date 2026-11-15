#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world;

using namespace vw;

namespace {

auto steps_for(
    physics::step_clock& clock, float32 seconds
) -> uint32 {
    clock.advance(seconds);
    uint32 taken = 0;
    while (clock.owes_step()) {
        static_cast<void>(clock.take_step());
        ++taken;
    }
    return taken;
}

}  // namespace

TEST_CASE("the clock owes a step for every sixtieth of a second and numbers them", "[physics][clock]") {
    physics::step_clock clock;
    constexpr float32 step = physics::step_clock::step_seconds;

    CHECK(steps_for(clock, step * 0.5F) == 0);
    CHECK(clock.into_step() == Catch::Approx(0.5F));
    CHECK(steps_for(clock, step * 0.6F) == 1);
    CHECK(clock.get_tick() == 1);
    CHECK(steps_for(clock, step * 3.0F) == 3);
    CHECK(clock.get_tick() == 4);
}

TEST_CASE("a long frame owes no more than the clock allows, and time does not run back", "[physics][clock]") {
    physics::step_clock clock;
    CHECK(steps_for(clock, 2.0F) == physics::step_clock::most_owed_steps);
    CHECK(steps_for(clock, -1.0F) == 0);
    CHECK(clock.get_tick() == physics::step_clock::most_owed_steps);
}
