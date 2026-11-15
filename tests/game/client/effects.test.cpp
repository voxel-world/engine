#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game;
import vw.game.client;
import vw.gfx;

using namespace vw;

namespace {

auto classes_of_game() -> const game::class_catalog& {
    static const game::class_catalog loaded = [] {
        auto read = game::class_catalog::load(std::string{VW_ASSET_DIR} + "/data/classes.json");
        REQUIRE(read.has_value());
        return std::move(*read);
    }();
    return loaded;
}

auto class_named(
    std::string_view id
) -> game::class_kind {
    const auto found = classes_of_game().find(id);
    REQUIRE(found.has_value());
    return *found;
}

struct ring {
    job_system jobs;
    ecs::world world;
    vw::content::vox_parser_plain parser;
    vw::content::model_library library{
        world.resource<vw::content::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{parser, library};
    ecs::entity fighter;

    explicit ring(
        game::class_kind as
    ) {
        for (const std::string_view name :
             {"p_humanoid", "p_sword", "p_shield", "p_bow", "p_arrow"}) {
            assets.load_prefab(
                std::string{name}, vw::content::asset_ref{std::format("prefabs/{}.vox", name)}
            );
        }
        gfx::install_presentation(world);
        client::install_systems(world, assets, {}, {}, {}, classes_of_game());
        fighter = world.system<game::fighter_system>().spawn();
        world.system<game::fighter_system>().become(fighter, as);
    }

    [[nodiscard]] auto effects() -> game::effects_system& {
        return world.system<game::effects_system>();
    }

    [[nodiscard]] auto abilities() -> game::class_ability_system& {
        return world.system<game::class_ability_system>();
    }

    auto pass(
        float32 seconds
    ) -> void {
        effects().update(seconds);
        abilities().update(seconds);
    }

    [[nodiscard]] auto resource() -> const game::resource_component& {
        return world.get<game::resource_component>(fighter);
    }
};

}  // namespace

TEST_CASE(
    "the panel shows the class ability as a fourth card with the time it has left",
    "[game][effects][hud]"
) {
    ring stand{class_named("warrior")};
    auto shown       = client::read_combat_panel(stand.world, stand.fighter);
    const auto& card = shown.abilities[std::to_underlying(game::ability_slot::class_ability)];
    REQUIRE(card.held);
    CHECK(card.icon == "icon_fury");
    CHECK(card.cost == 50.0F);
    CHECK_FALSE(card.affordable);
    CHECK_FALSE(card.is_active());

    stand.world.system<game::resource_system>().give(stand.fighter, 50.0F);
    REQUIRE(stand.abilities().use_class_ability(stand.fighter));
    shown = client::read_combat_panel(stand.world, stand.fighter);
    CHECK(
        shown.abilities[std::to_underlying(game::ability_slot::class_ability)].active_left == 8.0F
    );
    CHECK_FALSE(
        shown.abilities[std::to_underlying(game::ability_slot::class_ability)].is_cooling()
    );

    stand.pass(8.0F);
    shown = client::read_combat_panel(stand.world, stand.fighter);
    CHECK_FALSE(shown.abilities[std::to_underlying(game::ability_slot::class_ability)].is_active());
    CHECK(
        shown.abilities[std::to_underlying(game::ability_slot::class_ability)].seconds_left == 30.0F
    );
}
