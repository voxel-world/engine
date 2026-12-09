#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;

TEST_CASE(
    "the emission levels mirror the material table", "[emission]"
) {
    const material_catalog table;
    const material_levels levels = table.emission();

    REQUIRE(levels[material_ids::inert.value] == 0);
    REQUIRE(levels[material_ids::leaves.value] == 0);
    REQUIRE(levels[material_ids::lamp.value] == 14 * light_level_step);
    REQUIRE(levels[material_ids::fire.value] == light_range_max);

    for (std::size_t row = 0; row < table.all().size(); ++row) {
        REQUIRE(levels[row] == light_level_of(table.all()[row].light_range));
    }
}

TEST_CASE(
    "default levels emit nothing", "[emission]"
) {
    const material_levels levels{};

    REQUIRE(std::ranges::all_of(levels, [](uint8 level) { return level == 0; }));
}
