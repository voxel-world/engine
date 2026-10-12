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

constexpr std::string_view three_effects = R"({
  "effects": {
    "ring": [{"shape": "ring", "count": 32, "radius": 10, "speed": 50, "swirl": 20, "look": "gray_12",
              "particle": {"seconds": 1, "gravity": 0, "collides": false}}],
    "spray": [{"shape": "point", "count": 64, "spread": 20, "speed": [60, 120], "stagger": 0.5,
               "particle": {"seconds": 2}}],
    "crumble": [{"shape": "model", "step": 1, "speed": [10, 20], "particle": {"seconds": 3}},
                {"shape": "sphere", "count": 5, "radius": 2, "look": "amber_8", "particle": {"seconds": 1, "glow": 1}}]
  }
})";

struct stage {
    ecs::world world;
    game::vfx_system effects;

    explicit stage(std::string_view text = three_effects)
        : effects{world, *game::vfx_catalog::parse(text, world.voxel_types())} {}

    [[nodiscard]] auto pool() -> ecs::particle_pool& {
        return world.system<ecs::particle_system>().pool();
    }
};

}  // namespace

// см. docs/ENGINE.md#визуальные-эффекты
TEST_CASE("the shipped effects are read and name their bursts", "[game][vfx]") {
    ecs::world world;
    const auto shipped =
        game::vfx_catalog::load(std::string{VW_ASSET_DIR} + "/data/vfx.json", world.voxel_types());
    if (!shipped) {
        FAIL(shipped.error());
    }
    for (const std::string_view id : {
             "death", "hit_slash", "hit_thrust", "hit_blunt", "block", "parry", "guard_break", "whirl_dust",
             "charge_dust", "dust_ring", "sparks",
         }) {
        INFO(id);
        CHECK(shipped->find(id).has_value());
    }
    const auto& death = shipped->effects()[*shipped->find("death")];
    REQUIRE(death.bursts.size() == 1);
    CHECK(death.bursts[0].shape == game::vfx_shape::model);
    CHECK(death.bursts[0].particle.collides);
    CHECK_FALSE(shipped->effects()[*shipped->find("dust_ring")].bursts[0].particle.collides);
}

TEST_CASE("an effect that names something unknown is refused with the place", "[game][vfx]") {
    const ecs::world world;
    const auto with = [&](std::string_view burst) {
        return game::vfx_catalog::parse(std::format(R"({{"effects": {{"odd": [{}]}}}})", burst), world.voxel_types());
    };
    CHECK(with(R"({"particle": {"seconds": 1}})").has_value());
    CHECK_FALSE(with(R"({"shape": "cube", "particle": {"seconds": 1}})").has_value());
    CHECK_FALSE(with(R"({"look": "plaid_3", "particle": {"seconds": 1}})").has_value());
    CHECK_FALSE(with(R"({"speed": [9, 3], "particle": {"seconds": 1}})").has_value());
    CHECK_FALSE(with(R"({"count": 0, "particle": {"seconds": 1}})").has_value());
    CHECK_FALSE(with(R"({"particle": {"seconds": 0}})").has_value());
    CHECK_FALSE(with(R"({"wobble": 1, "particle": {"seconds": 1}})").has_value());

    const auto refused = with(R"({"particle": {"seconds": 1, "weight": 2}})");
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().contains("odd"));
    CHECK_FALSE(game::vfx_catalog::parse(R"({"effects": {"empty": []}})", world.voxel_types()).has_value());
}

TEST_CASE("a ring lays its particles on a circle and sends them outward with a swirl", "[game][vfx]") {
    stage set;
    const vec3f centre{100.0F, 20.0F, -40.0F};
    set.effects.play("ring", {.position = centre});
    REQUIRE(set.pool().stats().alive == 32);

    for (uint32 slot = 0; slot < 32; ++slot) {
        const vec3f out = set.pool().position(slot) - centre;
        CHECK(out.y == 0.0F);
        CHECK(math::length(out) == Catch::Approx(10.0F).margin(0.01F));
        const vec3f speed = set.pool().velocity(slot);
        CHECK(math::dot(speed, out) / 10.0F == Catch::Approx(50.0F).margin(0.01F));
        CHECK(math::length(speed) == Catch::Approx(std::sqrt((50.0F * 50.0F) + (20.0F * 20.0F))).margin(0.01F));
        CHECK(set.pool().look(slot) == *set.world.voxel_types().find("gray_12"));
    }
}

TEST_CASE("a spray keeps within its spread around the ordered direction", "[game][vfx]") {
    stage set;
    const vec3f along = math::normalize(vec3f{1.0F, 0.5F, 0.0F});
    set.effects.play("spray", {.direction = along * 7.0F, .look = voxels::red[5]});
    REQUIRE(set.pool().stats().alive == 64);

    const float32 widest = std::cos(math::radians(20.0F)) - 0.001F;
    bool staggered       = false;
    for (uint32 slot = 0; slot < 64; ++slot) {
        const vec3f speed  = set.pool().velocity(slot);
        const float32 fast = math::length(speed);
        CHECK(fast >= 60.0F - 0.01F);
        CHECK(fast <= 120.0F + 0.01F);
        CHECK(math::dot(speed, along) / fast >= widest);
        CHECK(set.pool().look(slot) == voxels::red[5]);
        staggered = staggered || set.pool().shown_size(slot) > 0.0F;
    }
    CHECK(staggered);

    set.effects.play("nothing by this name", {});
    CHECK(set.pool().stats().alive == 64);
}

TEST_CASE("a model shatters into its surface voxels, each in its own colour", "[game][vfx]") {
    stage set;
    auto block = set.world.resource<asset::model_registry>().create_unnamed(4, 4, 4);
    block->fill(voxels::gray[8]);
    block->set_voxel(0, 0, 0, voxels::red[5]);

    const auto crumble = *set.effects.find("crumble");
    const mat4f placed = math::translation_matrix({50.0F, 10.0F, 0.0F});
    set.effects.shatter(crumble, *block, placed, {0.0F, 0.0F, 30.0F});

    constexpr uint32 surface = (4 * 4 * 4) - (2 * 2 * 2);
    REQUIRE(set.pool().stats().alive == surface + 5);

    uint32 red = 0;
    for (uint32 slot = 0; slot < surface; ++slot) {
        const vec3f at = set.pool().position(slot);
        CHECK(at.x > 50.0F);
        CHECK(at.x < 54.0F);
        CHECK(at.y > 10.0F);
        CHECK(at.y < 14.0F);
        CHECK(set.pool().velocity(slot).z > 30.0F - 20.01F);
        red += set.pool().look(slot) == voxels::red[5] ? 1U : 0U;
    }
    CHECK(red == 1);
    for (uint32 slot = surface; slot < surface + 5; ++slot) {
        CHECK(set.pool().look(slot) == *set.world.voxel_types().find("amber_8"));
        CHECK(set.pool().glow(slot) == 1.0F);
        CHECK(math::length(set.pool().position(slot) - vec3f{52.0F, 12.0F, 2.0F}) <= 2.01F);
    }
}

namespace {

struct duel {
    job_system jobs;
    ecs::world world;
    asset::vox_parser_plain parser;
    asset::model_library library{
        world.resource<asset::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    asset::asset_storage assets{parser, library};
    ecs::entity hero;
    ecs::entity bones;

    duel() {
        for (const std::string_view name : {"p_humanoid", "p_skeleton", "p_sword", "p_shield", "p_bow", "p_arrow"}) {
            assets.load_prefab(std::string{name}, asset::asset_ref{std::format("prefabs/{}.vox", name)});
        }
        auto effects = game::vfx_catalog::load(std::string{VW_ASSET_DIR} + "/data/vfx.json", world.voxel_types());
        REQUIRE(effects.has_value());
        game::install_systems(world, assets, {}, std::move(*effects));
        hero  = world.system<game::fighter_system>().spawn();
        bones = world.system<game::fighter_system>().spawn(game::skeleton_recipe);
        world.system<ecs::transform_system>().modify(bones).set_position({40.0F, 0.0F, 0.0F});
        world.update(1.0F / 60.0F);
    }

    [[nodiscard]] auto pool() -> ecs::particle_pool& {
        return world.system<ecs::particle_system>().pool();
    }

    [[nodiscard]] auto shown_models(ecs::entity fighter) -> uint32 {
        uint32 shown = 0;
        std::vector<ecs::entity> waiting{fighter};
        while (!waiting.empty()) {
            const ecs::entity node = waiting.back();
            waiting.pop_back();
            if (const auto* links = world.try_get<ecs::hierarchy_component>(node)) {
                waiting.insert(waiting.end(), links->get_children().begin(), links->get_children().end());
            }
            const auto* model = world.try_get<ecs::model_component>(node);
            shown += model != nullptr && model->has_model() && model->is_visible() ? 1U : 0U;
        }
        return shown;
    }

    auto strike(
        float32 weight, game::strike_manner manner = game::strike_manner::blunt, vec3f travel = {}
    ) -> game::blow_outcome {
        const auto outcome = world.system<game::combat_system>().land({
            .attacker = hero, .target = bones, .action_multiplier = weight, .point = {40.0F, 14.0F, 0.0F},
            .manner = manner, .travel = travel,
        });
        world.system<game::combat_system>().update(1.0F / 60.0F);
        world.system<game::vfx_system>().update(1.0F / 60.0F);
        return outcome;
    }
};

}  // namespace

// см. docs/ENGINE.md#смерть-и-попадание
TEST_CASE("a wound sprays the innards of the one who was hit, back at the attacker", "[game][vfx]") {
    duel fight;
    const auto outcome = fight.strike(0.2F);
    REQUIRE(outcome.result != game::blow_result::killed);
    REQUIRE(outcome.damage > 0);

    const auto sprayed = fight.pool().stats().alive;
    REQUIRE(sprayed > 0);
    for (uint32 slot = 0; slot < sprayed; ++slot) {
        CHECK(fight.pool().look(slot) == voxels::gray[16]);
        CHECK(fight.pool().velocity(slot).x < 0.0F);
        CHECK(fight.pool().position(slot).x < 40.0F);
    }
    CHECK_FALSE(fight.world.system<game::vfx_system>().is_shattered(fight.bones));
    CHECK(fight.shown_models(fight.bones) > 0);
}

TEST_CASE("a cut throws most of its spray the way the blade went, a thrust straight through", "[game][vfx]") {
    const auto sprayed_along = [](game::strike_manner manner, vec3f travel) {
        duel fight;
        const auto outcome = fight.strike(0.2F, manner, travel);
        REQUIRE(outcome.result != game::blow_result::killed);
        REQUIRE(outcome.manner == manner);
        const vec3f way = math::normalize(travel);
        uint32 with     = 0;
        for (uint32 slot = 0; slot < fight.pool().slot_count(); ++slot) {
            const vec3f speed = fight.pool().velocity(slot);
            with += math::dot(vec3f{speed.x, 0.0F, speed.z}, way) > 0.0F ? 1U : 0U;
        }
        return std::pair{with, fight.pool().stats().alive};
    };

    const auto [cut_with, cut_all] = sprayed_along(game::strike_manner::slash, {0.0F, 0.0F, 3.0F});
    CHECK(cut_all > 10);
    CHECK(cut_with * 3 >= cut_all * 2);

    const auto [stab_with, stab_all] = sprayed_along(game::strike_manner::thrust, {2.0F, 0.0F, 0.0F});
    CHECK(stab_all > 10);
    CHECK(stab_with * 3 >= stab_all * 2);
    CHECK(stab_with < stab_all);
}

TEST_CASE("the killing blow shatters the body into its own voxels and hides it until it rises", "[game][vfx]") {
    duel fight;
    const uint32 whole = fight.shown_models(fight.bones);
    REQUIRE(whole > 0);

    const auto outcome = fight.strike(100.0F);
    REQUIRE(outcome.result == game::blow_result::killed);
    auto& effects = fight.world.system<game::vfx_system>();
    CHECK(effects.is_shattered(fight.bones));
    CHECK(fight.shown_models(fight.bones) == 0);
    CHECK(fight.shown_models(fight.hero) > 0);

    const auto pieces = fight.pool().stats().alive;
    CHECK(pieces > 100);
    float32 pushed = 0.0F;
    for (uint32 slot = 0; slot < fight.pool().slot_count(); ++slot) {
        pushed += fight.pool().velocity(slot).x;
    }
    CHECK(pushed / static_cast<float32>(pieces) > 20.0F);

    fight.world.system<game::combat_system>().update(1.0F / 60.0F);
    effects.update(1.0F / 60.0F);
    CHECK(fight.pool().stats().alive == pieces);

    fight.world.system<game::combat_system>().restore(fight.bones);
    REQUIRE(fight.world.system<game::humanoid_reaction_system>().revive(fight.bones));
    effects.update(1.0F / 60.0F);
    CHECK_FALSE(effects.is_shattered(fight.bones));
    CHECK(fight.shown_models(fight.bones) == whole);
}

// см. docs/ENGINE.md#пыль-и-искры
TEST_CASE("a blow turned by a shield throws glowing sparks back at the attacker and no innards", "[game][vfx]") {
    duel fight;
    fight.world.system<ecs::transform_system>().modify(fight.bones).set_position({0.0F, 0.0F, -40.0F});
    fight.world.update(1.0F / 60.0F);
    auto& combat = fight.world.system<game::combat_system>();
    REQUIRE(combat.hold_guard(fight.bones, true));
    fight.pool().clear();

    const auto outcome = combat.land({
        .attacker = fight.hero, .target = fight.bones, .action_multiplier = 0.2F, .point = {0.0F, 14.0F, -36.0F},
    });
    combat.update(1.0F / 60.0F);
    fight.world.system<game::vfx_system>().update(1.0F / 60.0F);
    REQUIRE((outcome.result == game::blow_result::blocked || outcome.result == game::blow_result::parried));

    const auto sparks = fight.pool().stats().alive;
    REQUIRE(sparks > 0);
    float32 towards_hero = 0.0F;
    for (uint32 slot = 0; slot < fight.pool().slot_count(); ++slot) {
        CHECK(fight.pool().glow(slot) > 0.0F);
        CHECK(fight.pool().look(slot) != voxels::gray[16]);
        towards_hero += fight.pool().velocity(slot).z;
    }
    CHECK(towards_hero > 0.0F);
    CHECK(fight.shown_models(fight.bones) > 0);
}
