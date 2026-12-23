#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.game;

using namespace vw;

TEST_CASE(
    "a chest state survives encoding with its contents and loot seed", "[game][chest][storage]"
) {
    game::chest_component chest;
    chest.kind        = "crypt";
    chest.tier        = 3;
    chest.opened      = true;
    chest.rolled      = true;
    chest.loot_seed   = 0x1234'5678'9abc'def0ULL;
    chest.contents[0] = game::item{.kind = 7, .count = 3, .rarity = game::item_rarity::uncommon};
    chest.contents[5] = game::item{
        .kind        = 12,
        .damage      = 4.5f,
        .attribute   = game::attribute_kind::strength,
        .crit_chance = 0.25f
    };

    const auto bytes = game::encode_chest_state(chest);
    game::chest_component restored;
    REQUIRE(game::decode_chest_state(bytes, game::chest_state_version, restored));
    REQUIRE(restored.kind == chest.kind);
    REQUIRE(restored.tier == chest.tier);
    REQUIRE(restored.opened);
    REQUIRE(restored.rolled);
    REQUIRE(restored.loot_seed == chest.loot_seed);
    REQUIRE(restored.contents == chest.contents);
}

TEST_CASE(
    "a sealed chest keeps no seed when none was given", "[game][chest][storage]"
) {
    const game::chest_component sealed;
    game::chest_component restored;
    restored.loot_seed = 1;
    REQUIRE(
        game::decode_chest_state(
            game::encode_chest_state(sealed), game::chest_state_version, restored
        )
    );
    REQUIRE_FALSE(restored.loot_seed.has_value());
    REQUIRE_FALSE(restored.rolled);
}

TEST_CASE(
    "a damaged or foreign chest state is refused and leaves the chest alone",
    "[game][chest][storage]"
) {
    game::chest_component chest;
    chest.kind     = "keep";
    auto bytes     = game::encode_chest_state(chest);
    auto untouched = chest;

    REQUIRE_FALSE(game::decode_chest_state(bytes, game::chest_state_version + 1, chest));
    bytes.pop_back();
    REQUIRE_FALSE(game::decode_chest_state(bytes, game::chest_state_version, chest));
    bytes.push_back(0);
    bytes.push_back(0);
    REQUIRE_FALSE(game::decode_chest_state(bytes, game::chest_state_version, chest));
    REQUIRE(chest.kind == untouched.kind);
}
