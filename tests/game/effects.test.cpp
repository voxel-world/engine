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

auto classes_of_game() -> const game::class_catalog& {
    static const game::class_catalog loaded = [] {
        auto read = game::class_catalog::load(std::string{VW_ASSET_DIR} + "/data/classes.json");
        REQUIRE(read.has_value());
        return std::move(*read);
    }();
    return loaded;
}

auto class_named(std::string_view id) -> game::class_kind {
    const auto found = classes_of_game().find(id);
    REQUIRE(found.has_value());
    return *found;
}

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
        game::install_systems(world, assets, {}, {}, {}, classes_of_game());
        fighter = world.system<game::fighter_system>().spawn();
        world.system<game::fighter_system>().become(fighter, as);
    }

    [[nodiscard]] auto effects() -> game::effects_system& {
        return world.system<game::effects_system>();
    }

    [[nodiscard]] auto abilities() -> game::class_ability_system& {
        return world.system<game::class_ability_system>();
    }

    auto pass(float32 seconds) -> void {
        effects().update(seconds);
        abilities().update(seconds);
    }

    [[nodiscard]] auto resource() -> const game::resource_component& {
        return world.get<game::resource_component>(fighter);
    }
};

}  // namespace

// см. docs/architecture/game-combat.md#игра-и-бой
TEST_CASE("fury costs half the rage, lasts eight seconds and waits thirty once it has ended", "[game][effects]") {
    ring stand{class_named("warrior")};
    CHECK_FALSE(stand.abilities().use_class_ability(stand.fighter));
    CHECK_FALSE(stand.effects().is_active(stand.fighter, game::effect_kind::fury));

    stand.world.system<game::resource_system>().give(stand.fighter, 70.0F);
    REQUIRE(stand.abilities().use_class_ability(stand.fighter));
    CHECK(stand.resource().value == 20.0F);
    CHECK(stand.effects().is_active(stand.fighter, game::effect_kind::fury));
    CHECK_FALSE(stand.effects().is_active(stand.fighter, game::effect_kind::focus));

    const auto& held  = stand.world.get<game::effects_component>(stand.fighter);
    const auto& waits = stand.world.get<game::cooldown_component>(stand.fighter);
    CHECK(held.get_seconds_left(game::effect_kind::fury) == 8.0F);
    CHECK(waits.is_ready(game::ability_slot::class_ability));
    CHECK(waits.is_ready(game::ability_slot::first));

    stand.world.system<game::resource_system>().give(stand.fighter, 80.0F);
    CHECK_FALSE(stand.abilities().use_class_ability(stand.fighter));

    stand.pass(5.0F);
    CHECK(held.get_seconds_left(game::effect_kind::fury) == Catch::Approx(3.0F));
    CHECK(waits.is_ready(game::ability_slot::class_ability));
    stand.pass(3.5F);
    CHECK_FALSE(stand.effects().is_active(stand.fighter, game::effect_kind::fury));
    CHECK(waits.get_seconds_left(game::ability_slot::class_ability) == 30.0F);
    CHECK(stand.resource().value == 100.0F);
    CHECK_FALSE(stand.abilities().use_class_ability(stand.fighter));
}

TEST_CASE("fury adds a third to damage and lifts poise by a step", "[game][effects]") {
    ring stand{class_named("warrior")};
    CHECK(stand.abilities().damage_multiplier(stand.fighter) == 1.0F);
    CHECK(stand.abilities().steadiness_of(stand.fighter, game::poise::steady) == game::poise::steady);

    stand.effects().start(stand.fighter, game::effect_kind::fury, 8.0F, game::effect_source::ability);
    CHECK(stand.abilities().damage_multiplier(stand.fighter) == Catch::Approx(1.3F));
    CHECK(stand.abilities().steadiness_of(stand.fighter, game::poise::none) == game::poise::steady);
    CHECK(stand.abilities().steadiness_of(stand.fighter, game::poise::steady) == game::poise::unbreakable);
    CHECK(stand.abilities().steadiness_of(stand.fighter, game::poise::unbreakable) == game::poise::unbreakable);

    stand.effects().stop(stand.fighter);
    CHECK(stand.abilities().damage_multiplier(stand.fighter) == 1.0F);
}

TEST_CASE("the archer's class ability is focus, paid from a full bar of energy", "[game][effects]") {
    ring stand{class_named("archer")};
    const auto ability = stand.abilities().ability_of(stand.fighter);
    REQUIRE(ability.has_value());
    CHECK(ability->effect == game::effect_kind::focus);
    CHECK(ability->seconds == 6.0F);

    REQUIRE(stand.abilities().use_class_ability(stand.fighter));
    CHECK(stand.resource().value == 50.0F);
    CHECK(stand.effects().is_active(stand.fighter, game::effect_kind::focus));
    CHECK(stand.abilities().damage_multiplier(stand.fighter) == 1.0F);
    CHECK(stand.abilities().steadiness_of(stand.fighter, game::poise::none) == game::poise::none);
}

TEST_CASE("changing the class drops the effect of the old one", "[game][effects]") {
    ring stand{class_named("warrior")};
    stand.effects().start(stand.fighter, game::effect_kind::fury, 8.0F, game::effect_source::ability);
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("archer"));
    CHECK_FALSE(stand.effects().is_active(stand.fighter, game::effect_kind::fury));
}

TEST_CASE("the panel shows the class ability as a fourth card with the time it has left", "[game][effects][hud]") {
    ring stand{class_named("warrior")};
    auto shown = game::read_combat_panel(stand.world, stand.fighter);
    const auto& card = shown.abilities[std::to_underlying(game::ability_slot::class_ability)];
    REQUIRE(card.held);
    CHECK(card.icon == "icon_fury");
    CHECK(card.cost == 50.0F);
    CHECK_FALSE(card.affordable);
    CHECK_FALSE(card.is_active());

    stand.world.system<game::resource_system>().give(stand.fighter, 50.0F);
    REQUIRE(stand.abilities().use_class_ability(stand.fighter));
    shown = game::read_combat_panel(stand.world, stand.fighter);
    CHECK(shown.abilities[std::to_underlying(game::ability_slot::class_ability)].active_left == 8.0F);
    CHECK_FALSE(shown.abilities[std::to_underlying(game::ability_slot::class_ability)].is_cooling());

    stand.pass(8.0F);
    shown = game::read_combat_panel(stand.world, stand.fighter);
    CHECK_FALSE(shown.abilities[std::to_underlying(game::ability_slot::class_ability)].is_active());
    CHECK(shown.abilities[std::to_underlying(game::ability_slot::class_ability)].seconds_left == 30.0F);
}

// см. docs/architecture/game-combat.md#игра-и-бой
TEST_CASE("fury and a stun hold on the same fighter at once, each for its own time", "[game][effects]") {
    ring stand{class_named("warrior")};
    stand.world.system<game::resource_system>().give(stand.fighter, 50.0F);
    REQUIRE(stand.abilities().use_class_ability(stand.fighter));
    REQUIRE(stand.world.system<game::humanoid_reaction_system>().stagger(stand.fighter, 2.0F));

    const auto& held = stand.world.get<game::effects_component>(stand.fighter);
    CHECK(held.is_active(game::effect_kind::fury));
    CHECK(held.is_active(game::effect_kind::stun));
    CHECK(held.get_source(game::effect_kind::fury) == game::effect_source::ability);
    CHECK(held.get_source(game::effect_kind::stun) == game::effect_source::hit);
    CHECK(held.is_held_still());
    CHECK(stand.abilities().damage_multiplier(stand.fighter) == Catch::Approx(1.3F));

    stand.pass(2.5F);
    CHECK_FALSE(held.is_active(game::effect_kind::stun));
    CHECK_FALSE(held.is_held_still());
    CHECK(held.get_seconds_left(game::effect_kind::fury) == Catch::Approx(5.5F));
}

TEST_CASE("a stun takes the longer time, fury starts over when started again", "[game][effects]") {
    ring stand{class_named("warrior")};
    auto& effects    = stand.effects();
    const auto& held = stand.world.get<game::effects_component>(stand.fighter);

    effects.start(stand.fighter, game::effect_kind::guard_broken, 1.0F, game::effect_source::hit);
    effects.start(stand.fighter, game::effect_kind::guard_broken, 0.5F, game::effect_source::hit);
    CHECK(held.get_seconds_left(game::effect_kind::guard_broken) == 1.0F);

    effects.start(stand.fighter, game::effect_kind::fury, 8.0F, game::effect_source::ability);
    stand.pass(5.0F);
    effects.start(stand.fighter, game::effect_kind::fury, 2.0F, game::effect_source::item);
    CHECK(held.get_seconds_left(game::effect_kind::fury) == 2.0F);
    CHECK(held.get_source(game::effect_kind::fury) == game::effect_source::item);
}
