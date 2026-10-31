#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.ecs;
import vw.world;
import vw.game;

using namespace vw;

namespace {

auto units_of(game::dice& dice, uint32 count) -> std::vector<float32> {
    std::vector<float32> rolled;
    for (uint32 at = 0; at < count; ++at) {
        rolled.push_back(dice.unit());
    }
    return rolled;
}

}  // namespace

// см. docs/architecture/game-combat.md#игра-и-бой
TEST_CASE("the same seed and stream roll the same numbers", "[game][dice]") {
    game::dice one{5, game::dice_stream::loot};
    game::dice two{5, game::dice_stream::loot};
    game::dice other_seed{6, game::dice_stream::loot};
    game::dice other_stream{5, game::dice_stream::drops};

    const auto rolled = units_of(one, 64);
    REQUIRE(rolled == units_of(two, 64));
    REQUIRE(rolled != units_of(other_seed, 64));
    REQUIRE(rolled != units_of(other_stream, 64));
    REQUIRE(std::ranges::all_of(rolled, [](float32 unit) { return unit >= 0.0F && unit < 1.0F; }));
}

TEST_CASE("a roll on a tick does not depend on the rolls of earlier ticks", "[game][dice]") {
    ecs::world busy;
    ecs::world quiet;
    auto& busy_dice  = busy.add_system<game::dice_system>(ecs::tick_stage::intent);
    auto& quiet_dice = quiet.add_system<game::dice_system>(ecs::tick_stage::intent);
    busy_dice.set_seed(9);
    quiet_dice.set_seed(9);
    busy.step();
    quiet.step();

    static_cast<void>(units_of(busy_dice.dice_for(game::dice_stream::combat), 5));
    static_cast<void>(busy_dice.dice_for(game::dice_stream::drops).unit());
    busy.step();
    quiet.step();

    REQUIRE(units_of(busy_dice.dice_for(game::dice_stream::combat), 8) ==
            units_of(quiet_dice.dice_for(game::dice_stream::combat), 8));
    REQUIRE(busy_dice.dice_for(game::dice_stream::drops).unit() ==
            quiet_dice.dice_for(game::dice_stream::drops).unit());
}

TEST_CASE("a whole roll reaches every value and never leaves its bounds", "[game][dice]") {
    game::dice dice{3, game::dice_stream::app};
    std::array<uint32, 5> seen{};
    for (uint32 at = 0; at < 1000; ++at) {
        const uint32 rolled = dice.whole(3, 7);
        REQUIRE(rolled >= 3);
        REQUIRE(rolled <= 7);
        ++seen[rolled - 3];
    }
    REQUIRE(std::ranges::all_of(seen, [](uint32 count) { return count > 100; }));
    REQUIRE(dice.whole(5, 5) == 5);
}

TEST_CASE("a weighted roll never picks a zero weight", "[game][dice]") {
    game::dice dice{4, game::dice_stream::loot};
    const std::array weights{0.0F, 1.0F, 0.0F, 3.0F};
    std::array<uint32, 4> seen{};
    for (uint32 at = 0; at < 1000; ++at) {
        ++seen[dice.weighted(weights)];
    }
    REQUIRE(seen[0] == 0);
    REQUIRE(seen[2] == 0);
    REQUIRE(seen[1] > 150);
    REQUIRE(seen[3] > seen[1] * 2);
}

TEST_CASE("a chance of nothing never comes and a chance of all always does", "[game][dice]") {
    game::dice dice{8, game::dice_stream::combat};
    for (uint32 at = 0; at < 200; ++at) {
        REQUIRE_FALSE(dice.chance(0.0F));
        REQUIRE(dice.chance(1.0F));
    }
}
