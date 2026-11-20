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
    client::vfx_system effects;

    explicit stage(
        std::string_view text = three_effects
    )
        : effects{world, [&] {
                      gfx::install_presentation(world);
                      return *client::vfx_catalog::parse(text, world.catalog());
                  }()} {}

    [[nodiscard]] auto pool() -> gfx::particle_pool& {
        return world.system<gfx::particle_system>().pool();
    }
};

}  // namespace

TEST_CASE(
    "the shipped effects are read and name their bursts", "[game][vfx]"
) {
    ecs::world world;
    const auto shipped =
        client::vfx_catalog::load(std::string{VW_ASSET_DIR} + "/data/vfx.json", world.catalog());
    if (!shipped) {
        FAIL(shipped.error());
    }
    for (const std::string_view id : {
             "death",
             "hit_slash",
             "hit_thrust",
             "hit_blunt",
             "block",
             "parry",
             "guard_break",
             "whirl_dust",
             "charge_dust",
             "fury_aura",
             "focus_aura",
             "stun_trail",
             "stun_burst",
             "arrow_dirt",
             "dust_ring",
             "sparks",
         }) {
        INFO(id);
        CHECK(shipped->find(id).has_value());
    }
    const auto& death = shipped->effects()[*shipped->find("death")];
    REQUIRE(death.bursts.size() == 1);
    CHECK(death.bursts[0].shape == client::vfx_shape::model);
    CHECK(death.bursts[0].particle.collides);
    CHECK_FALSE(shipped->effects()[*shipped->find("dust_ring")].bursts[0].particle.collides);
}

TEST_CASE(
    "an effect that names something unknown is refused with the place", "[game][vfx]"
) {
    const ecs::world world;
    const auto with = [&](std::string_view burst) {
        return client::vfx_catalog::parse(
            std::format(R"({{"effects": {{"odd": [{}]}}}})", burst), world.catalog()
        );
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
    CHECK_FALSE(
        client::vfx_catalog::parse(R"({"effects": {"empty": []}})", world.catalog()).has_value()
    );
}

TEST_CASE(
    "a ring lays its particles on a circle and sends them outward with a swirl", "[game][vfx]"
) {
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
        CHECK(
            math::length(speed) ==
            Catch::Approx(std::sqrt((50.0F * 50.0F) + (20.0F * 20.0F))).margin(0.01F)
        );
        CHECK(set.pool().look(slot) == *set.world.catalog().colors.find("gray_12"));
    }
}

TEST_CASE(
    "a spray keeps within its spread around the ordered direction", "[game][vfx]"
) {
    stage set;
    const vec3f along = math::normalize(vec3f{1.0F, 0.5F, 0.0F});
    set.effects.play("spray", {.direction = along * 7.0F, .look = color_ids::red[5]});
    REQUIRE(set.pool().stats().alive == 64);

    const float32 widest = std::cos(math::radians(20.0F)) - 0.001F;
    bool staggered       = false;
    for (uint32 slot = 0; slot < 64; ++slot) {
        const vec3f speed  = set.pool().velocity(slot);
        const float32 fast = math::length(speed);
        CHECK(fast >= 60.0F - 0.01F);
        CHECK(fast <= 120.0F + 0.01F);
        CHECK(math::dot(speed, along) / fast >= widest);
        CHECK(set.pool().look(slot) == color_ids::red[5]);
        staggered = staggered || set.pool().shown_size(slot) > 0.0F;
    }
    CHECK(staggered);

    set.effects.play("nothing by this name", {});
    CHECK(set.pool().stats().alive == 64);
}

TEST_CASE(
    "a model shatters into its surface voxels, each in its own colour", "[game][vfx]"
) {
    stage set;
    auto block = set.world.resource<vw::content::model_registry>().create_unnamed(4, 4, 4);
    block->fill(color_ids::gray[8]);
    block->set_voxel(0, 0, 0, color_ids::red[5]);

    const auto crumble = *set.effects.find("crumble");
    const mat4f placed = math::translation_matrix({50.0F, 10.0F, 0.0F});
    set.effects.shatter(crumble, block->read_view(), placed, {0.0F, 0.0F, 30.0F});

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
        red += set.pool().look(slot) == color_ids::red[5] ? 1U : 0U;
    }
    CHECK(red == 1);
    for (uint32 slot = surface; slot < surface + 5; ++slot) {
        CHECK(set.pool().look(slot) == *set.world.catalog().colors.find("amber_8"));
        CHECK(set.pool().glow(slot) == 1.0F);
        CHECK(math::length(set.pool().position(slot) - vec3f{52.0F, 12.0F, 2.0F}) <= 2.01F);
    }
}

namespace {

struct duel {
    task_executor jobs;
    ecs::world world;
    vw::content::vox_parser_plain parser;
    vw::content::model_library library{
        world.resource<vw::content::model_registry>(), world.catalog(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{parser, library};
    ecs::entity hero;
    ecs::entity bones;

    duel() {
        for (const std::string_view name :
             {"p_humanoid", "p_undead", "p_sword", "p_shield", "p_bow", "p_arrow"}) {
            assets.load_prefab(
                std::string{name}, vw::content::asset_ref{std::format("prefabs/{}.vox", name)}
            );
        }
        auto effects = client::vfx_catalog::load(
            std::string{VW_ASSET_DIR} + "/data/vfx.json", world.catalog()
        );
        REQUIRE(effects.has_value());
        gfx::install_presentation(world);
        client::install_systems(world, assets, {}, std::move(*effects));
        hero  = world.system<game::fighter_system>().spawn();
        bones = world.system<game::fighter_system>().spawn(game::skeleton_recipe);
        world.edit<ecs::transform_component>(bones).set_position({40.0F, 0.0F, 0.0F});
        world.step();
    }

    [[nodiscard]] auto pool() -> gfx::particle_pool& {
        return world.system<gfx::particle_system>().pool();
    }

    [[nodiscard]] auto shown_models(
        ecs::entity fighter
    ) -> uint32 {
        uint32 shown = 0;
        std::vector<ecs::entity> waiting{fighter};
        while (!waiting.empty()) {
            const ecs::entity node = waiting.back();
            waiting.pop_back();
            if (const auto* links = world.try_get<ecs::hierarchy_component>(node)) {
                waiting.insert(waiting.end(), links->children.begin(), links->children.end());
            }
            const auto* model = world.try_get<ecs::model_component>(node);
            shown += model != nullptr && model->has_model() && model->visible ? 1U : 0U;
        }
        return shown;
    }

    auto strike(
        float32 weight, game::strike_manner manner = game::strike_manner::blunt, vec3f travel = {}
    ) -> game::blow_outcome {
        const auto outcome = world.system<game::combat_system>().land({
            .attacker          = hero,
            .target            = bones,
            .action_multiplier = weight,
            .point             = {40.0F, 14.0F, 0.0F},
            .manner            = manner,
            .travel            = travel,
        });
        world.system<game::combat_system>().update(1.0F / 60.0F);
        world.system<client::vfx_system>().update(1.0F / 60.0F);
        return outcome;
    }
};

}  // namespace

TEST_CASE(
    "a wound sprays the innards of the one who was hit, back at the attacker", "[game][vfx]"
) {
    duel fight;
    const auto outcome = fight.strike(0.2F);
    REQUIRE(outcome.result != game::blow_result::killed);
    REQUIRE(outcome.damage > 0);

    const auto sprayed = fight.pool().stats().alive;
    REQUIRE(sprayed > 0);
    for (uint32 slot = 0; slot < sprayed; ++slot) {
        CHECK(fight.pool().look(slot) == color_ids::gray[16]);
        CHECK(fight.pool().velocity(slot).x < 0.0F);
        CHECK(fight.pool().position(slot).x < 40.0F);
    }
    CHECK_FALSE(fight.world.system<client::vfx_system>().is_shattered(fight.bones));
    CHECK(fight.shown_models(fight.bones) > 0);
}

TEST_CASE(
    "a cut throws most of its spray the way the blade went, a thrust straight through",
    "[game][vfx]"
) {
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

    const auto [stab_with, stab_all] =
        sprayed_along(game::strike_manner::thrust, {2.0F, 0.0F, 0.0F});
    CHECK(stab_all > 10);
    CHECK(stab_with * 3 >= stab_all * 2);
    CHECK(stab_with < stab_all);
}

TEST_CASE(
    "the killing blow shatters the body into its own voxels and hides it until it rises",
    "[game][vfx]"
) {
    duel fight;
    const uint32 whole = fight.shown_models(fight.bones);
    REQUIRE(whole > 0);

    const auto outcome = fight.strike(100.0F);
    REQUIRE(outcome.result == game::blow_result::killed);
    auto& effects = fight.world.system<client::vfx_system>();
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

TEST_CASE(
    "a blow turned by a shield throws glowing sparks back at the attacker and no innards",
    "[game][vfx]"
) {
    duel fight;
    fight.world.edit<ecs::transform_component>(fight.bones).set_position({0.0F, 0.0F, -40.0F});
    fight.world.step();
    auto& combat = fight.world.system<game::combat_system>();
    REQUIRE(combat.hold_guard(fight.bones, true));
    fight.pool().clear();

    const auto outcome = combat.land({
        .attacker          = fight.hero,
        .target            = fight.bones,
        .action_multiplier = 0.2F,
        .point             = {0.0F, 14.0F, -36.0F},
    });
    combat.update(1.0F / 60.0F);
    fight.world.system<client::vfx_system>().update(1.0F / 60.0F);
    REQUIRE((
        outcome.result == game::blow_result::blocked || outcome.result == game::blow_result::parried
    ));

    const auto sparks = fight.pool().stats().alive;
    REQUIRE(sparks > 0);
    float32 towards_hero = 0.0F;
    for (uint32 slot = 0; slot < fight.pool().slot_count(); ++slot) {
        CHECK(fight.pool().glow(slot) > 0.0F);
        CHECK(fight.pool().look(slot) != color_ids::gray[16]);
        towards_hero += fight.pool().velocity(slot).z;
    }
    CHECK(towards_hero > 0.0F);
    CHECK(fight.shown_models(fight.bones) > 0);
}

TEST_CASE(
    "a trail lays the same points whether the path is walked in one step or in many", "[game][vfx]"
) {
    const vec3f start{10.0F, 0.0F, 5.0F};
    const vec3f finish{110.0F, 0.0F, 5.0F};
    const auto walked_in = [&](uint32 steps) {
        client::vfx_trail trail{.last = start, .carried = 0.0F};
        std::vector<float32> laid;
        for (uint32 step = 1; step <= steps; ++step) {
            const vec3f now = start +
                ((finish - start) * (static_cast<float32>(step) / static_cast<float32>(steps)));
            trail.advance(
                now, 7.0F, 1.0F / static_cast<float32>(steps), [&](const vec3f& at, float32 age) {
                    CHECK(age >= 0.0F);
                    CHECK(age <= 1.0F / static_cast<float32>(steps) + 0.0001F);
                    laid.push_back(at.x);
                }
            );
        }
        return laid;
    };

    const auto at_once = walked_in(1);
    const auto slowly  = walked_in(37);
    REQUIRE(at_once.size() == 14);
    REQUIRE(slowly.size() == at_once.size());
    for (std::size_t index = 0; index < at_once.size(); ++index) {
        CHECK(
            at_once[index] ==
            Catch::Approx(17.0F + (7.0F * static_cast<float32>(index))).margin(0.01F)
        );
        CHECK(slowly[index] == Catch::Approx(at_once[index]).margin(0.01F));
    }

    client::vfx_trail still{.last = start, .carried = 0.0F};
    still.advance(start, 7.0F, 0.1F, [](const vec3f&, float32) {
        FAIL("a body that stands lays no trail");
    });
}

TEST_CASE(
    "a pulse beats as often over one long frame as over many short ones", "[game][vfx]"
) {
    const auto beats_in = [](uint32 frames) {
        client::vfx_pulse pulse;
        std::vector<float32> ages;
        for (uint32 frame = 0; frame < frames; ++frame) {
            pulse.advance(1.0F / static_cast<float32>(frames), 0.08F, [&](float32 age) {
                ages.push_back(age);
            });
        }
        return ages;
    };
    CHECK(beats_in(1).size() == 12);
    CHECK(beats_in(60).size() == 12);
    CHECK(beats_in(700).size() == 12);

    const auto in_one = beats_in(1);
    for (std::size_t index = 1; index < in_one.size(); ++index) {
        CHECK(in_one[index - 1] - in_one[index] == Catch::Approx(0.08F).margin(0.0001F));
    }
    CHECK(in_one.back() == Catch::Approx(1.0F - (12.0F * 0.08F)).margin(0.0001F));
}

TEST_CASE(
    "an order can be born aged, and its particles start that much older", "[game][vfx]"
) {
    stage set;
    set.effects.play("ring", {.age = 0.4F});
    REQUIRE(set.pool().stats().alive == 32);
    set.pool().step(0.55F, -300.0F, nullptr, nullptr);
    CHECK(set.pool().stats().alive == 32);
    set.pool().step(0.1F, -300.0F, nullptr, nullptr);
    CHECK(set.pool().stats().alive == 0);
}

TEST_CASE(
    "a stunning arrow leaves a trail of smoke and embers along its flight and a plain one none",
    "[game][vfx]"
) {
    const auto trail_of = [](float32 stun_seconds) {
        duel fight;
        fight.pool().clear();
        const auto arrow = fight.assets.get_model("p_arrow", "root");
        REQUIRE(arrow != nullptr);
        static_cast<void>(fight.world.system<game::projectile_system>().launch({
            .model    = vw::content::legacy_model_resource(arrow),
            .position = {0.0F, 60.0F, 200.0F},
            .velocity = {0.0F, 0.0F, 300.0F},
            .owner    = fight.hero,
            .weight   = {.stun_seconds = stun_seconds},
        }));
        for (int32 tick = 0; tick < 12; ++tick) {
            fight.world.step();
        }
        std::vector<vec3f> laid;
        for (uint32 slot = 0; slot < fight.pool().slot_count(); ++slot) {
            if (fight.pool().is_alive(slot)) {
                laid.push_back(fight.pool().position(slot));
            }
        }
        return laid;
    };

    CHECK(trail_of(0.0F).empty());

    const auto laid = trail_of(5.0F);
    REQUIRE(laid.size() >= 6);
    float32 nearest  = laid.front().z;
    float32 farthest = laid.front().z;
    for (const vec3f& at : laid) {
        nearest  = std::min(nearest, at.z);
        farthest = std::max(farthest, at.z);
        CHECK(std::abs(at.x) < 6.0F);
    }
    CHECK(nearest > 195.0F);
    CHECK(farthest - nearest > 30.0F);
}

TEST_CASE(
    "an arrow that breaks crumbles into voxels where it struck", "[game][vfx]"
) {
    duel fight;
    const auto model = fight.assets.get_model("p_arrow", "root");
    REQUIRE(model != nullptr);
    auto& shots = fight.world.system<game::projectile_system>();
    fight.pool().clear();
    const auto arrow   = shots.launch({
          .model    = vw::content::legacy_model_resource(model),
          .position = {0.0F, 14.0F, 0.0F},
          .velocity = {300.0F, 0.0F, 0.0F},
          .owner    = fight.hero,
    });
    std::size_t broken = 0;
    ecs::tick_event_cursor gone;
    for (int32 tick = 0; tick < 30; ++tick) {
        fight.world.step();
        broken += fight.world.tick_events<game::projectile_broken>(gone).size();
    }
    CHECK(broken == 1);
    CHECK_FALSE(fight.world.registry().alive(arrow));
    CHECK(fight.pool().stats().alive >= 10);
}

TEST_CASE(
    "an arrow kept in a body falls out when the body dies instead of crumbling with it",
    "[game][vfx]"
) {
    duel fight;
    const auto model = fight.assets.get_model("p_arrow", "root");
    REQUIRE(model != nullptr);
    auto& shots      = fight.world.system<game::projectile_system>();
    const auto arrow = shots.launch({
        .model        = vw::content::legacy_model_resource(model),
        .position     = {0.0F, 14.0F, 0.0F},
        .velocity     = {300.0F, 0.0F, 0.0F},
        .owner        = fight.hero,
        .leaves       = 0U,
        .keep_in_body = 1.0F,
    });
    for (int32 tick = 0; tick < 30; ++tick) {
        fight.world.step();
    }
    REQUIRE(fight.world.registry().alive(arrow));
    REQUIRE(fight.world.get<game::projectile_component>(arrow).stuck_in == fight.bones);
    REQUIRE(fight.world.get<game::projectile_component>(arrow).kept);

    const auto outcome = fight.strike(100.0F);
    REQUIRE(outcome.result == game::blow_result::killed);

    std::size_t fell_out = 0;
    std::size_t broken   = 0;
    ecs::tick_event_cursor left;
    ecs::tick_event_cursor gone;
    static_cast<void>(fight.world.tick_events<game::projectile_kept>(left));
    static_cast<void>(fight.world.tick_events<game::projectile_broken>(gone));
    for (int32 tick = 0; tick < 3; ++tick) {
        fight.world.step();
        for (const auto& kept : fight.world.tick_events<game::projectile_kept>(left)) {
            CHECK(kept.projectile == arrow);
            CHECK_FALSE(kept.pinned);
            ++fell_out;
        }
        broken += fight.world.tick_events<game::projectile_broken>(gone).size();
    }
    CHECK(fell_out == 1);
    CHECK(broken == 0);
    CHECK_FALSE(fight.world.registry().alive(arrow));

    const auto late = shots.launch({
        .model    = vw::content::legacy_model_resource(model),
        .position = {0.0F, 14.0F, 0.0F},
        .velocity = {300.0F, 0.0F, 0.0F},
        .owner    = fight.hero,
    });
    for (int32 tick = 0; tick < 30; ++tick) {
        fight.world.step();
    }
    REQUIRE(fight.world.registry().alive(late));
    CHECK_FALSE(fight.world.get<game::projectile_component>(late).stuck);
    CHECK(fight.world.get<ecs::transform_component>(late).get_position().x > 60.0F);
}

TEST_CASE(
    "a thin model still shatters into a visible handful, not into a couple of specks", "[game][vfx]"
) {
    duel fight;
    fight.pool().clear();
    const auto model = fight.assets.get_model("p_arrow", "root");
    REQUIRE(model != nullptr);
    auto& effects = fight.world.system<client::vfx_system>();
    effects.shatter(
        *effects.find("death"), model->read_view(), math::identity_matrix(), {0.0F, 0.0F, 0.0F}
    );
    CHECK(fight.pool().stats().alive >= 10);
}

TEST_CASE(
    "a fighter that dies without a blow crumbles where it stands", "[game][vfx]"
) {
    duel fight;
    fight.pool().clear();
    REQUIRE(fight.world.system<game::humanoid_reaction_system>().die(fight.bones));
    auto& effects = fight.world.system<client::vfx_system>();
    effects.update(1.0F / 60.0F);

    CHECK(effects.is_shattered(fight.bones));
    CHECK(fight.shown_models(fight.bones) == 0);
    const auto pieces = fight.pool().stats().alive;
    REQUIRE(pieces > 100);
    float32 drift = 0.0F;
    for (uint32 slot = 0; slot < fight.pool().slot_count(); ++slot) {
        drift += fight.pool().velocity(slot).x;
    }
    CHECK(std::abs(drift / static_cast<float32>(pieces)) < 10.0F);
}

TEST_CASE(
    "the shadow under a fighter goes with the body and comes back with it", "[game][vfx]"
) {
    duel fight;
    fight.world.modify(fight.bones)
        .with(
            ecs::blob_shadow_component{
                .radius           = 10.0F,
                .fall             = 48.0F,
                .strength         = 0.6F,
                .anchor           = {1.0F, -0.5F, 2.0F},
                .height           = 28.0F,
                .use_model_bounds = true,
            }
        );
    auto& reactions = fight.world.system<game::humanoid_reaction_system>();
    auto& effects   = fight.world.system<client::vfx_system>();

    REQUIRE(reactions.die(fight.bones));
    effects.update(1.0F / 60.0F);
    CHECK_FALSE(fight.world.has<ecs::blob_shadow_component>(fight.bones));

    REQUIRE(reactions.revive(fight.bones));
    effects.update(1.0F / 60.0F);
    REQUIRE(fight.world.has<ecs::blob_shadow_component>(fight.bones));
    CHECK(fight.world.get<ecs::blob_shadow_component>(fight.bones).radius == 10.0F);
    const auto& restored_shadow = fight.world.get<ecs::blob_shadow_component>(fight.bones);
    CHECK(restored_shadow.anchor == vec3f{1.0F, -0.5F, 2.0F});
    CHECK(restored_shadow.height == 28.0F);
    CHECK(restored_shadow.use_model_bounds);
}

TEST_CASE(
    "a class ability wraps the fighter in glowing motes that rise while it lasts", "[game][vfx]"
) {
    duel fight;
    auto& held = fight.world.system<game::effects_system>();
    held.grant(fight.hero);
    fight.pool().clear();
    for (int32 tick = 0; tick < 20; ++tick) {
        fight.world.step();
    }
    CHECK(fight.pool().stats().alive == 0);

    held.start(fight.hero, game::effect_kind::fury, 0.5F, game::effect_source::ability);
    for (int32 tick = 0; tick < 20; ++tick) {
        fight.world.step();
    }
    const auto motes = fight.pool().stats().alive;
    REQUIRE(motes > 20);
    const vec3f feet = fight.world.get<ecs::transform_component>(fight.hero).get_position();
    float32 rising   = 0.0F;
    for (uint32 slot = 0; slot < fight.pool().slot_count(); ++slot) {
        if (!fight.pool().is_alive(slot)) {
            continue;
        }
        CHECK(fight.pool().glow(slot) > 0.0F);
        CHECK(std::abs(fight.pool().position(slot).x - feet.x) < 30.0F);
        rising += fight.pool().velocity(slot).y;
    }
    CHECK(rising / static_cast<float32>(motes) > 0.5F);

    for (int32 tick = 0; tick < 120; ++tick) {
        fight.world.step();
    }
    CHECK(fight.pool().stats().alive == 0);
}
