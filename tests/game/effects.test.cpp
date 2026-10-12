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

struct ring {
    job_system jobs;
    ecs::world world;
    asset::vox_parser_plain parser;
    asset::model_library library{
        world.resource<asset::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    asset::asset_storage assets{parser, library};
    ecs::entity fighter;

    explicit ring(game::class_kind as) {
        for (const std::string_view name : {"p_humanoid", "p_sword", "p_shield", "p_bow", "p_arrow"}) {
            assets.load_prefab(std::string{name}, asset::asset_ref{std::format("prefabs/{}.vox", name)});
        }
        game::install_systems(world, assets);
        fighter = world.system<game::fighter_system>().spawn();
        world.system<game::fighter_system>().become(fighter, as);
    }

    [[nodiscard]] auto effects() -> game::effects_system& {
        return world.system<game::effects_system>();
    }

    [[nodiscard]] auto resource() -> const game::resource_component& {
        return world.get<game::resource_component>(fighter);
    }
};

}  // namespace

// см. docs/ENGINE.md#временные-эффекты
TEST_CASE("fury costs half the rage, lasts eight seconds and waits thirty once it has ended", "[game][effects]") {
    ring stand{game::class_kind::warrior};
    CHECK_FALSE(stand.effects().use_class_ability(stand.fighter));
    CHECK_FALSE(stand.effects().is_active(stand.fighter, game::effect_kind::fury));

    stand.world.system<game::resource_system>().give(stand.fighter, 70.0F);
    REQUIRE(stand.effects().use_class_ability(stand.fighter));
    CHECK(stand.resource().get_value() == 20.0F);
    CHECK(stand.effects().is_active(stand.fighter, game::effect_kind::fury));
    CHECK_FALSE(stand.effects().is_active(stand.fighter, game::effect_kind::focus));

    const auto& held  = stand.world.get<game::effects_component>(stand.fighter);
    const auto& waits = stand.world.get<game::cooldown_component>(stand.fighter);
    CHECK(held.get_seconds_left(game::effect_kind::fury) == 8.0F);
    CHECK(waits.is_ready(game::ability_slot::class_ability));
    CHECK(waits.is_ready(game::ability_slot::first));

    stand.world.system<game::resource_system>().give(stand.fighter, 80.0F);
    CHECK_FALSE(stand.effects().use_class_ability(stand.fighter));

    stand.effects().update(5.0F);
    CHECK(held.get_seconds_left(game::effect_kind::fury) == Catch::Approx(3.0F));
    CHECK(waits.is_ready(game::ability_slot::class_ability));
    stand.effects().update(3.5F);
    CHECK_FALSE(stand.effects().is_active(stand.fighter, game::effect_kind::fury));
    CHECK(waits.get_seconds_left(game::ability_slot::class_ability) == 30.0F);
    CHECK(stand.resource().get_value() == 100.0F);
    CHECK_FALSE(stand.effects().use_class_ability(stand.fighter));
}

TEST_CASE("fury adds a third to damage and lifts poise by a step", "[game][effects]") {
    ring stand{game::class_kind::warrior};
    CHECK(stand.effects().damage_multiplier(stand.fighter) == 1.0F);
    CHECK(stand.effects().steadiness_of(stand.fighter, game::poise::steady) == game::poise::steady);

    stand.effects().start(stand.fighter, game::effect_kind::fury, 8.0F);
    CHECK(stand.effects().damage_multiplier(stand.fighter) == Catch::Approx(1.3F));
    CHECK(stand.effects().steadiness_of(stand.fighter, game::poise::none) == game::poise::steady);
    CHECK(stand.effects().steadiness_of(stand.fighter, game::poise::steady) == game::poise::unbreakable);
    CHECK(stand.effects().steadiness_of(stand.fighter, game::poise::unbreakable) == game::poise::unbreakable);

    stand.effects().stop(stand.fighter);
    CHECK(stand.effects().damage_multiplier(stand.fighter) == 1.0F);
}

TEST_CASE("the archer's class ability is focus, paid from a full bar of energy", "[game][effects]") {
    ring stand{game::class_kind::archer};
    const auto ability = stand.effects().ability_of(stand.fighter);
    REQUIRE(ability.has_value());
    CHECK(ability->effect == game::effect_kind::focus);
    CHECK(ability->seconds == 6.0F);

    REQUIRE(stand.effects().use_class_ability(stand.fighter));
    CHECK(stand.resource().get_value() == 50.0F);
    CHECK(stand.effects().is_active(stand.fighter, game::effect_kind::focus));
    CHECK(stand.effects().damage_multiplier(stand.fighter) == 1.0F);
    CHECK(stand.effects().steadiness_of(stand.fighter, game::poise::none) == game::poise::none);
}

TEST_CASE("changing the class drops the effect of the old one", "[game][effects]") {
    ring stand{game::class_kind::warrior};
    stand.effects().start(stand.fighter, game::effect_kind::fury, 8.0F);
    stand.world.system<game::fighter_system>().become(stand.fighter, game::class_kind::archer);
    CHECK_FALSE(stand.effects().is_active(stand.fighter, game::effect_kind::fury));
}

TEST_CASE("the panel shows the class ability as a fourth card with the time it has left", "[game][effects][hud]") {
    ring stand{game::class_kind::warrior};
    auto shown = game::read_combat_panel(stand.world, stand.fighter);
    const auto& card = shown.abilities[std::to_underlying(game::ability_slot::class_ability)];
    REQUIRE(card.held);
    CHECK(card.icon == "icon_fury");
    CHECK(card.cost == 50.0F);
    CHECK_FALSE(card.affordable);
    CHECK_FALSE(card.is_active());

    stand.world.system<game::resource_system>().give(stand.fighter, 50.0F);
    REQUIRE(stand.effects().use_class_ability(stand.fighter));
    shown = game::read_combat_panel(stand.world, stand.fighter);
    CHECK(shown.abilities[std::to_underlying(game::ability_slot::class_ability)].active_left == 8.0F);
    CHECK_FALSE(shown.abilities[std::to_underlying(game::ability_slot::class_ability)].is_cooling());

    stand.effects().update(8.0F);
    shown = game::read_combat_panel(stand.world, stand.fighter);
    CHECK_FALSE(shown.abilities[std::to_underlying(game::ability_slot::class_ability)].is_active());
    CHECK(shown.abilities[std::to_underlying(game::ability_slot::class_ability)].seconds_left == 30.0F);
}
