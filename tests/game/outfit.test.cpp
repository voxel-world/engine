#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.game;

using namespace vw;

namespace {

struct wardrobe {
    job_system jobs;
    ecs::world world;
    asset::vox_parser_plain parser;
    asset::model_library library{
        world.resource<asset::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    asset::asset_storage assets{parser, library};
    ecs::entity fighter;

    wardrobe() {
        auto items = game::item_catalog::load(std::string{VW_ASSET_DIR} + "/data/items.json");
        REQUIRE(items.has_value());
        for (const std::string_view name : {"p_humanoid", "p_sword", "p_shield", "p_bow", "p_arrow"}) {
            assets.load_prefab(std::string{name}, asset::asset_ref{std::format("prefabs/{}.vox", name)});
        }
        for (const game::item_template& kind : items->kinds()) {
            for (const std::string& piece : kind.prefabs) {
                assets.load_prefab(piece, asset::asset_ref{std::format("prefabs/{}.vox", piece)});
            }
        }
        game::install_systems(world, assets, std::move(*items));
        fighter = world.system<game::fighter_system>().spawn();
        outfit().grant(fighter);
    }

    [[nodiscard]] auto outfit() -> game::outfit_system& {
        return world.system<game::outfit_system>();
    }

    [[nodiscard]] auto items() -> const game::item_catalog& {
        return outfit().catalog();
    }

    [[nodiscard]] auto stats() -> const game::combat_stats_component& {
        return world.get<game::combat_stats_component>(fighter);
    }

    [[nodiscard]] auto view() const -> game::fighter_view {
        return game::fighter_view{world, fighter};
    }

    [[nodiscard]] auto worn() -> const game::outfit_component& {
        return world.get<game::outfit_component>(fighter);
    }

    auto put_on(std::string_view id) -> game::outfit_system::outcome {
        REQUIRE(outfit().give(fighter, items().plain(*items().find(id))));
        const auto bag = world.get<game::inventory_component>(fighter).get_bag();
        for (std::size_t index = bag.size(); index > 0; --index) {
            if (bag[index - 1] && items().kind(bag[index - 1]->kind).id == id) {
                return outfit().wear(fighter, index - 1);
            }
        }
        return std::unexpected{game::wear_refusal::nothing_there};
    }

    [[nodiscard]] auto in_bag() -> std::size_t {
        return game::inventory_component::bag_size - world.get<game::inventory_component>(fighter).free_slots();
    }
};

}  // namespace

// см. docs/ENGINE.md#числа-из-вещей
TEST_CASE("a bare body has the health of its own vitality and no armour", "[game][outfit]") {
    wardrobe stand;
    CHECK(stand.view().vigor().get_max_health() == 60);
    CHECK(stand.view().vigor().get_health() == 60);
    CHECK(stand.stats().armor == 0.0F);
    CHECK(stand.stats().weapon_damage == 0.0F);
    CHECK(stand.stats().crit_chance == Catch::Approx(0.05F));
    CHECK(stand.worn().get_pace() == 1.0F);
    CHECK(stand.view().kit().get_loadout() == game::loadout::unarmed);
}

TEST_CASE("a class starts with its kit worn", "[game][outfit]") {
    wardrobe stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, game::class_kind::warrior);

    CHECK(stand.view().kit().get_loadout() == game::loadout::melee);
    CHECK(stand.view().hands().has_weapon());
    CHECK(stand.view().hands().has_shield());
    CHECK(stand.stats().weapon_damage == 10.0F);
    CHECK(stand.view().guard().get_max_durability() == 120.0F);
    CHECK(stand.view().vigor().get_max_health() == 60);
    CHECK(stand.worn().get_load() == 7.0F);
    CHECK(stand.in_bag() == 0);

    stand.world.system<game::fighter_system>().become(stand.fighter, game::class_kind::archer);
    CHECK(stand.view().kit().get_loadout() == game::loadout::bow);
    CHECK(stand.view().hands().has_bow());
    CHECK_FALSE(stand.view().hands().has_shield());
    CHECK(stand.in_bag() == 2);
}

TEST_CASE("armour put on adds its numbers and taken off gives them back", "[game][outfit]") {
    wardrobe stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, game::class_kind::warrior);

    REQUIRE(stand.put_on("helmet_heavy_1").has_value());
    CHECK(stand.stats().armor == 5.0F);
    CHECK(stand.view().vigor().get_max_health() == 70);
    CHECK(stand.view().vigor().get_health() == 70);
    CHECK(stand.in_bag() == 0);

    REQUIRE(stand.put_on("chestplate_heavy_1").has_value());
    REQUIRE(stand.put_on("gloves_heavy_1").has_value());
    REQUIRE(stand.put_on("boots_heavy_1").has_value());
    CHECK(stand.stats().armor == 28.0F);
    CHECK(stand.view().vigor().get_max_health() == 100);
    CHECK(stand.worn().get_load() == 25.0F);
    CHECK(stand.worn().get_pace() == Catch::Approx(0.9F));

    REQUIRE(stand.outfit().take_off(stand.fighter, game::item_slot::body).has_value());
    CHECK(stand.stats().armor == 13.0F);
    CHECK(stand.view().vigor().get_max_health() == 90);
    CHECK(stand.view().vigor().get_health() == 90);
    CHECK(stand.in_bag() == 1);
    CHECK(stand.worn().get_load() == 25.0F);
}

TEST_CASE("a class wears only its own line and weapons", "[game][outfit]") {
    wardrobe stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, game::class_kind::archer);

    const auto heavy = stand.put_on("helmet_heavy_1");
    REQUIRE_FALSE(heavy.has_value());
    CHECK(heavy.error() == game::wear_refusal::not_for_class);
    CHECK(stand.stats().armor == 0.0F);
    CHECK(stand.in_bag() == 1);

    CHECK(stand.put_on("helmet_medium_1").has_value());
    CHECK(stand.stats().armor == 4.0F);

    const auto blade = stand.put_on("sword_1");
    REQUIRE_FALSE(blade.has_value());
    CHECK(blade.error() == game::wear_refusal::not_for_class);
}

TEST_CASE("a two-handed weapon sends the shield to the bag", "[game][outfit]") {
    wardrobe stand;
    REQUIRE(stand.put_on("sword_1").has_value());
    REQUIRE(stand.put_on("shield_1").has_value());
    CHECK(stand.view().hands().has_shield());
    CHECK(stand.in_bag() == 0);

    REQUIRE(stand.put_on("bow_1").has_value());
    CHECK(stand.view().hands().has_bow());
    CHECK_FALSE(stand.view().hands().has_shield());
    CHECK(stand.in_bag() == 2);
    CHECK_FALSE(stand.worn().get_worn(game::item_slot::offhand).has_value());

    REQUIRE(stand.put_on("shield_1").has_value());
    CHECK(stand.view().hands().has_shield());
    CHECK_FALSE(stand.view().hands().has_bow());
    CHECK_FALSE(stand.worn().get_worn(game::item_slot::weapon).has_value());
}

TEST_CASE("everything carried weighs, and too much of it takes the dodge away", "[game][outfit]") {
    wardrobe stand;
    stand.world.system<game::dodge_system>().grant(stand.fighter);
    const auto chest = stand.items().plain(*stand.items().find("chestplate_heavy_1"));

    REQUIRE(stand.outfit().give(stand.fighter, chest));
    REQUIRE(stand.outfit().give(stand.fighter, chest));
    CHECK(stand.worn().get_load() == 20.0F);
    CHECK(stand.worn().get_pace() == 1.0F);
    CHECK_FALSE(stand.view().dodge().is_barred());

    REQUIRE(stand.outfit().give(stand.fighter, chest));
    CHECK(stand.worn().get_pace() == Catch::Approx(0.9F));
    CHECK_FALSE(stand.view().dodge().is_barred());

    REQUIRE(stand.outfit().give(stand.fighter, chest));
    REQUIRE(stand.outfit().give(stand.fighter, chest));
    CHECK(stand.worn().get_load() == 50.0F);
    CHECK(stand.worn().get_pace() == Catch::Approx(0.6F));
    CHECK(stand.view().dodge().is_barred());

    CHECK(stand.outfit().discard(stand.fighter, 0).has_value());
    CHECK(stand.worn().get_load() == 40.0F);
    CHECK_FALSE(stand.view().dodge().is_barred());
}

TEST_CASE("a fighter without an outfit keeps the numbers of its recipe and class", "[game][outfit]") {
    wardrobe stand;
    auto& fighters      = stand.world.system<game::fighter_system>();
    const auto other    = fighters.spawn();
    fighters.become(other, game::class_kind::warrior);
    const game::fighter_view its{stand.world, other};
    CHECK(its.vigor().get_max_health() == 100);
    CHECK(stand.world.get<game::combat_stats_component>(other).armor == 28.0F);
    CHECK(its.hands().has_shield());
}
