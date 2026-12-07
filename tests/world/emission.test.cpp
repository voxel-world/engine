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
    REQUIRE(levels[material_ids::lamp.value] == 224);
    REQUIRE(levels[material_ids::fire.value] == 255);

    for (std::size_t row = 0; row < table.all().size(); ++row) {
        REQUIRE(levels[row] == table.all()[row].emission);
    }
}

TEST_CASE(
    "default levels emit nothing", "[emission]"
) {
    const material_levels levels{};

    REQUIRE(std::ranges::all_of(levels, [](uint8 level) { return level == 0; }));
}
