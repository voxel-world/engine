#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.physics;
import vw.game;

using namespace vw;
using keyboard::keys;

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

constexpr int32 units_per_voxel = 8;
constexpr float32 tick_seconds  = 1.0F / 60.0F;

struct fencer {
    job_system jobs;
    ecs::world world;
    asset::vox_parser_plain parser;
    asset::model_library library{
        world.resource<asset::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    asset::asset_storage assets{parser, library};
    ecs::entity player;

    explicit fencer(bool armed = true) {
        assets.load_prefab("p_humanoid", asset::asset_ref{"prefabs/p_humanoid.vox"});
        assets.load_prefab("p_sword", asset::asset_ref{"prefabs/p_sword.vox"});
        assets.load_prefab("p_shield", asset::asset_ref{"prefabs/p_shield.vox"});
        assets.load_prefab("p_bow", asset::asset_ref{"prefabs/p_bow.vox"});
        assets.load_prefab("p_arrow", asset::asset_ref{"prefabs/p_arrow.vox"});
        game::install_systems(world, assets, {}, {}, {}, classes_of_game());
        start_streaming_();

        player = world.system<game::fighter_system>().spawn();
        world.system<ecs::world_grid_system>().modify_view(player).set_view_distance(2);
        world.system<game::control_system>().control_locally(player);
        world.system<game::surface_placement_system>().place(player, {40.0F, 24.0F}, 1.0F);

        settle_();
        if (armed) {
            world.system<game::fighter_system>().arm(player, game::loadout::melee);
            run_for(0.2F);
        }
    }

    auto tick() -> void {
        world.step();
        world.clear_changed();
    }

    auto run_for(float32 seconds) -> void {
        for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += tick_seconds) {
            tick();
        }
    }

    auto tap(keys key) -> void {
        mapper().key(key, true);
        tick();
        mapper().key(key, false);
        tick();
    }

    auto hold(bool down) -> void {
        mapper().button(mouse::buttons::LEFT, down);
    }

    auto click() -> void {
        hold(true);
        tick();
        hold(false);
    }

    auto ticks_until(const std::function<bool()>& done, int32 at_most = 300) -> int32 {
        int32 count = 0;
        while (!done() && count < at_most) {
            tick();
            ++count;
        }
        return count;
    }

    [[nodiscard]] auto mapper() -> game::input_mapper& {
        return world.system<game::control_system>().mapper();
    }

    [[nodiscard]] auto state() const -> game::fighter_view {
        return game::fighter_view{world, player};
    }

    [[nodiscard]] auto tuning() -> game::fighter_tuning {
        return game::fighter_tuning{world};
    }

    [[nodiscard]] auto action_state() const -> const std::string& {
        return world.get<ecs::animation_fsm_component>(player).get_machine(1).get_current_state();
    }

    [[nodiscard]] auto body_state() const -> const std::string& {
        return world.get<ecs::animation_fsm_component>(player).get_machine(0).get_current_state();
    }

    [[nodiscard]] auto step() -> float32 {
        tick();
        const auto wish = world.get<ecs::movement_intent_component>(player).get_wish_velocity();
        return std::sqrt((wish.x * wish.x) + (wish.z * wish.z)) * tick_seconds;
    }

private:
    auto settle_() -> void {
        auto& placement = world.system<game::surface_placement_system>();
        for (int32 frame = 0; frame < 4000 && placement.is_waiting(player); ++frame) {
            tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto& streaming = world.system<ecs::world_grid_system>();
        for (int32 frame = 0; frame < 20000 && streaming.get_stats().pending_count > 0; ++frame) {
            tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto grounded = [&] {
            return world.get<ecs::rigid_body_component>(player).is_grounded();
        };
        for (float32 waited = 0.0F; waited < 3.0F && !grounded(); waited += tick_seconds) {
            tick();
        }
        run_for(0.1F);
    }

    auto start_streaming_() -> void {
        auto& models = world.resource<asset::model_registry>();
        auto& grid   = world.system<ecs::world_grid_system>();

        ecs::perlin_terrain_generator::params terrain{};
        terrain.world_bottom_y = -192;
        terrain.island         = false;

        ecs::plains_biome level{};
        level.height   = 0.0F;
        terrain.biomes = {level};

        grid.set_grid(std::make_unique<ecs::world_grid>(world, units_per_voxel));
        grid.set_loader(
            std::make_unique<ecs::chunk_loader>(
                std::make_unique<ecs::perlin_terrain_generator>(
                    models.get_identity_pool(), models.get_page_pool(), terrain
                ),
                jobs
            )
        );

        const auto viewer = world.create()
                                .with<ecs::transform_component>()
                                .with<ecs::world_view_component>()
                                .get_entity();
        grid.modify_view(viewer).set_view_distance(2);
    }
};

}  // namespace

TEST_CASE("a quick click swings the chain and never charges", "[game][sword]") {
    fencer f;

    f.click();
    f.tick();
    REQUIRE(f.state().sword().get_strike() == game::strike_kind::light);
    REQUIRE(f.action_state() == "attack_1");

    int32 hit_frames = 0;
    f.ticks_until([&] {
        hit_frames += f.state().sword().is_hitting() ? 1 : 0;
        return !f.state().sword().is_swinging();
    });

    REQUIRE(hit_frames > 0);
    REQUIRE(f.state().sword().get_charge_count() == 0);
    REQUIRE_FALSE(f.state().sword().is_charging());
    REQUIRE(f.state().sword().get_strike() == game::strike_kind::none);
}

TEST_CASE("a held press turns the first swing into a charge that strikes on release", "[game][sword]") {
    fencer f;

    f.hold(true);
    float32 travelled = 0.0F;
    int32 hit_frames  = 0;
    const int32 to_charge = f.ticks_until([&] {
        hit_frames += f.state().sword().is_hitting() ? 1 : 0;
        return f.state().sword().is_charging();
    });
    REQUIRE(f.state().sword().is_charging());
    REQUIRE(static_cast<float32>(to_charge) * tick_seconds ==
            Catch::Approx(f.tuning().sword().charge_decide_seconds).margin(0.04F));

    for (int32 frame = 0; frame < 90; ++frame) {
        travelled += f.step();
        hit_frames += f.state().sword().is_hitting() ? 1 : 0;
    }
    REQUIRE(f.state().sword().is_charging());
    REQUIRE(f.state().sword().is_charge_ready());
    REQUIRE_FALSE(f.state().sword().is_swinging());
    REQUIRE(f.action_state() == "charge");
    REQUIRE(f.state().sword().get_swing_count() == 1);
    REQUIRE(hit_frames == 0);
    REQUIRE(travelled == Catch::Approx(0.0F).margin(1.0e-3F));
    REQUIRE(f.state().locomotion().is_attacking());

    f.hold(false);
    f.tick();
    REQUIRE_FALSE(f.state().sword().is_charging());
    REQUIRE(f.state().sword().is_swinging());
    REQUIRE(f.state().sword().is_heavy_strike());
    REQUIRE(f.state().sword().get_swing_count() == 2);
    f.tick();
    REQUIRE(f.action_state() == "charged");

    float32 lunged = 0.0F;
    for (int32 frame = 0; frame < 300 && f.state().sword().is_swinging(); ++frame) {
        lunged += f.step();
        hit_frames += f.state().sword().is_hitting() ? 1 : 0;
    }
    REQUIRE(hit_frames > 0);
    REQUIRE(lunged == Catch::Approx(f.tuning().sword().charged_lunge_distance).margin(2.0F));
    REQUIRE(f.state().sword().get_heavy_strike_count() == 1);

    f.click();
    f.tick();
    REQUIRE(f.state().sword().get_chain_step() == 1);
}

TEST_CASE("a charge let go before it is ready strikes overhead but not heavy", "[game][sword]") {
    fencer f;

    f.hold(true);
    f.ticks_until([&] { return f.state().sword().is_charging(); });
    REQUIRE(f.state().sword().is_charging());
    REQUIRE_FALSE(f.state().sword().is_charge_ready());

    f.hold(false);
    f.tick();

    REQUIRE(f.state().sword().is_swinging());
    REQUIRE(f.state().sword().get_strike() == game::strike_kind::overhead);
    REQUIRE_FALSE(f.state().sword().is_heavy_strike());
    REQUIRE(f.state().sword().get_heavy_strike_count() == 0);
}

TEST_CASE("the charge is ready when its clip says so or the timer runs out", "[game][sword]") {
    fencer f;

    f.hold(true);
    const int32 waited = f.ticks_until([&] { return f.state().sword().is_charge_ready(); });

    REQUIRE(f.state().sword().is_charge_ready());
    REQUIRE(static_cast<float32>(waited) * tick_seconds <= f.tuning().sword().charge_full_seconds + 0.05F);
    REQUIRE(static_cast<float32>(waited) * tick_seconds > f.tuning().sword().charge_decide_seconds);
}

TEST_CASE("the charged pose is held for as long as the button is", "[game][sword]") {
    fencer f;

    f.hold(true);
    f.ticks_until([&] { return f.state().sword().is_charge_ready(); });
    f.run_for(0.3F);
    constexpr std::size_t sword_hand = 2;
    const auto hand =
        f.world.get<ecs::hierarchy_component>(f.state().rig().get_pose()).get_children()[sword_hand];
    const auto where = [&] { return f.world.get<ecs::transform_component>(hand).get_position(); };
    const vec3f held = where();

    f.run_for(2.0F);

    REQUIRE(f.state().sword().is_charging());
    REQUIRE(f.action_state() == "charge");
    REQUIRE(math::length(where() - held) < 0.05F);
}

TEST_CASE("a charge is gathered in the air and through a jump", "[game][sword]") {
    fencer leaper;
    leaper.tap(keys::SPACE);
    leaper.run_for(0.05F);
    REQUIRE_FALSE(leaper.world.get<ecs::rigid_body_component>(leaper.player).is_grounded());

    leaper.hold(true);
    leaper.ticks_until([&] { return leaper.state().sword().is_charging(); });
    REQUIRE(leaper.state().sword().is_charging());
    REQUIRE_FALSE(leaper.world.get<ecs::rigid_body_component>(leaper.player).is_grounded());
    leaper.run_for(0.1F);
    REQUIRE(leaper.state().sword().is_charging());
    REQUIRE_FALSE(leaper.state().locomotion().is_in_stance());

    leaper.hold(false);
    leaper.tick();
    REQUIRE(leaper.state().sword().is_swinging());
    REQUIRE(leaper.state().sword().get_strike() != game::strike_kind::light);

    fencer f;
    f.hold(true);
    f.ticks_until([&] { return f.state().sword().is_charging(); });
    f.tap(keys::SPACE);
    f.run_for(0.1F);
    REQUIRE(f.state().sword().is_charging());
}

TEST_CASE("a charged strike goes where the fencer looks, not where it strafes", "[game][sword]") {
    fencer f;
    f.mapper().key(keys::D, true);
    f.hold(true);
    f.ticks_until([&] { return f.state().sword().is_charge_ready(); });
    f.run_for(0.2F);

    const auto look     = f.world.get<game::control_component>(f.player).get_frame().look_direction();
    const vec3f forward = math::normalize(vec3f{look.x, 0.0F, look.z});
    f.hold(false);
    f.tick();

    REQUIRE(f.state().sword().is_heavy_strike());
    REQUIRE(math::dot(f.state().sword().get_attack_direction(), forward) > 0.99F);
}

TEST_CASE("a dodge drops the charge without a strike", "[game][sword]") {
    for (const keys escape : {keys::LEFT_CONTROL}) {
        fencer f;

        f.hold(true);
        f.ticks_until([&] { return f.state().sword().is_charging(); });
        REQUIRE(f.state().sword().is_charging());

        f.mapper().key(escape, true);
        f.tick();
        f.mapper().key(escape, false);
        f.run_for(0.1F);
        REQUIRE_FALSE(f.state().sword().is_charging());
        REQUIRE_FALSE(f.state().sword().is_swinging());

        f.hold(false);
        f.run_for(1.5F);
        REQUIRE(f.state().sword().get_swing_count() == 1);
        REQUIRE(f.state().sword().get_heavy_strike_count() == 0);
        REQUIRE(f.action_state() == "none");
    }
}

TEST_CASE("holding the second strike of the chain does not charge", "[game][sword]") {
    fencer f;

    f.click();
    f.ticks_until([&] { return f.state().sword().can_cancel(); });
    REQUIRE(f.state().sword().can_cancel());

    f.hold(true);
    f.run_for(1.0F);

    REQUIRE(f.state().sword().get_swing_count() == 2);
    REQUIRE(f.state().sword().get_charge_count() == 0);
    REQUIRE_FALSE(f.state().sword().is_charging());
}

TEST_CASE("the whirl and the pommel strike need a sword in the hand", "[game][sword]") {
    fencer bare{false};
    bare.tap(keys::Q);
    bare.tap(keys::E);
    bare.run_for(0.3F);
    REQUIRE(bare.state().sword().get_whirl_count() == 0);
    REQUIRE(bare.state().sword().get_pommel_count() == 0);
    REQUIRE(bare.action_state() == "none");

    fencer archer{false};
    archer.world.system<game::fighter_system>().arm(archer.player, game::loadout::bow);
    archer.run_for(0.2F);
    archer.tap(keys::Q);
    archer.tap(keys::E);
    archer.run_for(0.3F);
    REQUIRE(archer.state().sword().get_whirl_count() == 0);
    REQUIRE(archer.state().sword().get_pommel_count() == 0);

    fencer f;
    f.tap(keys::Q);
    REQUIRE(f.state().sword().get_whirl_count() == 1);
    REQUIRE(f.state().sword().get_strike() == game::strike_kind::whirl);
    REQUIRE(f.action_state() == "whirl");

    f.ticks_until([&] { return f.state().sword().can_cancel(); });
    REQUIRE(f.state().sword().can_cancel());
    f.tap(keys::E);
    REQUIRE(f.state().sword().get_pommel_count() == 1);
    REQUIRE(f.state().sword().get_strike() == game::strike_kind::pommel);
    REQUIRE(f.action_state() == "pommel");
    REQUIRE(f.state().sword().get_chain_step() == 0);
}

TEST_CASE("an ability pressed mid-swing waits for the cancel window", "[game][sword]") {
    fencer f;
    f.tuning().drive().input_buffer_seconds = 0.03F;

    f.click();
    f.ticks_until([&] { return f.state().sword().is_hitting(); });
    f.tap(keys::Q);
    REQUIRE(f.state().sword().get_whirl_count() == 0);

    f.ticks_until([&] { return f.state().sword().can_cancel(); });
    f.tap(keys::Q);
    REQUIRE(f.state().sword().get_whirl_count() == 1);
}

TEST_CASE("the whirl turns the body full turns around and leaves it as it was", "[game][sword]") {
    fencer f;
    const auto facing_before = f.world.get<ecs::transform_component>(f.player).get_rotation();

    f.tap(keys::Q);
    float32 furthest   = 0.0F;
    float32 widest_hop = 0.0F;
    float32 previous   = 0.0F;
    float32 last_hop   = 0.0F;
    float32 sharpest   = 0.0F;
    int32 hit_frames   = 0;
    std::set<std::string> states;
    std::set<game::whirl_phase> phases;
    f.ticks_until([&] {
        const float32 now = f.state().sword().get_whirl_turn_degrees();
        const float32 hop = std::remainder(now - previous, 360.0F);
        widest_hop        = std::max(widest_hop, std::abs(hop));
        sharpest          = std::max(sharpest, std::abs(hop - last_hop));
        last_hop          = hop;
        states.insert(std::string{f.action_state()});
        phases.insert(f.state().sword().get_whirl_phase());
        furthest          = std::max(furthest, std::abs(now));
        previous          = now;
        hit_frames += f.state().sword().is_hitting() ? 1 : 0;
        return !f.state().sword().is_swinging();
    });

    REQUIRE(hit_frames > 0);
    REQUIRE(furthest > (f.tuning().sword().whirl_turns * 360.0F) - 60.0F);
    REQUIRE(widest_hop < 30.0F);
    REQUIRE(sharpest < 1.0F);
    REQUIRE(states.contains("whirl"));
    REQUIRE(states.contains("whirl_spin"));
    REQUIRE(states.contains("whirl_end"));
    REQUIRE(phases.contains(game::whirl_phase::gathering));
    REQUIRE(phases.contains(game::whirl_phase::spinning));
    REQUIRE(phases.contains(game::whirl_phase::braking));
    REQUIRE(f.state().sword().get_whirl_turn_degrees() == Catch::Approx(0.0F).margin(1.0e-3F));

    const auto pose = f.world.get<ecs::transform_component>(f.state().rig().get_pose()).get_rotation();
    REQUIRE(std::abs(pose.y) < 0.01F);
    const auto facing_after = f.world.get<ecs::transform_component>(f.player).get_rotation();
    const vec3f look = f.world.get<game::control_component>(f.player).get_frame().look_forward_flat();
    REQUIRE_FALSE(math::approx_equal(facing_before, facing_after));
    REQUIRE(std::abs(math::dot(facing_after, math::quat_look_y(look))) == Catch::Approx(1.0F).margin(1.0e-3F));
}

TEST_CASE("a whirl of many turns is not cut short", "[game][sword]") {
    fencer f;
    f.tuning().sword().whirl_turns = 5.0F;

    f.tap(keys::Q);
    float32 furthest = 0.0F;
    f.ticks_until([&] {
        furthest = std::max(furthest, std::abs(f.state().sword().get_whirl_turn_degrees()));
        return !f.state().sword().is_swinging();
    }, 900);

    REQUIRE(furthest > (5.0F * 360.0F) - 60.0F);
    REQUIRE(f.state().sword().get_whirl_turn_degrees() == Catch::Approx(0.0F).margin(1.0e-3F));
}

TEST_CASE("the pommel strike takes a step forward", "[game][sword]") {
    fencer f;

    f.tap(keys::E);
    REQUIRE(f.state().sword().get_strike() == game::strike_kind::pommel);

    float32 travelled = 0.0F;
    int32 hit_frames  = 0;
    for (int32 frame = 0; frame < 300 && f.state().sword().is_swinging(); ++frame) {
        travelled += f.step();
        hit_frames += f.state().sword().is_hitting() ? 1 : 0;
    }

    REQUIRE(hit_frames > 0);
    REQUIRE(travelled == Catch::Approx(f.tuning().sword().pommel_lunge_distance).margin(1.5F));
}

TEST_CASE("the charge lets the fencer walk at a slowed pace", "[game][sword]") {
    fencer f;
    const float32 speed = f.world.system<game::body_drive_system>().tuning().run_speed;

    f.mapper().key(keys::W, true);
    f.hold(true);
    f.ticks_until([&] { return f.state().sword().is_charge_ready(); });
    f.run_for(0.3F);
    REQUIRE(f.state().sword().is_charging());

    const auto wish    = f.world.get<ecs::movement_intent_component>(f.player).get_wish_velocity();
    const float32 pace = std::sqrt((wish.x * wish.x) + (wish.z * wish.z));
    REQUIRE(f.state().locomotion().is_in_stance());
    REQUIRE_FALSE(f.state().shield().is_guarding());
    REQUIRE(
        pace ==
        Catch::Approx(speed * f.tuning().drive().guard_speed_scale * f.tuning().sword().charge_move_scale)
            .margin(speed * 0.1F)
    );
}

TEST_CASE("the whirl lets the fencer walk at half pace", "[game][sword]") {
    fencer f;
    const float32 speed = f.world.system<game::body_drive_system>().tuning().run_speed;

    f.mapper().key(keys::W, true);
    f.run_for(0.6F);
    f.tap(keys::Q);
    f.run_for(0.25F);
    REQUIRE(f.state().sword().get_strike() == game::strike_kind::whirl);

    const auto wish    = f.world.get<ecs::movement_intent_component>(f.player).get_wish_velocity();
    const float32 pace = std::sqrt((wish.x * wish.x) + (wish.z * wish.z));
    REQUIRE(pace == Catch::Approx(speed * f.tuning().sword().whirl_move_scale).margin(speed * 0.1F));
}

TEST_CASE("a hit staggers: it drops what the hands did and locks the body", "[game][blow]") {
    fencer f;
    f.hold(true);
    f.ticks_until([&] { return f.state().sword().is_charging(); });
    REQUIRE(f.state().sword().is_charging());

    REQUIRE(f.world.system<game::humanoid_reaction_system>().stagger(f.player));
    f.tick();
    f.tick();
    REQUIRE(f.state().status().get_staggers() == 1);
    REQUIRE_FALSE(f.state().sword().is_charging());
    REQUIRE(f.state().status().is_body_locked());
    REQUIRE(f.body_state() == "hit_react");
    f.hold(false);

    const uint32 swings = f.state().sword().get_swing_count();
    const uint32 dodges = f.state().dodge().get_dodge_count();
    f.click();
    f.tap(keys::LEFT_CONTROL);
    f.tap(keys::Q);
    REQUIRE(f.state().sword().get_swing_count() == swings);
    REQUIRE(f.state().dodge().get_dodge_count() == dodges);
    REQUIRE(f.state().sword().get_whirl_count() == 0);

    f.ticks_until([&] { return !f.state().status().is_body_locked(); });
    REQUIRE_FALSE(f.state().status().is_body_locked());
    f.run_for(0.4F);
    REQUIRE(f.body_state() == "idle");

    f.click();
    f.tick();
    REQUIRE(f.state().sword().get_swing_count() == swings + 1);
}

TEST_CASE("the guard breaks only while it is up", "[game][blow]") {
    fencer f;
    REQUIRE_FALSE(f.world.system<game::shield_moves_system>().break_guard(f.player));

    f.mapper().button(mouse::buttons::RIGHT, true);
    f.run_for(0.2F);
    REQUIRE(f.state().shield().is_guarding());
    REQUIRE(f.world.system<game::shield_moves_system>().break_guard(f.player));
    f.tick();
    f.tick();

    REQUIRE(f.state().shield().get_guard_breaks() == 1);
    REQUIRE_FALSE(f.state().shield().is_guarding());
    REQUIRE(f.body_state() == "guard_break");
}

TEST_CASE("the dead stay locked until revived", "[game][blow]") {
    fencer f;
    REQUIRE_FALSE(f.world.system<game::humanoid_reaction_system>().revive(f.player));
    REQUIRE(f.world.system<game::humanoid_reaction_system>().die(f.player));
    REQUIRE_FALSE(f.world.system<game::humanoid_reaction_system>().die(f.player));
    f.tick();
    f.tick();
    REQUIRE(f.state().status().is_dead());
    REQUIRE_FALSE(f.world.system<game::humanoid_reaction_system>().stagger(f.player));

    f.mapper().key(keys::W, true);
    f.mapper().button(mouse::buttons::RIGHT, true);
    f.click();
    f.tap(keys::SPACE);
    f.run_for(3.0F);
    REQUIRE(f.state().status().is_body_locked());
    REQUIRE_FALSE(f.state().locomotion().is_in_stance());
    REQUIRE_FALSE(f.state().sword().is_swinging());
    const auto wish = f.world.get<ecs::movement_intent_component>(f.player).get_wish_velocity();
    REQUIRE(std::abs(wish.x) + std::abs(wish.z) < 1.0e-3F);
    f.mapper().key(keys::W, false);
    f.mapper().button(mouse::buttons::RIGHT, false);

    REQUIRE(f.world.system<game::humanoid_reaction_system>().revive(f.player));
    f.run_for(0.5F);
    REQUIRE_FALSE(f.state().status().is_dead());
    REQUIRE_FALSE(f.state().status().is_body_locked());
    REQUIRE(f.body_state() == "idle");
}

TEST_CASE("the player can wear another body of the same rig and keep moving", "[game][body]") {
    fencer f;
    f.assets.load_prefab("p_skeleton", asset::asset_ref{"prefabs/p_skeleton.vox"});

    constexpr std::size_t head_part = 1;
    const auto head =
        f.world.get<ecs::hierarchy_component>(f.state().rig().get_pose()).get_children()[head_part];
    const auto worn = [&] { return f.world.get<ecs::model_component>(head).get_model(); };
    const auto human = worn();

    REQUIRE_FALSE(f.world.system<game::humanoid_system>().wear(f.player, "p_nobody"));
    REQUIRE(worn() == human);

    REQUIRE(f.world.system<game::humanoid_system>().wear(f.player, "p_skeleton"));
    const auto skull = worn();
    REQUIRE(skull != human);
    REQUIRE(skull == f.assets.get_model("p_skeleton", "head"));

    f.click();
    f.tick();
    REQUIRE(f.state().sword().get_swing_count() == 1);
    REQUIRE(f.action_state() == "attack_1");

    REQUIRE(f.world.system<game::humanoid_system>().wear(f.player, "p_humanoid"));
    REQUIRE(worn() == human);
}

namespace {

struct duel {
    fencer f;

    explicit duel(bool armed = true) : f{armed} {
        f.world.system<ecs::transform_system>().modify(f.player).set_rotation(
            math::quat_look_y(look())
        );
    }

    [[nodiscard]] auto look() const -> vec3f {
        return f.world.get<game::control_component>(f.player).get_frame().look_forward_flat();
    }

    [[nodiscard]] auto spot_ahead(float32 ahead, float32 aside = 0.0F) const -> vec3f {
        const vec3f at      = f.world.get<ecs::transform_component>(f.player).get_position();
        const vec3f forward = look();
        return at + forward * ahead + vec3f{forward.z, 0.0F, -forward.x} * aside;
    }

    [[nodiscard]] auto stand_ahead(float32 ahead, float32 aside = 0.0F) -> ecs::entity {
        const auto target = f.world.system<game::fighter_system>().spawn();
        f.world.system<ecs::transform_system>().modify(target).set_position(spot_ahead(ahead, aside));
        return target;
    }

    [[nodiscard]] auto blade() const -> const game::strike_component& {
        const auto weapon = f.world.get<game::equipment_component>(f.player).get_item_entity(
            game::hand_side::right
        );
        return f.world.get<game::strike_component>(weapon);
    }

    auto swing_once() -> void {
        f.click();
        f.ticks_until([&] { return f.state().sword().is_swinging(); });
        f.ticks_until([&] { return !f.state().sword().is_swinging(); });
    }
};

}  // namespace

// см. docs/ENGINE.md#касания
TEST_CASE("a swing touches the fighter in the blade's path, and only once", "[game][strike]") {
    duel d;
    const auto target = d.stand_ahead(18.0F);
    d.f.run_for(0.3F);
    REQUIRE(d.blade().get_touch_count() == 0);

    d.swing_once();
    REQUIRE(d.blade().get_touch_count() == 1);
    REQUIRE(d.blade().get_last_zone() != game::body_zone::none);
    REQUIRE(d.blade().get_last_zone() != game::body_zone::shield);
    REQUIRE(target.is_valid());

    d.f.run_for(0.5F);
    d.swing_once();
    REQUIRE(d.blade().get_touch_count() == 2);
}

TEST_CASE("a swing at the air touches nobody", "[game][strike]") {
    duel d;
    static_cast<void>(d.stand_ahead(90.0F));
    d.f.run_for(0.3F);

    d.swing_once();
    REQUIRE(d.blade().get_touch_count() == 0);
}

TEST_CASE("a blade that only rests against a fighter does not touch it", "[game][strike]") {
    duel d;
    static_cast<void>(d.stand_ahead(14.0F));
    d.f.run_for(1.0F);

    REQUIRE_FALSE(d.blade().is_open());
    REQUIRE(d.blade().get_touch_count() == 0);
}

TEST_CASE("one swing cuts both fighters standing side by side", "[game][strike]") {
    duel d;
    static_cast<void>(d.stand_ahead(18.0F, -7.0F));
    static_cast<void>(d.stand_ahead(18.0F, 7.0F));
    d.f.run_for(0.3F);

    d.swing_once();
    REQUIRE(d.blade().get_touch_count() == 2);
}

TEST_CASE("a hurtbox is entered by a segment that crosses the part and by no other", "[game][strike]") {
    duel d;
    const auto target = d.stand_ahead(60.0F);
    d.f.run_for(0.3F);

    const auto head     = game::fighter_view{d.f.world, target}.rig().get_head();
    const vec3f middle  = d.f.world.get<ecs::transform_component>(head).get_world_matrix() *
        vec3f{0.0F, 0.0F, 0.0F};
    const vec3f before  = middle - vec3f{0.0F, 0.0F, 30.0F};
    const vec3f beyond  = middle + vec3f{0.0F, 0.0F, 30.0F};
    const vec3f above   = vec3f{0.0F, 60.0F, 0.0F};

    const auto entered = game::hurtbox_entry(d.f.world, head, before, beyond, 0.0F);
    REQUIRE(entered.has_value());
    REQUIRE(*entered > 0.0F);
    REQUIRE(*entered < 30.0F);
    REQUIRE_FALSE(game::hurtbox_entry(d.f.world, head, before + above, beyond + above, 0.0F));
    REQUIRE_FALSE(game::hurtbox_entry(d.f.world, head, before, before + vec3f{0.0F, 0.0F, 5.0F}, 0.0F));
    REQUIRE(game::hurtbox_entry(d.f.world, head, middle, middle, 0.0F) == 0.0F);
    REQUIRE(d.f.world.get<game::hurtbox_component>(head).get_zone() == game::body_zone::head);
    REQUIRE(d.f.world.get<game::hurtbox_component>(head).get_owner() == target);
}

namespace {

auto undead_ahead(duel& d, float32 ahead) -> ecs::entity {
    auto recipe = game::skeleton_recipe;
    recipe.body = "p_humanoid";
    recipe.arms = game::loadout::unarmed;
    const auto target = d.f.world.system<game::fighter_system>().spawn(recipe);
    d.f.world.system<ecs::transform_system>().modify(target).set_position(d.spot_ahead(ahead));
    return target;
}

auto without_luck(duel& d) -> void {
    auto stats        = d.f.world.get<game::combat_stats_component>(d.f.player);
    stats.crit_chance = 0.0F;
    d.f.world.modify(d.f.player).with(game::combat_stats_component{stats});
}

}  // namespace

// см. docs/ENGINE.md#урон-и-здоровье
TEST_CASE("the damage formula agrees with the balance calculator on every stored case", "[game][combat]") {
    std::ifstream cases{std::filesystem::path{VW_ASSET_DIR} / ".." / "tests" / "data" / "combat_cases.txt"};
    REQUIRE(cases.is_open());

    const game::combat_rules rules;
    int32 checked = 0;
    float32 weapon = 0.0F, attribute = 0.0F, action = 0.0F, zone = 0.0F, spread = 0.0F;
    float32 armor = 0.0F, shield = 0.0F, outgoing = 0.0F, taken = 0.0F;
    int32 crit = 0;
    uint32 tier = 1;
    while (cases >> weapon >> attribute >> action >> zone >> spread >> crit >> armor >> tier >> shield >>
           outgoing >> taken) {
        const float32 ours = game::outgoing_damage(rules, {
            .weapon_damage     = weapon,
            .main_attribute    = attribute,
            .action_multiplier = action,
            .state_multiplier  = 1.0F,
            .zone_multiplier   = zone,
            .spread            = spread,
            .crit              = crit != 0,
        });
        const float32 ours_taken = game::taken_damage(
            rules, ours, {.armor = armor, .attacker_tier = tier, .block_threshold = shield}
        );
        INFO("case " << checked);
        REQUIRE(ours == Catch::Approx(outgoing).epsilon(1.0e-4));
        REQUIRE(ours_taken == Catch::Approx(taken).epsilon(1.0e-4));
        ++checked;
    }
    REQUIRE(checked > 1000);

    const game::character_rules body;
    REQUIRE(game::health_of(body, body.body_vitality) == 60.0F);
    REQUIRE(game::health_of(body, body.body_vitality + 4.0F) == 100.0F);
    REQUIRE(game::zone_multiplier(rules, game::body_zone::head) == 1.5F);
    REQUIRE(game::zone_multiplier(rules, game::body_zone::limb) == 0.75F);
}

TEST_CASE("a skeleton falls to the fourth blow of the sword and the spread never changes that", "[game][combat]") {
    for (const uint32 seed : {1U, 2U, 3U, 4U, 5U}) {
        duel d;
        without_luck(d);
        const auto target = undead_ahead(d, 60.0F);
        auto& combat      = d.f.world.system<game::combat_system>();
        d.f.world.system<game::dice_system>().set_seed(seed);
        const auto blow = [&](float32 multiplier) {
            return combat.land({.attacker = d.f.player, .target = target, .action_multiplier = multiplier});
        };

        INFO("seed " << seed);
        REQUIRE(blow(1.0F).result == game::blow_result::staggered);
        REQUIRE(blow(1.0F).damage == 10);
        const int32 finisher = blow(1.5F).damage;
        REQUIRE(finisher >= 14);
        REQUIRE(finisher <= 16);
        REQUIRE(game::fighter_view{d.f.world, target}.vigor().get_health() == 20 - finisher);
        REQUIRE(blow(1.0F).result == game::blow_result::killed);
        REQUIRE(blow(1.0F).result == game::blow_result::ignored);

        d.f.run_for(0.1F);
        REQUIRE(game::fighter_view{d.f.world, target}.status().is_dead());

        combat.restore(target);
        REQUIRE(game::fighter_view{d.f.world, target}.vigor().get_health() == 40);
    }
}

TEST_CASE("a light blow does not break the stride of a steady fighter, a heavy one does", "[game][combat]") {
    duel d;
    const auto skeleton = undead_ahead(d, 60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();

    const auto light = combat.land({.attacker = skeleton, .target = d.f.player});
    REQUIRE(light.result == game::blow_result::hurt);
    REQUIRE(light.damage >= 17);
    REQUIRE(light.damage <= 19);

    const auto heavy = combat.land(
        {.attacker = skeleton, .target = d.f.player, .power = game::strike_power::heavy}
    );
    REQUIRE(heavy.result == game::blow_result::staggered);
    d.f.run_for(0.05F);
    REQUIRE(d.f.state().status().is_body_locked());
}

TEST_CASE("a dodge's invulnerable frames shrug a hit off", "[game][blow]") {
    duel d;
    const auto skeleton = undead_ahead(d, 60.0F);
    d.f.mapper().key(keys::LEFT_CONTROL, true);
    d.f.tick();
    d.f.mapper().key(keys::LEFT_CONTROL, false);
    d.f.ticks_until([&] { return d.f.state().dodge().is_invulnerable(); });
    REQUIRE(d.f.state().dodge().is_invulnerable());

    const auto shrugged = d.f.world.system<game::combat_system>().land(
        {.attacker = skeleton, .target = d.f.player, .power = game::strike_power::heavy}
    );
    REQUIRE(shrugged.result == game::blow_result::ignored);
    d.f.tick();
    REQUIRE(d.f.state().status().get_staggers() == 0);
}

TEST_CASE("a zone changes the damage of an arrow and never of a blade", "[game][combat]") {
    duel d;
    without_luck(d);
    const auto target = undead_ahead(d, 60.0F);
    auto& combat      = d.f.world.system<game::combat_system>();

    const auto cut = combat.land({.attacker = d.f.player, .target = target, .zone = game::body_zone::head});
    REQUIRE(cut.damage == 10);
    combat.restore(target);

    const auto shot = combat.land(
        {.attacker = d.f.player, .target = target, .zone = game::body_zone::head, .ranged = true}
    );
    REQUIRE(shot.damage >= 14);
    REQUIRE(shot.damage <= 16);
    combat.restore(target);

    const auto graze = combat.land(
        {.attacker = d.f.player, .target = target, .zone = game::body_zone::limb, .ranged = true}
    );
    REQUIRE(graze.damage >= 7);
    REQUIRE(graze.damage <= 8);
}

TEST_CASE("fighters of one side cannot hurt each other", "[game][combat]") {
    duel d;
    const auto friendly = d.stand_ahead(60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();

    REQUIRE(combat.land({.attacker = d.f.player, .target = friendly}).result == game::blow_result::ignored);
    REQUIRE(game::fighter_view{d.f.world, friendly}.vigor().get_health() == 100);
}

TEST_CASE("a swing that reaches a skeleton takes its health", "[game][combat]") {
    duel d;
    without_luck(d);
    const auto target = undead_ahead(d, 18.0F);
    d.f.run_for(0.3F);

    d.swing_once();
    REQUIRE(game::fighter_view{d.f.world, target}.vigor().get_health() == 30);
    REQUIRE(game::fighter_view{d.f.world, target}.status().get_staggers() == 1);
}

namespace {

auto without_stop(duel& d) -> void {
    auto& tuning              = d.f.world.system<game::impact_system>().tuning();
    tuning.light_stop_seconds = 0.0F;
    tuning.heavy_stop_seconds = 0.0F;
}

}  // namespace

// см. docs/ENGINE.md#отдача
TEST_CASE("a blow that lands stops both fighters for a moment and then lets them go", "[game][impact]") {
    duel d;
    without_luck(d);
    const auto target = undead_ahead(d, 18.0F);
    d.f.run_for(0.3F);

    d.f.click();
    d.f.ticks_until([&] { return d.blade().get_touch_count() == 1; });
    REQUIRE(d.f.state().status().get_freeze_seconds_left() == Catch::Approx(0.06F));
    REQUIRE(game::fighter_view{d.f.world, target}.status().get_freeze_seconds_left() == Catch::Approx(0.06F));
    REQUIRE(d.f.world.get<ecs::animation_player_component>(d.f.player).get_time_scale() == 0.0F);

    d.f.tick();
    d.f.tick();
    REQUIRE(d.f.state().status().is_frozen());
    const float32 held_at = d.f.world.get<ecs::animation_player_component>(d.f.player).get_layer(1).time;
    const vec3f stood_at  = d.f.world.get<ecs::transform_component>(d.f.player).get_position();
    d.f.tick();
    REQUIRE(d.f.world.get<ecs::animation_player_component>(d.f.player).get_layer(1).time == held_at);
    REQUIRE(d.f.world.get<ecs::transform_component>(d.f.player).get_position().z == Catch::Approx(stood_at.z));

    d.f.run_for(0.1F);
    REQUIRE_FALSE(d.f.state().status().is_frozen());
    REQUIRE(d.f.world.get<ecs::animation_player_component>(d.f.player).get_time_scale() == 1.0F);
    REQUIRE(d.f.world.get<ecs::animation_player_component>(d.f.player).get_layer(1).time != held_at);

    d.f.ticks_until([&] { return !d.f.state().sword().is_swinging(); });
    REQUIRE_FALSE(d.f.state().sword().is_swinging());
    REQUIRE(d.blade().get_touch_count() == 1);
}

TEST_CASE("a strike pressed while the blow holds the fighters still is not lost", "[game][impact]") {
    duel d;
    without_luck(d);
    d.f.world.system<game::impact_system>().tuning().light_stop_seconds = 0.2F;
    d.f.tuning().drive().input_buffer_seconds                            = 1.0F;
    static_cast<void>(undead_ahead(d, 18.0F));
    d.f.run_for(0.3F);

    d.f.click();
    d.f.ticks_until([&] { return d.f.state().status().is_frozen(); });
    REQUIRE(d.f.state().status().is_frozen());
    d.f.click();
    d.f.ticks_until([&] { return d.f.state().sword().get_swing_count() == 2; });
    REQUIRE(d.f.state().sword().get_swing_count() == 2);
}

TEST_CASE("a struck fighter flashes and the flash fades out", "[game][impact]") {
    duel d;
    without_luck(d);
    const auto target = undead_ahead(d, 18.0F);
    d.f.world.system<game::fighter_system>().arm(target, game::loadout::melee);
    d.f.run_for(0.3F);
    const auto head = game::fighter_view{d.f.world, target}.rig().get_head();
    REQUIRE(d.f.world.try_get<ecs::flash_component>(head) == nullptr);

    d.f.click();
    d.f.ticks_until([&] { return d.blade().get_touch_count() == 1; });
    const auto& flash = d.f.world.get<ecs::flash_component>(head);
    REQUIRE(flash.get_strength() == 1.0F);
    const voxel red = d.f.world.system<game::impact_system>().tuning().flash_color;
    REQUIRE(flash.get_color() == red);
    REQUIRE(flash.packed() > static_cast<float32>(red.value));
    REQUIRE(flash.packed() < static_cast<float32>(red.value) + 1.0F);
    const auto sword = d.f.world.get<game::equipment_component>(target).get_item_entity(game::hand_side::right);
    REQUIRE(sword.is_valid());
    REQUIRE(d.f.world.try_get<ecs::flash_component>(sword) == nullptr);
    REQUIRE(d.f.world.try_get<ecs::flash_component>(d.f.state().rig().get_head()) == nullptr);

    d.f.tick();
    REQUIRE(flash.get_strength() < 1.0F);
    REQUIRE(flash.get_strength() > 0.0F);
    d.f.run_for(0.1F);
    REQUIRE(flash.get_strength() == 0.0F);
    REQUIRE(flash.packed() == static_cast<float32>(flash.get_color().value));
}

TEST_CASE("a blow pushes the struck fighter away only when the move says so", "[game][impact]") {
    duel d;
    without_luck(d);
    const auto target = undead_ahead(d, 60.0F);
    auto& combat      = d.f.world.system<game::combat_system>();
    d.f.run_for(0.3F);
    const auto along = [&] {
        return math::dot(d.f.world.get<ecs::transform_component>(target).get_position(), d.look());
    };
    const float32 stood_at = along();

    static_cast<void>(combat.land({.attacker = d.f.player, .target = target}));
    d.f.run_for(0.3F);
    REQUIRE(d.f.world.get<game::impact_component>(target).get_pushes() == 0);
    REQUIRE(along() == Catch::Approx(stood_at).margin(0.5F));

    combat.restore(target);
    static_cast<void>(combat.land({.attacker = d.f.player, .target = target, .push = 250.0F}));
    d.f.run_for(0.5F);
    REQUIRE(d.f.world.get<game::impact_component>(target).get_pushes() == 1);
    REQUIRE(along() > stood_at + 3.0F);
}

TEST_CASE("the whirl throws back the fighter it cuts, once the blow lets go", "[game][impact]") {
    duel d;
    without_luck(d);
    const auto target = undead_ahead(d, 18.0F);
    d.f.run_for(0.3F);
    const auto along = [&] {
        return math::dot(d.f.world.get<ecs::transform_component>(target).get_position(), d.look());
    };
    const float32 stood_at = along();

    d.f.tap(keys::Q);
    d.f.ticks_until([&] { return d.blade().get_touch_count() >= 1; });
    REQUIRE(d.blade().get_touch_count() >= 1);
    REQUIRE(d.f.world.get<game::impact_component>(target).get_pushes() == 0);
    REQUIRE(along() == Catch::Approx(stood_at).margin(0.5F));

    d.f.ticks_until([&] { return !d.f.state().sword().is_swinging(); });
    d.f.run_for(0.5F);
    REQUIRE(d.f.world.get<game::impact_component>(target).get_pushes() == 1);
    REQUIRE(along() > stood_at + 3.0F);
}

TEST_CASE("a chain of three pushes back with its last blow only", "[game][impact]") {
    duel d;
    without_luck(d);
    const auto target = undead_ahead(d, 18.0F);
    auto stats        = d.f.world.get<game::combat_stats_component>(d.f.player);
    stats.weapon_damage = 1.0F;
    d.f.world.modify(d.f.player).with(game::combat_stats_component{stats});
    d.f.run_for(0.3F);

    for (uint32 blow = 1; blow <= 3; ++blow) {
        d.f.click();
        d.f.ticks_until([&] { return d.f.state().sword().get_swing_count() == blow; });
        d.f.ticks_until([&] { return d.f.state().sword().can_cancel() || !d.f.state().sword().is_swinging(); });
        if (blow < 3) {
            REQUIRE(d.f.world.get<game::impact_component>(target).get_pushes() == 0);
        }
    }
    d.f.run_for(0.5F);
    REQUIRE(d.f.state().sword().get_chain_step() == 3);
    REQUIRE(d.f.world.get<game::impact_component>(target).get_pushes() == 1);
}

TEST_CASE("a heavy blow shakes the view of both fighters, a light one does not", "[game][impact]") {
    duel d;
    without_luck(d);
    const auto target = undead_ahead(d, 60.0F);
    auto& combat      = d.f.world.system<game::combat_system>();
    auto& impacts     = d.f.world.system<game::impact_system>();
    d.f.run_for(0.3F);

    static_cast<void>(combat.land({.attacker = d.f.player, .target = target}));
    d.f.tick();
    REQUIRE(impacts.shake_of(d.f.player) == 0.0F);
    REQUIRE(impacts.shake_of(target) == 0.0F);

    combat.restore(target);
    static_cast<void>(
        combat.land({.attacker = d.f.player, .target = target, .power = game::strike_power::heavy})
    );
    d.f.tick();
    REQUIRE(impacts.shake_of(d.f.player) > 0.0F);
    REQUIRE(impacts.shake_of(target) > 0.0F);

    d.f.run_for(0.5F);
    REQUIRE(impacts.shake_of(d.f.player) == 0.0F);
}

// см. docs/ENGINE.md#коллайдер
TEST_CASE("the pommel strikes with the pommel box and the chain with the blade", "[game][strike]") {
    duel d;
    d.f.click();
    d.f.ticks_until([&] { return d.f.state().sword().is_hitting(); });
    REQUIRE(d.blade().get_box_name() == game::blade_box_name);
    d.f.ticks_until([&] { return !d.f.state().sword().is_swinging(); });
    d.f.run_for(0.5F);

    d.f.tap(keys::E);
    d.f.ticks_until([&] { return d.f.state().sword().is_hitting(); });
    REQUIRE(d.f.state().sword().get_strike() == game::strike_kind::pommel);
    REQUIRE(d.blade().get_box_name() == game::pommel_box_name);

    const auto weapon = d.f.world.get<game::equipment_component>(d.f.player).get_item_entity(
        game::hand_side::right
    );
    const auto pommel = d.f.world.system<game::strike_system>().box_of(weapon);
    const auto blade  = game::dealing_box(d.f.world, weapon, game::blade_box_name);
    REQUIRE(pommel.has_value());
    REQUIRE(blade.has_value());
    REQUIRE(pommel->half.y < blade->half.y);
}

TEST_CASE("a weapon without a striking box touches nobody", "[game][strike]") {
    duel d;
    static_cast<void>(undead_ahead(d, 18.0F));
    const auto weapon = d.f.world.get<game::equipment_component>(d.f.player).get_item_entity(
        game::hand_side::right
    );
    REQUIRE(d.f.world.has<ecs::collider_component>(weapon));
    d.f.world.modify(weapon).without<ecs::collider_component>();
    d.f.run_for(0.3F);

    d.swing_once();
    REQUIRE(d.blade().get_touch_count() == 0);
    REQUIRE_FALSE(d.f.world.system<game::strike_system>().box_of(weapon).has_value());
}

TEST_CASE("the items a fighter holds carry the boxes of their prefabs", "[game][strike]") {
    duel d;
    const auto& hands = d.f.world.get<game::equipment_component>(d.f.player);
    const auto sword  = hands.get_item_entity(game::hand_side::right);
    const auto shield = hands.get_item_entity(game::hand_side::left);

    const auto& blade = d.f.world.get<ecs::collider_component>(sword);
    REQUIRE(blade.find("blade") != nullptr);
    REQUIRE(blade.find("pommel") != nullptr);
    REQUIRE(ecs::has_flag(blade.find("blade")->flags, ecs::collider_flags::deals_hits));

    std::vector<physics::oriented_box> taken;
    game::hurtbox_boxes(d.f.world, shield, taken);
    REQUIRE(taken.size() == 1);
    REQUIRE(std::min({taken[0].half.x, taken[0].half.y, taken[0].half.z}) < 1.5F);
}

TEST_CASE("the models of the body parts are trimmed to their voxels", "[game][strike]") {
    fencer f;
    f.assets.load_prefab("p_skeleton", asset::asset_ref{"prefabs/p_skeleton.vox"});
    for (const std::string_view prefab : {"p_humanoid", "p_skeleton"}) {
        for (const std::string_view part :
             {"body", "head", "hand_right", "hand_left", "foot_right", "foot_left"}) {
            const auto model = f.assets.get_model(prefab, part);
            REQUIRE(model != nullptr);
            const auto solid = asset::occupied_bounds(*model);
            INFO(prefab << " " << part);
            REQUIRE(solid.has_value());
            REQUIRE(solid->min == vec3i{0, 0, 0});
            REQUIRE(solid->size() == model->size());
        }
    }
}

TEST_CASE("the pommel reaches a fighter standing at arm's length", "[game][strike]") {
    for (const float32 ahead : {12.0F, 16.0F, 20.0F}) {
        duel d;
        static_cast<void>(undead_ahead(d, ahead));
        d.f.run_for(0.3F);

        d.f.tap(keys::E);
        d.f.ticks_until([&] { return d.f.state().sword().get_pommel_count() == 1; });
        d.f.ticks_until([&] { return !d.f.state().sword().is_swinging(); });
        INFO("ahead " << ahead);
        REQUIRE(d.blade().get_touch_count() == 1);
    }
}

TEST_CASE("the pommel stuns for five seconds, and the struck fighter stands dazed", "[game][strike]") {
    duel d;
    without_luck(d);
    const auto skeleton = undead_ahead(d, 16.0F);
    d.f.run_for(0.3F);

    d.f.tap(keys::E);
    d.f.ticks_until([&] { return game::fighter_view{d.f.world, skeleton}.status().get_staggers() == 1; });
    REQUIRE(game::fighter_view{d.f.world, skeleton}.effects().get_seconds_left(game::effect_kind::stun) > 4.8F);

    const auto body_of = [&] {
        return d.f.world.get<ecs::animation_fsm_component>(skeleton).get_machine(0).get_current_state();
    };
    d.f.run_for(0.9F);
    REQUIRE(body_of() == "stunned");
    REQUIRE(game::fighter_view{d.f.world, skeleton}.status().is_body_locked());
    d.f.run_for(3.0F);
    REQUIRE(body_of() == "stunned");
    d.f.run_for(1.5F);
    REQUIRE(body_of() == "idle");
}

namespace {

auto guarded_ahead(duel& d, float32 ahead) -> ecs::entity {
    const auto target = undead_ahead(d, ahead);
    auto& combat      = d.f.world.system<game::combat_system>();
    combat.shield(target, 8.0F, 40.0F);
    REQUIRE(combat.hold_guard(target, true));
    d.f.run_for(0.3F);
    return target;
}

auto raise_shield(duel& d) -> void {
    d.f.mapper().button(mouse::buttons::RIGHT, true);
    d.f.ticks_until([&] { return d.f.state().guard().is_raised(); });
}

}  // namespace

// см. docs/ENGINE.md#блок-и-парирование
TEST_CASE("a raised shield takes a blow from the front up to its threshold and does not see one from behind", "[game][guard]") {
    duel d;
    without_luck(d);
    const auto target = guarded_ahead(d, 60.0F);
    auto& combat      = d.f.world.system<game::combat_system>();
    const auto guard  = [&]() -> const game::guard_component& {
        return d.f.world.get<game::guard_component>(target);
    };

    const auto front = combat.land({.attacker = d.f.player, .target = target});
    REQUIRE(front.result == game::blow_result::blocked);
    REQUIRE(front.damage == 2);
    REQUIRE(guard().get_durability() == 32.0F);
    REQUIRE(game::fighter_view{d.f.world, target}.status().get_staggers() == 0);

    const auto weak = combat.land({.attacker = d.f.player, .target = target, .action_multiplier = 0.5F});
    REQUIRE(weak.result == game::blow_result::blocked);
    REQUIRE(weak.damage == 0);
    REQUIRE(guard().get_durability() == Catch::Approx(27.0F).margin(0.3F));
    REQUIRE(game::fighter_view{d.f.world, target}.vigor().get_health() == 38);

    d.f.world.system<ecs::transform_system>().modify(target).set_rotation(math::quat_look_y(d.look()));
    d.f.run_for(0.1F);
    const float32 held = guard().get_durability();
    const auto behind  = combat.land({.attacker = d.f.player, .target = target});
    REQUIRE(behind.result == game::blow_result::staggered);
    REQUIRE(behind.damage == 10);
    REQUIRE(guard().get_durability() == held);
}

TEST_CASE("the fifth plain blow of a skeleton breaks the guard, and the shield stays down until half is back", "[game][guard]") {
    duel d;
    const auto skeleton = undead_ahead(d, 60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();
    raise_shield(d);
    d.f.run_for(0.3F);

    for (int32 blow = 1; blow <= 4; ++blow) {
        const auto held = combat.land({.attacker = skeleton, .target = d.f.player});
        INFO("blow " << blow);
        REQUIRE(held.result == game::blow_result::blocked);
        REQUIRE(held.damage == 0);
    }
    REQUIRE(d.f.state().vigor().get_health() == 100);
    REQUIRE(d.f.state().guard().get_durability() > 0.0F);
    REQUIRE(d.f.state().guard().get_durability() < 26.0F);

    const auto last = combat.land({.attacker = skeleton, .target = d.f.player});
    REQUIRE(last.result == game::blow_result::guard_broken);
    REQUIRE(last.damage == 0);
    REQUIRE(d.f.state().guard().is_broken());
    REQUIRE_FALSE(d.f.state().guard().is_raised());
    REQUIRE(d.f.state().effects().get_seconds_left(game::effect_kind::guard_broken) == Catch::Approx(1.0F));

    d.f.run_for(0.5F);
    REQUIRE(d.f.state().status().is_body_locked());
    REQUIRE_FALSE(d.f.state().shield().is_guarding());
    d.f.run_for(0.7F);
    REQUIRE_FALSE(d.f.state().status().is_body_locked());
    REQUIRE(d.f.state().guard().is_broken());
    REQUIRE_FALSE(d.f.state().shield().is_guarding());
    REQUIRE_FALSE(d.f.state().locomotion().is_in_stance());

    d.f.run_for(1.2F);
    REQUIRE(d.f.state().guard().is_broken());
    d.f.run_for(2.0F);
    REQUIRE_FALSE(d.f.state().guard().is_broken());
    REQUIRE(d.f.state().shield().is_guarding());
    REQUIRE(d.f.state().locomotion().is_in_stance());
    const float32 kept = d.f.state().guard().get_durability();
    d.f.run_for(0.5F);
    REQUIRE(d.f.state().guard().get_durability() == kept);
}

TEST_CASE("a heavy blow above the threshold knocks the shield down at once; below it the shield holds at double cost", "[game][guard]") {
    duel d;
    const auto skeleton = undead_ahead(d, 60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();
    raise_shield(d);
    d.f.run_for(0.3F);

    const auto held = combat.land(
        {.attacker = skeleton, .target = d.f.player, .power = game::strike_power::heavy}
    );
    REQUIRE(held.result == game::blow_result::blocked);
    REQUIRE(held.damage == 0);
    REQUIRE(d.f.state().guard().get_durability() == Catch::Approx(68.0F).margin(3.0F));

    const auto knocked = combat.land({
        .attacker          = skeleton,
        .target            = d.f.player,
        .action_multiplier = 1.7F,
        .power             = game::strike_power::heavy,
    });
    REQUIRE(knocked.result == game::blow_result::guard_broken);
    REQUIRE(knocked.damage >= 8);
    REQUIRE(knocked.damage <= 11);
    REQUIRE(d.f.state().guard().get_durability() == 0.0F);
    REQUIRE(d.f.state().guard().is_broken());
}

TEST_CASE("a plain blow above the threshold lets the excess through and leaves the shield up", "[game][guard]") {
    duel d;
    without_luck(d);
    const auto skeleton = undead_ahead(d, 60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();
    auto stats          = d.f.world.get<game::combat_stats_component>(skeleton);
    stats.weapon_damage = 40.0F;
    d.f.world.modify(skeleton).with(game::combat_stats_component{stats});
    raise_shield(d);
    d.f.run_for(0.3F);

    const auto through = combat.land({.attacker = skeleton, .target = d.f.player});
    REQUIRE(through.result == game::blow_result::blocked);
    REQUIRE(through.damage >= 5);
    REQUIRE(through.damage <= 9);
    REQUIRE(d.f.state().guard().get_durability() == 90.0F);
    REQUIRE(d.f.state().guard().is_raised());
    REQUIRE(d.f.state().status().get_flinches() == 1);
    REQUIRE(d.f.state().status().get_staggers() == 0);
}

TEST_CASE("a shield raised just before the blow turns away whatever it could have blocked", "[game][guard]") {
    duel d;
    const auto skeleton = undead_ahead(d, 60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();
    const auto strike   = [&](game::strike_power power = game::strike_power::light, float32 multiplier = 1.0F) {
        return combat.land({
            .attacker = skeleton, .target = d.f.player, .action_multiplier = multiplier, .power = power,
        });
    };
    const auto lower_and_raise = [&](float32 rest_seconds) {
        d.f.mapper().button(mouse::buttons::RIGHT, false);
        d.f.run_for(rest_seconds);
        raise_shield(d);
    };

    raise_shield(d);
    const auto turned_away = strike();
    REQUIRE(turned_away.result == game::blow_result::parried);
    REQUIRE(turned_away.damage == 0);
    REQUIRE(turned_away.recoils);
    REQUIRE(d.f.state().vigor().get_health() == 100);
    REQUIRE(d.f.state().guard().get_durability() == 120.0F);
    REQUIRE(d.f.state().guard().get_parries() == 1);
    REQUIRE(game::fighter_view{d.f.world, skeleton}.effects().get_seconds_left(game::effect_kind::parried) == Catch::Approx(0.8F));

    REQUIRE(strike().result == game::blow_result::blocked);

    lower_and_raise(0.1F);
    REQUIRE(strike().result == game::blow_result::blocked);

    lower_and_raise(0.7F);
    d.f.run_for(0.3F);
    REQUIRE(strike().result == game::blow_result::blocked);

    lower_and_raise(4.0F);
    REQUIRE(strike(game::strike_power::heavy).result == game::blow_result::parried);
    REQUIRE(d.f.state().guard().get_parries() == 2);

    lower_and_raise(0.7F);
    REQUIRE(strike(game::strike_power::heavy, 1.7F).result == game::blow_result::guard_broken);
    REQUIRE(d.f.state().guard().get_parries() == 2);
}

TEST_CASE("a plain swing bounces off a raised shield; the whirl goes through it", "[game][guard]") {
    duel d;
    without_luck(d);
    const auto target = guarded_ahead(d, 18.0F);

    d.f.click();
    std::set<std::string> states;
    d.f.ticks_until([&] {
        states.insert(std::string{d.f.action_state()});
        return d.f.state().sword().get_recoil_count() == 1;
    });
    REQUIRE(d.f.state().sword().get_recoil_count() == 1);
    REQUIRE(d.blade().get_touch_count() == 1);
    REQUIRE_FALSE(d.f.state().sword().is_swinging());
    REQUIRE(d.f.state().sword().is_recoiling());
    REQUIRE(game::fighter_view{d.f.world, target}.vigor().get_health() == 38);

    d.f.click();
    d.f.run_for(0.1F);
    states.insert(std::string{d.f.action_state()});
    REQUIRE(d.f.state().sword().get_swing_count() == 1);
    REQUIRE(states.contains("recoil"));

    d.f.run_for(0.6F);
    REQUIRE_FALSE(d.f.state().sword().is_recoiling());

    d.f.tap(keys::Q);
    d.f.ticks_until([&] { return d.blade().get_touch_count() >= 2; });
    d.f.run_for(0.2F);
    REQUIRE(d.blade().get_touch_count() >= 2);
    REQUIRE(d.f.state().sword().get_recoil_count() == 1);
    REQUIRE(d.f.state().sword().is_swinging());
}

TEST_CASE("an arrow in a raised shield wears the guard and wounds nobody", "[game][guard]") {
    duel d;
    without_luck(d);
    const auto target = guarded_ahead(d, 60.0F);
    auto& combat      = d.f.world.system<game::combat_system>();
    const game::blow arrow{
        .attacker = d.f.player,
        .target   = target,
        .zone     = game::body_zone::shield,
        .ranged   = true,
    };

    const auto caught = combat.land(arrow);
    REQUIRE(caught.result == game::blow_result::blocked);
    REQUIRE(caught.damage == 0);
    REQUIRE(d.f.world.get<game::guard_component>(target).get_durability() == 32.0F);
    REQUIRE(game::fighter_view{d.f.world, target}.vigor().get_health() == 40);

    REQUIRE(combat.hold_guard(target, false) == false);
    REQUIRE(combat.land(arrow).result == game::blow_result::ignored);
}

TEST_CASE("the whirl cuts once every turn and all but fells a skeleton that takes every turn", "[game][strike]") {
    duel d;
    without_luck(d);
    without_stop(d);
    const auto target = undead_ahead(d, 16.0F);
    d.f.tuning().sword().whirl_push = 0.0F;
    d.f.run_for(0.3F);

    d.f.tap(keys::Q);
    d.f.ticks_until([&] { return d.f.state().sword().get_whirl_count() == 1; });
    d.f.ticks_until([&] { return !d.f.state().sword().is_swinging(); });

    REQUIRE(d.blade().get_touch_count() == 3);
    REQUIRE(game::fighter_view{d.f.world, target}.vigor().get_health() <= 3);
}

TEST_CASE("the pommel bounces off a shield", "[game][guard]") {
    duel d;
    without_luck(d);
    static_cast<void>(guarded_ahead(d, 16.0F));
    d.f.tap(keys::E);
    d.f.ticks_until([&] { return d.f.state().sword().get_recoil_count() == 1; });
    REQUIRE(d.f.state().sword().get_pommel_count() == 1);
    REQUIRE(d.f.state().sword().get_recoil_count() == 1);
}

TEST_CASE("a blow that does not stagger still makes the body flinch, and nothing is interrupted", "[game][blow]") {
    duel d;
    const auto skeleton = undead_ahead(d, 60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();
    d.f.world.system<game::impact_system>().tuning().light_stop_seconds = 0.0F;
    d.f.run_for(0.3F);

    d.f.click();
    d.f.ticks_until([&] { return d.f.state().sword().is_swinging(); });
    REQUIRE(combat.land({.attacker = skeleton, .target = d.f.player}).result == game::blow_result::hurt);
    d.f.tick();
    d.f.tick();

    REQUIRE(d.f.state().status().get_flinches() == 1);
    REQUIRE(d.f.state().status().get_staggers() == 0);
    REQUIRE_FALSE(d.f.state().status().is_struck());
    REQUIRE(d.f.state().sword().is_swinging());
    const auto& layers = d.f.world.get<ecs::animation_player_component>(d.f.player);
    REQUIRE(layers.has_layer(game::humanoid_reaction_layer));
    REQUIRE(layers.get_layer(game::humanoid_reaction_layer).is_active());
    REQUIRE(layers.get_layer(game::humanoid_reaction_layer).clip->get_track("body") != nullptr);
    REQUIRE(layers.get_layer(game::humanoid_reaction_layer).clip->get_track("hand_right") == nullptr);

    d.f.run_for(1.0F);
    REQUIRE_FALSE(layers.get_layer(game::humanoid_reaction_layer).is_active());
}

TEST_CASE("after a bounce the next strike starts the chain over and its clip plays", "[game][guard]") {
    duel d;
    without_luck(d);
    static_cast<void>(guarded_ahead(d, 18.0F));

    d.f.click();
    d.f.ticks_until([&] { return d.f.state().sword().get_recoil_count() == 1; });
    d.f.ticks_until([&] { return !d.f.state().sword().is_recoiling(); });
    REQUIRE(d.f.action_state() == "recoil");

    d.f.click();
    d.f.ticks_until([&] { return d.f.state().sword().get_swing_count() == 2; });
    d.f.run_for(0.1F);
    REQUIRE(d.f.state().sword().get_chain_step() == 1);
    REQUIRE(d.f.action_state() == "attack_1");
}

namespace {

auto fist_of(const duel& d, bool left) -> const game::strike_component& {
    const auto& body = d.f.state().rig();
    return d.f.world.get<game::strike_component>(left ? body.get_hand_left() : body.get_hand_right());
}

auto punch_once(duel& d) -> void {
    d.f.click();
    d.f.ticks_until([&] { return d.f.state().fists().is_swinging(); });
    d.f.ticks_until([&] { return !d.f.state().fists().is_swinging(); });
}

}  // namespace

// см. docs/ENGINE.md#без-оружия
TEST_CASE("empty hands strike in a chain of two, right then left, and start over", "[game][unarmed]") {
    duel d{false};
    REQUIRE_FALSE(d.f.state().hands().has_weapon());
    REQUIRE(d.f.world.has<game::unarmed_moves_component>(d.f.player));

    std::vector<std::string> states;
    for (uint32 blow = 1; blow <= 3; ++blow) {
        d.f.click();
        d.f.ticks_until([&] { return d.f.state().fists().get_swing_count() == blow; });
        d.f.run_for(0.08F);
        states.emplace_back(d.f.action_state());
        d.f.ticks_until([&] { return d.f.state().fists().can_cancel() || !d.f.state().fists().is_swinging(); });
    }
    REQUIRE(states == std::vector<std::string>{"unarmed_1", "unarmed_2", "unarmed_1"});

    d.f.run_for(1.0F);
    REQUIRE_FALSE(d.f.state().fists().is_swinging());
    REQUIRE(d.f.action_state() == "none");
    d.f.click();
    d.f.ticks_until([&] { return d.f.state().fists().is_swinging(); });
    REQUIRE(d.f.state().fists().get_chain_step() == 1);
}

TEST_CASE("a fist wounds for five whatever weapon the stats name, and each hand strikes in its turn", "[game][unarmed]") {
    duel d{false};
    without_luck(d);
    const auto target = undead_ahead(d, 15.0F);
    d.f.run_for(0.3F);

    punch_once(d);
    REQUIRE(fist_of(d, false).get_touch_count() == 1);
    REQUIRE(fist_of(d, true).get_touch_count() == 0);
    REQUIRE(game::fighter_view{d.f.world, target}.vigor().get_health() == 35);
    REQUIRE(game::fighter_view{d.f.world, target}.status().get_staggers() == 1);

    d.f.click();
    d.f.ticks_until([&] { return d.f.state().fists().get_chain_step() == 2; });
    d.f.ticks_until([&] { return !d.f.state().fists().is_swinging(); });
    REQUIRE(fist_of(d, true).get_touch_count() == 1);
    REQUIRE(game::fighter_view{d.f.world, target}.vigor().get_health() == 30);
}

TEST_CASE("eight fists fell a skeleton, and a bare fighter stands two of its blows", "[game][unarmed]") {
    duel d{false};
    without_luck(d);
    const auto skeleton = undead_ahead(d, 60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();

    for (int32 blow = 1; blow <= 7; ++blow) {
        REQUIRE(combat.land({.attacker = d.f.player, .target = skeleton, .unarmed = true}).damage == 5);
    }
    REQUIRE(game::fighter_view{d.f.world, skeleton}.vigor().get_health() == 5);
    REQUIRE(combat.land({.attacker = d.f.player, .target = skeleton, .unarmed = true}).result ==
            game::blow_result::killed);

    auto recipe   = game::fighter_recipe{};
    recipe.health = 60;
    recipe.stats.armor = 0.0F;
    const auto bare  = d.f.world.system<game::fighter_system>().spawn(recipe);
    const auto other = undead_ahead(d, 90.0F);
    REQUIRE(combat.land({.attacker = other, .target = bare}).result != game::blow_result::killed);
    REQUIRE(combat.land({.attacker = other, .target = bare}).result != game::blow_result::killed);
    REQUIRE(combat.land({.attacker = other, .target = bare}).result == game::blow_result::killed);
}

TEST_CASE("a fist bounces off a raised shield", "[game][unarmed]") {
    duel d{false};
    without_luck(d);
    static_cast<void>(guarded_ahead(d, 15.0F));

    d.f.click();
    d.f.ticks_until([&] { return d.f.state().fists().get_recoil_count() == 1; });
    REQUIRE(d.f.state().fists().get_recoil_count() == 1);
    REQUIRE_FALSE(d.f.state().fists().is_swinging());
    REQUIRE(d.f.state().fists().is_recoiling());

    d.f.run_for(0.5F);
    d.f.click();
    d.f.ticks_until([&] { return d.f.state().fists().get_swing_count() == 2; });
    d.f.run_for(0.08F);
    REQUIRE(d.f.action_state() == "unarmed_1");
}

TEST_CASE("taking a weapon takes the fists away, and putting it down brings them back", "[game][unarmed]") {
    duel d{false};
    const auto hand = d.f.state().rig().get_hand_right();
    REQUIRE(d.f.world.has<game::strike_component>(hand));

    d.f.world.system<game::fighter_system>().arm(d.f.player, game::loadout::melee);
    d.f.run_for(0.2F);
    REQUIRE(d.f.state().hands().has_weapon());
    REQUIRE_FALSE(d.f.world.has<game::unarmed_moves_component>(d.f.player));
    REQUIRE_FALSE(d.f.world.has<game::strike_component>(hand));
    d.f.click();
    d.f.run_for(0.05F);
    REQUIRE(d.f.state().sword().get_swing_count() == 1);
    d.f.run_for(1.0F);

    d.f.world.system<game::fighter_system>().arm(d.f.player, game::loadout::unarmed);
    d.f.run_for(0.2F);
    REQUIRE_FALSE(d.f.state().hands().has_weapon());
    REQUIRE(d.f.world.has<game::unarmed_moves_component>(d.f.player));
    REQUIRE(d.f.world.has<game::strike_component>(hand));
}

namespace {

struct state_clip final {
    std::string path;
    bool rated = false;
};

auto clips_of(std::string_view machine) -> std::map<std::string, state_clip> {
    std::ifstream file{std::filesystem::path{VW_ASSET_DIR} / "fsm" / machine};
    std::map<std::string, state_clip> clips;
    std::string line;
    std::string state;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '') {
            line.pop_back();
        }
        if (line.starts_with("state ")) {
            state = line.substr(6);
        } else if (line.starts_with("	clip ") && !state.empty()) {
            clips[state].path = line.substr(6);
        } else if (line.starts_with("\trate ") && !state.empty()) {
            clips[state].rated = true;
        }
    }
    return clips;
}

}  // namespace

// см. docs/ENGINE.md#свой-клип-у-каждого-состояния
TEST_CASE("every state of the fighter's machines plays a clip of its own", "[game][assets]") {
    for (const std::string_view machine : {"humanoid_action.voxf", "humanoid_locomotion.voxf"}) {
        const auto clips = clips_of(machine);
        REQUIRE(clips.size() > 10);

        std::map<std::string, std::string> owner;
        for (const auto& [state, clip] : clips) {
            const auto taken = owner.find(clip.path);
            INFO(machine << ": " << state << " shares " << clip.path << " with "
                         << (taken != owner.end() ? taken->second : std::string{}));
            if (taken != owner.end()) {
                REQUIRE(state.starts_with(taken->second + "_"));
                REQUIRE(clip.rated);
                continue;
            }
            owner[clip.path] = state;
            REQUIRE(std::filesystem::exists(std::filesystem::path{VW_ASSET_DIR} / clip.path));
        }
    }
}

TEST_CASE("a broken guard, a parried blow and a parry each play their own clip and then the daze", "[game][guard]") {
    duel d;
    const auto skeleton = undead_ahead(d, 60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();
    const auto body_of  = [&](ecs::entity fighter) -> const std::string& {
        return d.f.world.get<ecs::animation_fsm_component>(fighter).get_machine(0).get_current_state();
    };

    raise_shield(d);
    REQUIRE(combat.land({.attacker = skeleton, .target = d.f.player}).result == game::blow_result::parried);
    d.f.run_for(0.1F);
    REQUIRE(d.f.action_state() == "parry");
    REQUIRE(body_of(skeleton) == "parried");
    d.f.run_for(0.55F);
    REQUIRE(body_of(skeleton) == "stunned");
    d.f.run_for(0.6F);
    REQUIRE(body_of(skeleton) == "idle");

    d.f.run_for(0.3F);
    REQUIRE(combat.land({
        .attacker = skeleton, .target = d.f.player, .action_multiplier = 1.7F,
        .power = game::strike_power::heavy,
    }).result == game::blow_result::guard_broken);
    d.f.run_for(0.1F);
    REQUIRE(d.f.body_state() == "guard_break");
    d.f.run_for(0.6F);
    REQUIRE(d.f.body_state() == "stunned");
    d.f.run_for(0.7F);
    REQUIRE(d.f.body_state() != "stunned");
    REQUIRE(d.f.body_state() != "guard_break");
}

TEST_CASE("a plain stagger plays the hit reaction and never the daze", "[game][blow]") {
    duel d;
    const auto target = undead_ahead(d, 60.0F);
    auto& combat      = d.f.world.system<game::combat_system>();
    d.f.run_for(0.3F);
    REQUIRE(combat.land({.attacker = d.f.player, .target = target}).result == game::blow_result::staggered);

    std::set<std::string> states;
    for (int32 tick = 0; tick < 60; ++tick) {
        d.f.tick();
        states.insert(d.f.world.get<ecs::animation_fsm_component>(target).get_machine(0).get_current_state());
    }
    std::string seen;
    for (const auto& state : states) {
        seen += state + " ";
    }
    INFO("states: " << seen);
    REQUIRE(states.contains("hit_react"));
    REQUIRE_FALSE(states.contains("stunned"));
}

TEST_CASE("each strike that bounces off a shield recoils with its own clip", "[game][guard]") {
    {
        duel d;
        without_luck(d);
        static_cast<void>(guarded_ahead(d, 16.0F));
        d.f.tap(keys::E);
        d.f.ticks_until([&] { return d.f.state().sword().get_recoil_count() == 1; });
        d.f.run_for(0.08F);
        REQUIRE(d.f.action_state() == "pommel_recoil");
    }
    for (const uint32 blow : {1U, 2U}) {
        duel d{false};
        without_luck(d);
        const auto target = undead_ahead(d, 15.0F);
        auto& combat      = d.f.world.system<game::combat_system>();
        d.f.run_for(0.3F);
        if (blow == 2) {
            punch_once(d);
        }
        combat.shield(target, 8.0F, 400.0F);
        REQUIRE(combat.hold_guard(target, true));
        d.f.run_for(0.25F);

        const uint32 before = d.f.state().fists().get_swing_count();
        d.f.click();
        d.f.ticks_until([&] { return d.f.state().fists().get_swing_count() == before + 1; });
        REQUIRE(d.f.state().fists().get_chain_step() == blow);
        d.f.ticks_until([&] { return d.f.state().fists().get_recoil_count() == 1; });
        d.f.run_for(0.08F);
        INFO("blow " << blow);
        REQUIRE(d.f.action_state() == (blow == 1 ? "unarmed_recoil_1" : "unarmed_recoil_2"));
    }
}

// см. docs/ENGINE.md#класс
TEST_CASE("a class sets arms, armour, poise, dodge and resource at once", "[game][class]") {
    fencer f{false};
    auto& fighters = f.world.system<game::fighter_system>();
    REQUIRE(f.state().cls() == game::class_kind::none);
    REQUIRE_FALSE(f.world.has<game::resource_component>(f.player));

    fighters.become(f.player, class_named("warrior"));
    f.run_for(0.2F);
    REQUIRE(f.state().cls() == class_named("warrior"));
    REQUIRE(f.state().hands().has_weapon());
    REQUIRE(f.state().hands().has_shield());
    REQUIRE(f.world.get<game::combat_stats_component>(f.player).armor == 28.0F);
    REQUIRE(f.world.get<game::combat_stats_component>(f.player).steadiness == game::poise::steady);
    REQUIRE(f.state().resource().get_kind() == game::resource_kind::rage);
    REQUIRE(f.state().resource().get_value() == 0.0F);
    f.tap(keys::LEFT_CONTROL);
    f.ticks_until([&] { return f.state().dodge().is_dodging(); });
    REQUIRE(f.state().dodge().is_dashing());
    f.run_for(1.0F);

    fighters.become(f.player, class_named("archer"));
    f.run_for(0.2F);
    REQUIRE(f.state().hands().has_bow());
    REQUIRE_FALSE(f.state().hands().has_shield());
    REQUIRE(f.world.get<game::combat_stats_component>(f.player).armor == 17.0F);
    REQUIRE(f.world.get<game::combat_stats_component>(f.player).steadiness == game::poise::none);
    REQUIRE(f.state().resource().get_kind() == game::resource_kind::energy);
    REQUIRE(f.state().resource().get_value() == 100.0F);
    f.tap(keys::LEFT_CONTROL);
    f.ticks_until([&] { return f.state().dodge().is_dodging(); });
    REQUIRE(f.state().dodge().is_rolling());
}

TEST_CASE("rage comes from blows landed, blocked and taken, and leaks away out of a fight", "[game][resource]") {
    duel d{false};
    without_luck(d);
    d.f.world.system<game::fighter_system>().become(d.f.player, class_named("warrior"));
    const auto skeleton = undead_ahead(d, 60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();
    const auto rage     = [&] { return d.f.state().resource().get_value(); };
    d.f.run_for(0.3F);

    static_cast<void>(combat.land({.attacker = d.f.player, .target = skeleton}));
    d.f.tick();
    REQUIRE(rage() == 10.0F);

    static_cast<void>(combat.land({.attacker = skeleton, .target = d.f.player}));
    d.f.tick();
    REQUIRE(rage() == 20.0F);

    raise_shield(d);
    d.f.run_for(0.3F);
    static_cast<void>(combat.land({.attacker = skeleton, .target = d.f.player}));
    d.f.tick();
    REQUIRE(rage() == 30.0F);
    d.f.mapper().button(mouse::buttons::RIGHT, false);

    d.f.run_for(7.0F);
    REQUIRE(rage() == 30.0F);
    d.f.run_for(3.0F);
    REQUIRE(rage() < 30.0F);
    REQUIRE(rage() > 20.0F);
    d.f.run_for(12.0F);
    REQUIRE(rage() == 0.0F);
}

TEST_CASE("an ability costs its resource, starts its cooldown and is refused without either", "[game][resource]") {
    duel d{false};
    d.f.world.system<game::fighter_system>().become(d.f.player, class_named("warrior"));
    auto& resources = d.f.world.system<game::resource_system>();
    d.f.run_for(0.3F);

    d.f.tap(keys::Q);
    d.f.run_for(0.2F);
    REQUIRE(d.f.state().sword().get_whirl_count() == 0);
    REQUIRE(d.f.state().sword().get_refused_count() == 1);

    resources.give(d.f.player, 60.0F);
    d.f.tap(keys::Q);
    d.f.ticks_until([&] { return d.f.state().sword().get_whirl_count() == 1; });
    REQUIRE(d.f.state().sword().get_whirl_count() == 1);
    REQUIRE(d.f.state().resource().get_value() == 30.0F);
    REQUIRE(d.f.state().cooldowns().get_seconds_left(game::ability_slot::first) > 3.0F);
    d.f.ticks_until([&] { return !d.f.state().sword().is_swinging(); });

    d.f.tap(keys::Q);
    d.f.run_for(0.2F);
    REQUIRE(d.f.state().sword().get_whirl_count() == 1);
    REQUIRE(d.f.state().resource().get_value() == 30.0F);

    d.f.tap(keys::E);
    d.f.ticks_until([&] { return d.f.state().sword().get_pommel_count() == 1; });
    REQUIRE(d.f.state().sword().get_pommel_count() == 1);
    REQUIRE(d.f.state().resource().get_value() == 10.0F);

    d.f.run_for(4.0F);
    REQUIRE(d.f.state().cooldowns().is_ready(game::ability_slot::first));
    d.f.tap(keys::Q);
    d.f.run_for(0.2F);
    REQUIRE(d.f.state().sword().get_whirl_count() == 1);
}

TEST_CASE("energy starts full, comes back by itself and stalls when the archer is wounded", "[game][resource]") {
    duel d{false};
    without_luck(d);
    d.f.world.system<game::fighter_system>().become(d.f.player, class_named("archer"));
    auto& resources     = d.f.world.system<game::resource_system>();
    auto& combat        = d.f.world.system<game::combat_system>();
    const auto skeleton = undead_ahead(d, 60.0F);
    const auto energy   = [&] { return d.f.state().resource().get_value(); };
    d.f.run_for(0.3F);
    REQUIRE(energy() == 100.0F);

    resources.give(d.f.player, -60.0F);
    d.f.run_for(1.0F);
    REQUIRE(energy() == Catch::Approx(44.0F).margin(0.5F));

    static_cast<void>(combat.land({.attacker = skeleton, .target = d.f.player}));
    d.f.tick();
    const float32 stalled_at = energy();
    REQUIRE(d.f.state().resource().is_stalled());
    d.f.run_for(1.5F);
    REQUIRE(energy() == stalled_at);
    d.f.run_for(1.5F);
    REQUIRE(energy() > stalled_at + 2.0F);

    const float32 before = energy();
    static_cast<void>(combat.land({.attacker = d.f.player, .target = skeleton, .ranged = true}));
    d.f.tick();
    REQUIRE(energy() == Catch::Approx(before + 8.0F).margin(0.4F));

    const float32 again = energy();
    static_cast<void>(combat.land({
        .attacker = d.f.player, .target = skeleton, .power = game::strike_power::heavy, .ranged = true,
    }));
    d.f.tick();
    REQUIRE(energy() == Catch::Approx(again + 15.0F).margin(0.4F));
}

// см. docs/ENGINE.md#камера-от-третьего-лица
TEST_CASE("the parts of a body sit in the character layer, out of the camera's way", "[game][body]") {
    fencer f;
    const auto& body = f.state().rig();
    for (const ecs::entity part : body.get_parts()) {
        REQUIRE(f.world.get<ecs::spatial_component>(part).get_layer() == ecs::spatial_layer::character);
    }
    REQUIRE(f.world.get<ecs::spatial_component>(body.get_pose()).get_layer() == ecs::spatial_layer::character);
}

namespace {

auto along_look(const duel& d, ecs::entity fighter) -> float32 {
    return math::dot(d.f.world.get<ecs::transform_component>(fighter).get_position(), d.look());
}

auto archer(duel& d) -> void {
    d.f.world.system<game::fighter_system>().arm(d.f.player, game::loadout::bow);
    d.f.run_for(0.2F);
    REQUIRE(d.f.state().hands().has_bow());
}

}  // namespace

// см. docs/ENGINE.md#новые-способности
TEST_CASE("the shield charge carries the fighter six heights ahead and gives rage", "[game][ability]") {
    duel d{false};
    d.f.world.system<game::fighter_system>().become(d.f.player, class_named("warrior"));
    d.f.run_for(0.3F);
    const float32 stood_at = along_look(d, d.f.player);

    d.f.tap(keys::R);
    d.f.ticks_until([&] { return d.f.state().shield().get_charge_count() == 1; });
    REQUIRE(d.f.state().shield().is_charging());
    REQUIRE(d.f.state().resource().get_value() == 30.0F);
    d.f.run_for(0.08F);
    REQUIRE(d.f.action_state() == "shield_charge");
    REQUIRE(d.f.body_state() == "charge");
    REQUIRE_FALSE(d.f.state().shield().is_guarding());

    d.f.run_for(0.8F);
    REQUIRE_FALSE(d.f.state().shield().is_charging());
    REQUIRE(along_look(d, d.f.player) - stood_at == Catch::Approx(180.0F).margin(25.0F));

    d.f.tap(keys::R);
    d.f.run_for(0.3F);
    REQUIRE(d.f.state().shield().get_charge_count() == 1);
    REQUIRE(d.f.state().cooldowns().get_seconds_left(game::ability_slot::third) > 8.0F);
}

TEST_CASE("the shield charge stops at the first fighter it meets and breaks its stride", "[game][ability]") {
    duel d;
    without_luck(d);
    const auto target = undead_ahead(d, 45.0F);
    d.f.run_for(0.3F);
    const float32 stood_at = along_look(d, d.f.player);

    d.f.tap(keys::R);
    d.f.ticks_until([&] { return d.f.state().shield().get_charge_count() == 1; });
    d.f.ticks_until([&] { return !d.f.state().shield().is_charging(); });

    REQUIRE(game::fighter_view{d.f.world, target}.vigor().get_health() == 32);
    REQUIRE(game::fighter_view{d.f.world, target}.status().get_staggers() == 1);
    REQUIRE(along_look(d, d.f.player) - stood_at < 60.0F);
    d.f.run_for(0.5F);
    REQUIRE(game::fighter_view{d.f.world, target}.vigor().get_health() == 32);
}

TEST_CASE("the volley looses five arrows at once and costs energy", "[game][ability]") {
    duel d{false};
    d.f.world.system<game::fighter_system>().become(d.f.player, class_named("archer"));
    d.f.run_for(0.3F);
    auto& shots         = d.f.world.system<game::projectile_system>();
    const uint32 before = shots.get_launched_count();

    d.f.tap(keys::Q);
    d.f.ticks_until([&] { return d.f.state().bow().get_volley_count() == 1; });
    d.f.tick();
    REQUIRE(shots.get_launched_count() == before + 5);
    REQUIRE(d.f.state().resource().get_value() < 58.0F);
    REQUIRE(d.f.state().resource().get_value() > 54.0F);
    REQUIRE(d.f.action_state() == "bow_volley");

    d.f.run_for(0.6F);
    d.f.tap(keys::Q);
    d.f.run_for(0.3F);
    REQUIRE(d.f.state().bow().get_volley_count() == 1);
    REQUIRE(d.f.state().bow().get_refused_count() == 1);
}

TEST_CASE("the stunning shot leaves what it wounds dazed for five seconds", "[game][ability]") {
    duel d{false};
    archer(d);
    without_luck(d);
    const auto skeleton = undead_ahead(d, 60.0F);
    d.f.run_for(0.3F);

    d.f.tap(keys::E);
    d.f.ticks_until([&] { return game::fighter_view{d.f.world, skeleton}.status().get_staggers() == 1; });
    REQUIRE(game::fighter_view{d.f.world, skeleton}.effects().get_seconds_left(game::effect_kind::stun) > 4.8F);
    REQUIRE_FALSE(game::fighter_view{d.f.world, skeleton}.effects().is_active(game::effect_kind::rooted));
    d.f.run_for(0.9F);
    REQUIRE(
        d.f.world.get<ecs::animation_fsm_component>(skeleton).get_machine(0).get_current_state() == "stunned"
    );
}

TEST_CASE("the stunning shot looses one heavy arrow, and a rooting blow forbids walking for its time", "[game][ability]") {
    duel d{false};
    archer(d);
    auto& shots         = d.f.world.system<game::projectile_system>();
    const uint32 before = shots.get_launched_count();

    d.f.tap(keys::E);
    d.f.ticks_until([&] { return d.f.state().bow().get_pin_count() == 1; });
    d.f.tick();
    REQUIRE(shots.get_launched_count() == before + 1);
    REQUIRE(d.f.action_state() == "bow_pin");
    d.f.run_for(1.0F);

    without_luck(d);
    const auto skeleton = undead_ahead(d, 60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();
    d.f.run_for(0.3F);
    const auto pinned = combat.land({
        .attacker          = skeleton,
        .target            = d.f.player,
        .action_multiplier = 1.5F,
        .ranged            = true,
        .root_seconds      = 2.0F,
    });
    REQUIRE(pinned.damage > 0);
    REQUIRE(d.f.state().effects().is_active(game::effect_kind::rooted));

    d.f.mapper().key(keys::W, true);
    d.f.run_for(1.0F);
    const auto wish = d.f.world.get<ecs::movement_intent_component>(d.f.player).get_wish_velocity();
    REQUIRE(std::abs(wish.x) + std::abs(wish.z) < 1.0e-3F);
    REQUIRE(d.f.state().effects().is_active(game::effect_kind::rooted));

    d.f.run_for(1.3F);
    REQUIRE_FALSE(d.f.state().effects().is_active(game::effect_kind::rooted));
    const auto freed = d.f.world.get<ecs::movement_intent_component>(d.f.player).get_wish_velocity();
    REQUIRE(std::abs(freed.x) + std::abs(freed.z) > 1.0F);
}

TEST_CASE("the backstep shoots, then rolls five heights back, and no blow lands on the way", "[game][ability]") {
    duel d{false};
    d.f.world.system<game::fighter_system>().become(d.f.player, class_named("archer"));
    d.f.run_for(0.3F);
    const auto skeleton = undead_ahead(d, 30.0F);
    auto& combat        = d.f.world.system<game::combat_system>();
    auto& shots         = d.f.world.system<game::projectile_system>();
    d.f.run_for(0.3F);
    const float32 stood_at = along_look(d, d.f.player);
    const uint32 before    = shots.get_launched_count();

    d.f.tap(keys::R);
    d.f.ticks_until([&] { return d.f.state().bow().get_ability() == game::bow_ability::backstep; });
    REQUIRE(d.f.state().effects().is_active(game::effect_kind::untouchable));
    REQUIRE(combat.land({.attacker = skeleton, .target = d.f.player}).result == game::blow_result::ignored);
    REQUIRE(d.f.state().vigor().get_health() == 100);
    d.f.run_for(0.08F);
    REQUIRE(d.f.action_state() == "bow_backstep");
    REQUIRE(shots.get_launched_count() == before);
    REQUIRE(stood_at - along_look(d, d.f.player) < 1.0F);
    d.f.run_for(0.25F);
    REQUIRE(d.f.body_state() == "backstep");
    REQUIRE(d.f.state().effects().is_active(game::effect_kind::untouchable));
    REQUIRE(shots.get_launched_count() == before + 1);
    const auto pose = d.f.world.get<ecs::transform_component>(d.f.state().rig().get_pose()).get_rotation();
    REQUIRE(std::abs(pose.x) > 0.3F);

    d.f.run_for(0.8F);
    REQUIRE(d.f.state().bow().get_backstep_count() == 1);
    REQUIRE(shots.get_launched_count() == before + 1);
    REQUIRE(stood_at - along_look(d, d.f.player) == Catch::Approx(150.0F).margin(20.0F));
    REQUIRE_FALSE(d.f.state().effects().is_active(game::effect_kind::untouchable));
    REQUIRE(combat.land({.attacker = skeleton, .target = d.f.player}).result != game::blow_result::ignored);
    REQUIRE(d.f.state().cooldowns().get_seconds_left(game::ability_slot::third) > 6.0F);
}

namespace {

auto armed_undead_ahead(duel& d, float32 ahead) -> ecs::entity {
    auto recipe = game::skeleton_recipe;
    recipe.body = "p_humanoid";
    const auto target = d.f.world.system<game::fighter_system>().spawn(recipe);
    d.f.world.system<ecs::transform_system>().modify(target).set_position(d.spot_ahead(ahead));
    d.f.world.system<ecs::transform_system>().modify(target).set_rotation(math::quat_look_y(d.look() * -1.0F));
    d.f.world.system<game::body_drive_system>().face(target, d.look() * -1.0F);
    d.f.run_for(0.4F);
    return target;
}

auto order(duel& d, ecs::entity fighter, game::input_action action) -> void {
    const vec3f back = d.look() * -1.0F;
    game::input_frame frame;
    frame.look_yaw_degrees = math::degrees(std::atan2(back.x, back.z));
    frame.held             = game::action_bit(action);
    frame.pressed          = frame.held;
    d.f.world.system<game::control_system>().submit(fighter, frame);
    d.f.tick();
    frame.released = frame.held;
    frame.held     = 0;
    frame.pressed  = 0;
    d.f.world.system<game::control_system>().submit(fighter, frame);
}

auto hands_state(const duel& d, ecs::entity fighter) -> const std::string& {
    return d.f.world.get<ecs::animation_fsm_component>(fighter).get_machine(1).get_current_state();
}

}  // namespace

// см. docs/ENGINE.md#таблица-приёмов
TEST_CASE("a skeleton winds its strike up for no less than four tenths of a second", "[game][moves]") {
    duel d;
    without_luck(d);
    without_stop(d);
    const auto skeleton = armed_undead_ahead(d, 30.0F);
    const auto its      = [&] { return game::fighter_view{d.f.world, skeleton}; };

    order(d, skeleton, game::input_action::attack);
    d.f.ticks_until([&] { return its().sword().is_swinging(); });
    REQUIRE(its().sword().get_strike() == game::strike_kind::telegraphed);
    const int32 ticks = d.f.ticks_until([&] { return its().sword().is_hitting(); });
    REQUIRE(hands_state(d, skeleton) == "enemy_attack_1");
    REQUIRE(static_cast<float32>(ticks) * tick_seconds >= 0.4F);
    REQUIRE(static_cast<float32>(ticks) * tick_seconds <= 0.55F);
    REQUIRE_FALSE(its().sword().is_warning());

    d.f.ticks_until([&] { return !its().sword().is_swinging(); });
    REQUIRE(d.f.state().vigor().get_health() < 100);
}

TEST_CASE("a skeleton's heavy strike takes longer, warns on the blade and hits harder", "[game][moves]") {
    duel d;
    without_luck(d);
    without_stop(d);
    const auto skeleton = armed_undead_ahead(d, 30.0F);
    const auto its      = [&] { return game::fighter_view{d.f.world, skeleton}; };

    order(d, skeleton, game::input_action::attack);
    d.f.ticks_until([&] { return its().sword().is_swinging(); });
    d.f.ticks_until([&] { return !its().sword().is_swinging(); });
    const int32 after_light = d.f.state().vigor().get_health();
    REQUIRE(after_light < 100);
    d.f.run_for(0.5F);

    order(d, skeleton, game::input_action::ability_1);
    d.f.ticks_until([&] { return its().sword().is_swinging(); });
    REQUIRE(its().sword().get_strike() == game::strike_kind::telegraphed_heavy);
    d.f.tick();
    REQUIRE(its().sword().is_warning());
    const int32 ticks = d.f.ticks_until([&] { return its().sword().is_hitting(); });
    REQUIRE(hands_state(d, skeleton) == "enemy_heavy");
    REQUIRE(static_cast<float32>(ticks) * tick_seconds >= 0.6F);
    d.f.tick();
    REQUIRE_FALSE(its().sword().is_warning());

    d.f.ticks_until([&] { return !its().sword().is_swinging(); });
    REQUIRE(after_light - d.f.state().vigor().get_health() > 100 - after_light);
    REQUIRE(its().sword().get_whirl_count() == 0);
}

TEST_CASE("a skeleton chains two strikes and no more, and cannot charge, whirl, thrust the pommel or charge with the shield", "[game][moves]") {
    duel d;
    const auto skeleton = armed_undead_ahead(d, 200.0F);
    const auto its      = [&] { return game::fighter_view{d.f.world, skeleton}; };

    order(d, skeleton, game::input_action::ability_2);
    order(d, skeleton, game::input_action::ability_3);
    d.f.run_for(0.4F);
    REQUIRE(its().sword().get_pommel_count() == 0);
    REQUIRE(its().shield().get_charge_count() == 0);
    REQUIRE_FALSE(its().sword().is_swinging());

    game::input_frame held;
    held.held    = game::action_bit(game::input_action::attack);
    held.pressed = held.held;
    auto& control = d.f.world.system<game::control_system>();
    control.submit(skeleton, held);
    d.f.tick();
    held.pressed = 0;
    for (int32 tick = 0; tick < 40; ++tick) {
        control.submit(skeleton, held);
        d.f.tick();
        REQUIRE_FALSE(its().sword().is_charging());
    }
    REQUIRE(its().sword().get_strike() == game::strike_kind::telegraphed);
    control.submit(skeleton, game::input_frame{});

    d.f.ticks_until([&] { return its().sword().can_cancel(); });
    order(d, skeleton, game::input_action::attack);
    d.f.ticks_until([&] { return its().sword().get_swing_count() == 2; });
    REQUIRE(its().sword().get_chain_step() == 2);
    REQUIRE(its().sword().get_strike() == game::strike_kind::telegraphed);
    const int32 ticks = d.f.ticks_until([&] { return its().sword().is_hitting(); });
    REQUIRE(hands_state(d, skeleton) == "enemy_attack_2");
    REQUIRE(static_cast<float32>(ticks) * tick_seconds >= 0.38F);
    REQUIRE(static_cast<float32>(ticks) * tick_seconds <= 0.5F);

    d.f.ticks_until([&] { return its().sword().can_cancel(); });
    order(d, skeleton, game::input_action::attack);
    d.f.ticks_until([&] { return its().sword().get_swing_count() == 3; });
    REQUIRE(its().sword().get_chain_step() == 1);
    d.f.run_for(0.1F);
    REQUIRE(hands_state(d, skeleton) == "enemy_attack_1");
}

TEST_CASE("the pommel breaks a skeleton's windup before the blow lands", "[game][moves]") {
    duel d;
    without_luck(d);
    const auto skeleton = armed_undead_ahead(d, 18.0F);
    const auto its      = [&] { return game::fighter_view{d.f.world, skeleton}; };

    order(d, skeleton, game::input_action::ability_1);
    d.f.tap(keys::E);
    d.f.ticks_until([&] { return its().status().get_staggers() == 1; });
    d.f.run_for(0.1F);
    REQUIRE_FALSE(its().sword().is_swinging());
    d.f.run_for(1.5F);
    REQUIRE(d.f.state().vigor().get_health() == 100);
    REQUIRE_FALSE(its().sword().is_warning());
}

// см. docs/ENGINE.md#мозг
TEST_CASE("a brain walks its fighter to the enemy and strikes it", "[game][brain]") {
    duel d;
    const auto skeleton = armed_undead_ahead(d, 160.0F);
    auto& brains        = d.f.world.system<game::brain_system>();
    brains.grant(skeleton);
    const auto mind = [&]() -> const game::brain_component& {
        return d.f.world.get<game::brain_component>(skeleton);
    };

    d.f.run_for(0.3F);
    REQUIRE(mind().get_target() == d.f.player);
    REQUIRE(mind().get_state() == game::brain_state::chasing);

    d.f.ticks_until([&] { return d.f.state().vigor().get_health() < 100; }, 600);
    REQUIRE(d.f.state().vigor().get_health() < 100);
    REQUIRE(mind().get_strike_count() >= 1);
    REQUIRE(along_look(d, skeleton) - along_look(d, d.f.player) < 45.0F);
}

TEST_CASE("a brain makes every third strike heavy", "[game][brain]") {
    duel d;
    d.f.world.system<game::combat_system>().resize(d.f.player, 10000);
    const auto skeleton = armed_undead_ahead(d, 30.0F);
    d.f.world.system<game::brain_system>().grant(skeleton);
    const auto its = [&] { return game::fighter_view{d.f.world, skeleton}; };

    for (int32 tick = 0; tick < 1500 && d.f.world.get<game::brain_component>(skeleton).get_strike_count() < 4; ++tick) {
        d.f.tick();
        REQUIRE_FALSE((its().guard().is_raised() && its().sword().is_swinging()));
    }
    REQUIRE(d.f.world.get<game::brain_component>(skeleton).get_strike_count() == 4);
    REQUIRE(its().sword().get_heavy_strike_count() == 1);
}

TEST_CASE("a brain with nobody in sight stands idle, and a taken brain lets go of the keys", "[game][brain]") {
    duel d;
    const auto skeleton = armed_undead_ahead(d, 160.0F);
    auto& brains        = d.f.world.system<game::brain_system>();
    brains.grant(skeleton, {.senses = {.sight_range = 60.0F}});
    const float32 stood_at = along_look(d, skeleton);

    d.f.run_for(1.0F);
    REQUIRE(d.f.world.get<game::brain_component>(skeleton).get_state() == game::brain_state::idle);
    REQUIRE(along_look(d, skeleton) == Catch::Approx(stood_at).margin(1.0F));

    brains.grant(skeleton);
    d.f.run_for(0.3F);
    REQUIRE(along_look(d, skeleton) < stood_at - 5.0F);
    brains.revoke(skeleton);
    d.f.run_for(0.5F);
    const float32 left_at = along_look(d, skeleton);
    d.f.run_for(0.5F);
    REQUIRE(along_look(d, skeleton) == Catch::Approx(left_at).margin(1.0F));
    REQUIRE_FALSE(d.f.world.has<game::brain_component>(skeleton));
}

// см. docs/ENGINE.md#сон-мозга
TEST_CASE("an asleep brain stands still with its profile and leader, and wakes to fight again", "[game][brain]") {
    duel d;
    const auto skeleton = armed_undead_ahead(d, 160.0F);
    auto& brains        = d.f.world.system<game::brain_system>();
    brains.grant(skeleton, {.melee = {.heavy_every = 5}});
    brains.follow(skeleton, d.f.player);
    d.f.run_for(0.3F);
    const float32 woke_at = along_look(d, skeleton);
    REQUIRE(woke_at < 160.0F - 5.0F);

    brains.set_asleep(skeleton, true);
    d.f.run_for(0.5F);
    const float32 slept_at = along_look(d, skeleton);
    d.f.run_for(0.5F);
    const auto& mind = d.f.world.get<game::brain_component>(skeleton);
    REQUIRE(mind.is_asleep());
    REQUIRE(mind.get_state() == game::brain_state::idle);
    REQUIRE(mind.get_profile().melee.heavy_every == 5);
    REQUIRE(mind.get_leader() == d.f.player);
    REQUIRE(along_look(d, skeleton) == Catch::Approx(slept_at).margin(1.0F));

    brains.set_asleep(skeleton, false);
    d.f.run_for(0.3F);
    REQUIRE_FALSE(d.f.world.get<game::brain_component>(skeleton).is_asleep());
    REQUIRE(along_look(d, skeleton) < slept_at - 5.0F);
}

// см. docs/ENGINE.md#появление-и-оживление
TEST_CASE("revive raises a slain fighter whole and still", "[game][combat]") {
    duel d;
    const auto skeleton = armed_undead_ahead(d, 60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();
    for (int32 blow = 0; blow < 20 && !d.f.world.get<game::body_status_component>(skeleton).is_dead(); ++blow) {
        static_cast<void>(combat.land({.attacker = d.f.player, .target = skeleton}));
        d.f.tick();
    }
    REQUIRE(d.f.world.get<game::body_status_component>(skeleton).is_dead());

    d.f.world.system<game::fighter_system>().revive(skeleton);
    d.f.tick();
    const auto& health = d.f.world.get<game::health_component>(skeleton);
    REQUIRE_FALSE(d.f.world.get<game::body_status_component>(skeleton).is_dead());
    REQUIRE(health.get_health() == health.get_max_health());
}

// см. docs/ENGINE.md#блок-и-парирование
TEST_CASE("a worn shield mends only while it is lowered", "[game][guard]") {
    duel d;
    const auto skeleton = undead_ahead(d, 60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();

    raise_shield(d);
    d.f.run_for(0.5F);
    REQUIRE(combat.land({.attacker = skeleton, .target = d.f.player}).result == game::blow_result::blocked);
    const float32 worn = d.f.state().guard().get_durability();
    REQUIRE(worn < d.f.state().guard().get_max_durability());

    d.f.run_for(2.0F);
    REQUIRE(d.f.state().guard().get_durability() == Catch::Approx(worn));

    d.f.mapper().button(mouse::buttons::RIGHT, false);
    d.f.run_for(1.0F);
    REQUIRE(d.f.state().guard().get_durability() > worn + 5.0F);
}

TEST_CASE("a brain within reach strikes a fighter that shifts about instead of shuffling after it", "[game][brain]") {
    duel d;
    d.f.world.system<game::combat_system>().resize(d.f.player, 10000);
    const auto skeleton = armed_undead_ahead(d, 30.0F);
    d.f.world.system<game::brain_system>().grant(skeleton);
    const auto mind = [&]() -> const game::brain_component& {
        return d.f.world.get<game::brain_component>(skeleton);
    };
    d.f.run_for(0.2F);
    REQUIRE(mind().get_state() == game::brain_state::striking);

    auto& moved = d.f.world.system<ecs::transform_system>();
    for (int32 step = 0; step < 6; ++step) {
        const vec3f at = d.f.world.get<ecs::transform_component>(d.f.player).get_position();
        moved.modify(d.f.player).set_position(at + d.look() * (step % 2 == 0 ? -10.0F : 10.0F));
        d.f.run_for(0.25F);
        REQUIRE(mind().get_state() != game::brain_state::chasing);
    }
    REQUIRE(mind().get_strike_count() >= 1);
    REQUIRE(d.f.state().vigor().get_health() < 10000);
}

// см. docs/ENGINE.md#лук
TEST_CASE("a draw asked for in the air begins by itself on landing while the button is held", "[game][bow]") {
    duel d{false};
    archer(d);

    d.f.tap(keys::SPACE);
    d.f.ticks_until([&] { return d.f.state().locomotion().get_air_state() != game::air_state::ground; });
    d.f.hold(true);
    d.f.run_for(0.2F);
    REQUIRE(d.f.state().locomotion().get_air_state() != game::air_state::ground);
    REQUIRE(d.f.state().bow().get_bow_phase() == game::bow_phase::rest);

    d.f.ticks_until([&] { return d.f.state().bow().get_bow_phase() != game::bow_phase::rest; }, 400);
    REQUIRE(d.f.state().bow().get_bow_phase() == game::bow_phase::drawing);
    REQUIRE(d.f.state().bow().get_arrows_loosed() == 0);
    d.f.hold(false);
}

TEST_CASE("a draw asked for in the air and let go before landing is forgotten", "[game][bow]") {
    duel d{false};
    archer(d);

    d.f.tap(keys::SPACE);
    d.f.ticks_until([&] { return d.f.state().locomotion().get_air_state() != game::air_state::ground; });
    d.f.hold(true);
    d.f.run_for(0.2F);
    d.f.hold(false);
    d.f.run_for(2.0F);
    REQUIRE(d.f.state().bow().get_bow_phase() == game::bow_phase::rest);
    REQUIRE(d.f.state().bow().get_arrows_loosed() == 0);
}

// см. docs/ENGINE.md#ресурс-и-откаты
TEST_CASE("a shield charge that lands leaves enough rage for the whirl and then the pommel after one more blow", "[game][resource]") {
    duel d{false};
    without_luck(d);
    d.f.world.system<game::fighter_system>().become(d.f.player, class_named("warrior"));
    static_cast<void>(undead_ahead(d, 45.0F));
    d.f.run_for(0.3F);

    d.f.tap(keys::R);
    d.f.ticks_until([&] { return d.f.state().shield().get_charge_count() == 1; });
    d.f.ticks_until([&] { return !d.f.state().shield().is_charging(); });
    d.f.run_for(0.1F);
    REQUIRE(d.f.state().resource().get_value() == 45.0F);
}

TEST_CASE("a parry feeds twice the rage of a plain block", "[game][resource]") {
    duel d;
    d.f.world.system<game::fighter_system>().become(d.f.player, class_named("warrior"));
    d.f.world.system<ecs::transform_system>().modify(d.f.player).set_rotation(math::quat_look_y(d.look()));
    const auto skeleton = undead_ahead(d, 60.0F);
    auto& combat        = d.f.world.system<game::combat_system>();
    d.f.run_for(0.6F);
    d.f.world.system<ecs::transform_system>().modify(d.f.player).set_rotation(math::quat_look_y(d.look()));

    raise_shield(d);
    REQUIRE(combat.land({.attacker = skeleton, .target = d.f.player}).result == game::blow_result::parried);
    d.f.tick();
    REQUIRE(d.f.state().resource().get_value() == 20.0F);
}

// см. docs/ENGINE.md#опора-на-чужом-теле
TEST_CASE("a fighter that lands on another's head stands there instead of falling forever", "[game][walker]") {
    duel d{false};
    const auto rider = d.stand_ahead(0.0F);
    auto& moved      = d.f.world.system<ecs::transform_system>();
    const vec3f feet = d.f.world.get<ecs::transform_component>(d.f.player).get_position();
    moved.modify(rider).set_position(feet + vec3f{0.0F, 60.0F, 0.0F});

    d.f.run_for(1.5F);
    const float32 above = d.f.world.get<ecs::transform_component>(rider).get_position().y - feet.y;
    REQUIRE(above > 15.0F);
    REQUIRE(d.f.world.get<ecs::rigid_body_component>(rider).is_grounded());
    REQUIRE(game::fighter_view{d.f.world, rider}.locomotion().get_air_state() == game::air_state::ground);

    d.f.run_for(1.0F);
    REQUIRE(game::fighter_view{d.f.world, rider}.locomotion().get_air_state() == game::air_state::ground);
    REQUIRE(
        d.f.world.get<ecs::transform_component>(rider).get_position().y - feet.y ==
        Catch::Approx(above).margin(1.5F)
    );
}

// см. docs/ENGINE.md#тело-погибшего
TEST_CASE("a dead fighter keeps its box and stays where it died", "[game][combat]") {
    duel d{false};
    const auto target   = d.stand_ahead(60.0F);
    auto& reactions     = d.f.world.system<game::humanoid_reaction_system>();
    const auto box      = [&] { return d.f.world.get<ecs::collider_component>(target); };
    const vec3f upright = box().get_body()->size;
    d.f.run_for(0.3F);

    REQUIRE(reactions.die(target));
    REQUIRE(box().is_passable());
    REQUIRE(box().get_body()->size.y == upright.y);
    const float32 died_at = d.f.world.get<ecs::transform_component>(target).get_position().y;
    d.f.run_for(1.0F);
    REQUIRE(d.f.world.get<ecs::transform_component>(target).get_position().y == Catch::Approx(died_at).margin(1.0F));

    REQUIRE(reactions.revive(target));
    REQUIRE_FALSE(box().is_passable());
}

namespace {

auto wall_ahead(duel& d, float32 ahead, voxel with, int32 tall = 8) -> void {
    const vec3f at   = d.spot_ahead(ahead);
    const vec3f side = vec3f{d.look().z, 0.0F, -d.look().x};
    auto* grid       = d.f.world.system<ecs::world_grid_system>().grid();
    const auto cell  = [&](const vec3f& point) {
        return vec3i{
            static_cast<int32>(std::floor(point.x / static_cast<float32>(units_per_voxel))),
            static_cast<int32>(std::floor(point.y / static_cast<float32>(units_per_voxel))),
            static_cast<int32>(std::floor(point.z / static_cast<float32>(units_per_voxel))),
        };
    };
    const vec3i one = cell(at - side * 60.0F);
    const vec3i two = cell(at + side * 60.0F);
    const vec3i low{std::min(one.x, two.x), one.y, std::min(one.z, two.z)};
    const vec3i high{std::max(one.x, two.x), one.y + tall - 1, std::max(one.z, two.z)};
    static_cast<void>(grid->fill_voxels(low, high, with));
}

auto turn_away(duel& d, ecs::entity fighter) -> void {
    d.f.world.system<ecs::transform_system>().modify(fighter).set_rotation(math::quat_look_y(d.look()));
    d.f.world.system<game::body_drive_system>().face(fighter, d.look());
}

auto mind_of(const duel& d, ecs::entity fighter) -> const game::brain_component& {
    return d.f.world.get<game::brain_component>(fighter);
}

}  // namespace

// см. docs/ENGINE.md#восприятие
TEST_CASE("a brain does not see through a wall and notices the enemy once the wall is gone", "[game][brain]") {
    duel d;
    const auto skeleton = armed_undead_ahead(d, 200.0F);
    wall_ahead(d, 100.0F, voxels::gray[4]);
    d.f.world.system<game::brain_system>().grant(skeleton);
    const float32 stood_at = along_look(d, skeleton);

    d.f.run_for(1.0F);
    REQUIRE_FALSE(mind_of(d, skeleton).get_target().is_valid());
    REQUIRE(mind_of(d, skeleton).get_state() == game::brain_state::idle);
    REQUIRE(along_look(d, skeleton) == Catch::Approx(stood_at).margin(1.0F));

    wall_ahead(d, 100.0F, voxels::air);
    d.f.run_for(0.5F);
    REQUIRE(mind_of(d, skeleton).get_target() == d.f.player);
    REQUIRE(mind_of(d, skeleton).sees_target());
    REQUIRE(mind_of(d, skeleton).get_state() == game::brain_state::chasing);
}

TEST_CASE("a brain misses what is behind its back until it comes close or strikes", "[game][brain]") {
    duel d;
    const auto skeleton = armed_undead_ahead(d, 200.0F);
    turn_away(d, skeleton);
    d.f.world.system<game::brain_system>().grant(skeleton);

    d.f.run_for(0.4F);
    REQUIRE_FALSE(mind_of(d, skeleton).get_target().is_valid());

    static_cast<void>(d.f.world.system<game::combat_system>().land({
        .attacker = d.f.player, .target = skeleton, .ranged = true,
    }));
    d.f.run_for(0.1F);
    REQUIRE(mind_of(d, skeleton).get_target() == d.f.player);

    duel near;
    const auto close = armed_undead_ahead(near, 60.0F);
    turn_away(near, close);
    near.f.world.system<game::brain_system>().grant(close);
    near.f.run_for(0.4F);
    REQUIRE(mind_of(near, close).get_target() == near.f.player);
}

TEST_CASE("a brain that loses sight walks to where it last saw the enemy and then forgets it", "[game][brain]") {
    duel d;
    const auto skeleton = armed_undead_ahead(d, 260.0F);
    d.f.world.system<game::brain_system>().grant(skeleton, {.senses = {.forget_seconds = 1.2F}});
    d.f.run_for(0.4F);
    REQUIRE(mind_of(d, skeleton).sees_target());
    const float32 seen_from = along_look(d, skeleton);

    wall_ahead(d, 100.0F, voxels::gray[4]);
    d.f.run_for(0.5F);
    REQUIRE_FALSE(mind_of(d, skeleton).sees_target());
    REQUIRE(mind_of(d, skeleton).get_target() == d.f.player);
    REQUIRE(mind_of(d, skeleton).get_state() == game::brain_state::searching);
    REQUIRE(along_look(d, skeleton) < seen_from - 10.0F);

    d.f.run_for(1.2F);
    REQUIRE_FALSE(mind_of(d, skeleton).get_target().is_valid());
    REQUIRE(mind_of(d, skeleton).get_state() == game::brain_state::idle);
    REQUIRE(d.f.state().vigor().get_health() == d.f.state().vigor().get_max_health());
}

namespace {

struct stair_site {
    ecs::world_grid* grid;
    vec3i feet;

    explicit stair_site(duel& d) : grid{d.f.world.system<ecs::world_grid_system>().grid()} {
        const vec3f at = d.f.world.get<ecs::transform_component>(d.f.player).get_position();
        const auto cx  = static_cast<int32>(std::floor(at.x / static_cast<float32>(units_per_voxel)));
        const auto cz  = static_cast<int32>(std::floor(at.z / static_cast<float32>(units_per_voxel)));
        feet           = {cx, *grid->get_surface_voxel_y(cx, cz) + 1, cz};
    }

    auto raise(int32 z0, int32 z1, int32 height, voxel with = voxels::gray[8]) const -> void {
        static_cast<void>(grid->fill_voxels(
            {feet.x - 3, feet.y, feet.z + z0}, {feet.x + 3, feet.y + height - 1, feet.z + z1}, with
        ));
    }

    [[nodiscard]] auto point(int32 x, int32 level, int32 z) const -> vec3f {
        const auto unit = static_cast<float32>(units_per_voxel);
        return {
            (static_cast<float32>(feet.x + x) + 0.5F) * unit, static_cast<float32>(feet.y + level) * unit,
            (static_cast<float32>(feet.z + z) + 0.5F) * unit,
        };
    }
};

}  // namespace

// см. docs/ENGINE.md#поиск-по-частям
TEST_CASE("a path found a few nodes at a time is the path found in one go", "[game][path]") {
    duel d;
    const auto* grid = d.f.world.system<ecs::world_grid_system>().grid();
    const game::walker_shape walker;
    const vec3f from = d.f.world.get<ecs::transform_component>(d.f.player).get_position();
    const vec3f to   = d.spot_ahead(200.0F);
    wall_ahead(d, 100.0F, voxels::gray[4]);

    game::path_search whole;
    std::vector<vec3f> at_once;
    REQUIRE(whole.find(*grid, walker, from, to, at_once) == game::path_outcome::reached);

    game::path_search sliced;
    std::vector<vec3f> in_parts;
    REQUIRE(sliced.begin(*grid, walker, from, to));
    std::optional<game::path_outcome> outcome;
    uint32 slices = 0;
    while (!outcome && slices < 1000) {
        outcome = sliced.advance(*grid, 7, in_parts);
        ++slices;
    }

    REQUIRE(outcome == game::path_outcome::reached);
    REQUIRE(slices > 3);
    REQUIRE(in_parts.size() == at_once.size());
    for (std::size_t at = 0; at < in_parts.size(); ++at) {
        REQUIRE(math::length(in_parts[at] - at_once[at]) < 0.01F);
    }
}

// см. docs/ENGINE.md#поиск-пути
TEST_CASE("a path goes straight over open ground and around a wall that stands in the way", "[game][path]") {
    duel d;
    const auto* grid = d.f.world.system<ecs::world_grid_system>().grid();
    game::path_search search;
    const game::walker_shape walker;
    const vec3f from = d.f.world.get<ecs::transform_component>(d.f.player).get_position();
    const vec3f to   = d.spot_ahead(200.0F);
    const vec3f side{d.look().z, 0.0F, -d.look().x};

    REQUIRE(search.walks_straight(*grid, walker, from, to));

    wall_ahead(d, 100.0F, voxels::gray[4]);
    REQUIRE_FALSE(search.walks_straight(*grid, walker, from, to));

    std::vector<vec3f> path;
    REQUIRE(search.find(*grid, walker, from, to, path) == game::path_outcome::reached);
    REQUIRE(path.size() > 20);
    float32 widest = 0.0F;
    vec3f before   = from;
    for (const vec3f& at : path) {
        REQUIRE(math::length(vec3f{at.x - before.x, 0.0F, at.z - before.z}) <= 1.5F * units_per_voxel + 8.0F);
        REQUIRE(grid->get_voxel(vec3i{
            static_cast<int32>(std::floor(at.x)), static_cast<int32>(std::floor(at.y + 1.0F)),
            static_cast<int32>(std::floor(at.z)),
        }).is_empty());
        widest = std::max(widest, std::abs(math::dot(at - from, side)));
        before = at;
    }
    REQUIRE(widest > 60.0F);
    REQUIRE(math::length(path.back() - to) < 2.0F * units_per_voxel);
}

TEST_CASE("a path climbs stairs to a platform, and without them stops at its foot", "[game][path]") {
    duel d;
    const stair_site site{d};
    game::path_search search;
    const game::walker_shape walker;
    site.raise(-16, -16, 1);
    site.raise(-17, -17, 2);
    site.raise(-18, -18, 3);
    site.raise(-26, -19, 4);
    const vec3f ground = site.point(0, 0, 0);
    const vec3f top    = site.point(0, 4, -23);

    std::vector<vec3f> path;
    REQUIRE(search.find(*site.grid, walker, ground, top, path) == game::path_outcome::reached);
    REQUIRE(path.back().y == Catch::Approx(top.y));
    REQUIRE_FALSE(search.walks_straight(*site.grid, walker, ground, site.point(0, 0, -30)));

    site.raise(-18, -16, 3, voxels::air);
    REQUIRE(search.find(*site.grid, walker, ground, top, path) == game::path_outcome::partial);
    REQUIRE(path.back().y == Catch::Approx(ground.y));
}

TEST_CASE("a path leaves a platform by its stairs rather than over an edge higher than the walker", "[game][path]") {
    duel d;
    const stair_site site{d};
    game::path_search search;
    const game::walker_shape walker;
    site.raise(-16, -16, 1);
    site.raise(-17, -17, 2);
    site.raise(-18, -18, 3);
    site.raise(-26, -19, 4);
    const vec3f top   = site.point(0, 4, -23);
    const vec3f aside = site.point(10, 0, -23);

    REQUIRE_FALSE(search.walks_straight(*site.grid, walker, top, aside));
    std::vector<vec3f> path;
    REQUIRE(search.find(*site.grid, walker, top, aside, path) == game::path_outcome::reached);
    const float32 stair_z = site.point(0, 0, -17).z;
    const bool by_stairs  = std::ranges::any_of(path, [&](const vec3f& at) {
        return std::abs(at.z - stair_z) < static_cast<float32>(units_per_voxel);
    });
    REQUIRE(by_stairs);
    REQUIRE(path.size() > 15);
}

TEST_CASE("a brain that knows where the enemy is walks around a wall to strike it", "[game][brain]") {
    duel d;
    d.f.world.system<game::combat_system>().resize(d.f.player, 10000);
    const auto skeleton = armed_undead_ahead(d, 200.0F);
    wall_ahead(d, 100.0F, voxels::gray[4]);
    d.f.world.system<game::brain_system>().grant(skeleton);
    d.f.run_for(0.5F);
    REQUIRE_FALSE(mind_of(d, skeleton).get_target().is_valid());

    static_cast<void>(d.f.world.system<game::combat_system>().land({
        .attacker = d.f.player, .target = skeleton, .ranged = true,
    }));
    d.f.run_for(0.3F);
    REQUIRE(mind_of(d, skeleton).get_target() == d.f.player);
    REQUIRE_FALSE(mind_of(d, skeleton).walks_directly());
    REQUIRE(mind_of(d, skeleton).get_path().size() > 10);

    d.f.ticks_until([&] { return d.f.state().vigor().get_health() < 10000; }, 1200);
    REQUIRE(d.f.state().vigor().get_health() < 10000);
}

TEST_CASE("a brain that loses sight behind a wall goes round it and finds the enemy again", "[game][brain]") {
    duel d;
    d.f.world.system<game::combat_system>().resize(d.f.player, 10000);
    const auto skeleton = armed_undead_ahead(d, 200.0F);
    d.f.world.system<game::brain_system>().grant(skeleton);
    d.f.run_for(0.4F);
    REQUIRE(mind_of(d, skeleton).sees_target());

    wall_ahead(d, 100.0F, voxels::gray[4]);
    d.f.run_for(0.4F);
    REQUIRE(mind_of(d, skeleton).get_state() == game::brain_state::searching);

    d.f.ticks_until([&] { return d.f.state().vigor().get_health() < 10000; }, 1200);
    REQUIRE(d.f.state().vigor().get_health() < 10000);
    REQUIRE(mind_of(d, skeleton).sees_target());
}

// см. docs/ENGINE.md#прыжок-и-спуск
TEST_CASE("a path jumps onto a low wall and drops off it instead of going round", "[game][path]") {
    duel d;
    const auto* grid = d.f.world.system<ecs::world_grid_system>().grid();
    const vec3f from = d.f.world.get<ecs::transform_component>(d.f.player).get_position();
    const vec3f to   = d.spot_ahead(200.0F);
    wall_ahead(d, 100.0F, voxels::gray[4], 3);

    game::path_search search;
    std::vector<vec3f> round;
    REQUIRE(search.find(*grid, game::walker_shape{.half_width = 3.0F}, from, to, round) == game::path_outcome::reached);

    std::vector<vec3f> over;
    const game::walker_shape leaper{.half_width = 3.0F, .jump_voxels = 3, .drop_voxels = 6};
    REQUIRE(search.find(*grid, leaper, from, to, over) == game::path_outcome::reached);
    const auto top_of = [](const std::vector<vec3f>& path) { return std::ranges::max(path, {}, &vec3f::y).y; };
    REQUIRE(top_of(over) >= from.y + 3.0F * units_per_voxel - 1.0F);
    REQUIRE(top_of(round) < from.y + units_per_voxel);

    const game::walker_shape short_leap{.half_width = 3.0F, .jump_voxels = 2, .drop_voxels = 6};
    std::vector<vec3f> blocked;
    REQUIRE(search.find(*grid, short_leap, from, to, blocked) == game::path_outcome::reached);
    REQUIRE(top_of(blocked) < from.y + units_per_voxel);
}

// см. docs/ENGINE.md#тело-погибшего
TEST_CASE("the living walk through the place where a fighter died", "[game][brain]") {
    duel d;
    d.f.world.system<game::combat_system>().resize(d.f.player, 10000);
    const auto fallen   = armed_undead_ahead(d, 60.0F);
    const auto skeleton = armed_undead_ahead(d, 120.0F);
    auto& reactions     = d.f.world.system<game::humanoid_reaction_system>();
    REQUIRE(reactions.die(fallen));
    REQUIRE(d.f.world.get<ecs::collider_component>(fallen).is_passable());

    d.f.world.system<game::brain_system>().grant(skeleton);
    float32 widest = 0.0F;
    const vec3f side{d.look().z, 0.0F, -d.look().x};
    const vec3f origin = d.f.world.get<ecs::transform_component>(d.f.player).get_position();
    d.f.ticks_until(
        [&] {
            const vec3f at = d.f.world.get<ecs::transform_component>(skeleton).get_position();
            widest         = std::max(widest, std::abs(math::dot(at - origin, side)));
            return d.f.state().vigor().get_health() < 10000;
        },
        600
    );
    REQUIRE(d.f.state().vigor().get_health() < 10000);
    REQUIRE(widest < 6.0F);

    REQUIRE(reactions.revive(fallen));
    REQUIRE_FALSE(d.f.world.get<ecs::collider_component>(fallen).is_passable());
}

// см. docs/ENGINE.md#бой-по-ситуации
TEST_CASE("a brain raises its shield against a strike it sees coming, and never parries", "[game][brain]") {
    duel d;
    without_luck(d);
    const auto skeleton = armed_undead_ahead(d, 30.0F);
    d.f.world.system<game::brain_system>().grant(
        skeleton, {.melee = {.first_strike_seconds = 60.0F, .guard_share = 1.0F, .retreat_every = 0}}
    );
    const auto its = [&] { return game::fighter_view{d.f.world, skeleton}; };
    d.f.run_for(0.6F);
    REQUIRE_FALSE(its().guard().is_raised());

    d.f.click();
    bool raised = false;
    bool blocked = false;
    int32 held_after = 0;
    ecs::tick_event_cursor blows;
    for (int32 tick = 0; tick < 90; ++tick) {
        d.f.tick();
        raised = raised || its().guard().is_raised();
        held_after += its().guard().is_raised() && !d.f.state().sword().is_swinging() ? 1 : 0;
        for (const auto& outcome : d.f.world.tick_events<game::blow_outcome>(blows)) {
            blocked = blocked || (outcome.target == skeleton && outcome.result == game::blow_result::blocked);
            REQUIRE(outcome.result != game::blow_result::parried);
        }
    }
    REQUIRE(raised);
    REQUIRE(blocked);
    REQUIRE(d.f.state().status().get_staggers() == 0);
    REQUIRE(d.f.world.get<game::brain_component>(skeleton).get_guard_count() == 1);
    REQUIRE(static_cast<float32>(held_after) * tick_seconds > 0.4F);

    d.f.run_for(0.7F);
    REQUIRE_FALSE(its().guard().is_raised());
}

TEST_CASE("a brain that chose not to guard takes the blow", "[game][brain]") {
    duel d;
    without_luck(d);
    const auto skeleton = armed_undead_ahead(d, 30.0F);
    d.f.world.system<game::brain_system>().grant(
        skeleton, {.melee = {.first_strike_seconds = 60.0F, .guard_share = 0.0F, .retreat_every = 0}}
    );
    const auto its = [&] { return game::fighter_view{d.f.world, skeleton}; };
    d.f.run_for(0.6F);

    d.swing_once();
    REQUIRE(its().vigor().get_health() < its().vigor().get_max_health());
    REQUIRE(d.f.world.get<game::brain_component>(skeleton).get_guard_count() == 0);
}

TEST_CASE("a brain steps back behind its shield after a series of strikes", "[game][brain]") {
    duel d;
    d.f.world.system<game::combat_system>().resize(d.f.player, 10000);
    const auto skeleton = armed_undead_ahead(d, 30.0F);
    d.f.world.system<game::brain_system>().grant(skeleton, {.melee = {.combo_every = 0, .retreat_every = 1}});
    const auto mind = [&]() -> const game::brain_component& { return mind_of(d, skeleton); };

    d.f.ticks_until([&] { return mind().get_retreat_count() == 1; }, 600);
    REQUIRE(mind().get_strike_count() == 1);
    const float32 struck_from = along_look(d, skeleton);
    d.f.run_for(0.3F);
    REQUIRE(mind().get_state() == game::brain_state::retreating);
    REQUIRE(game::fighter_view{d.f.world, skeleton}.guard().is_raised());
    d.f.run_for(0.4F);
    REQUIRE(along_look(d, skeleton) > struck_from + 10.0F);

    d.f.ticks_until([&] { return mind().get_strike_count() == 2; }, 900);
    REQUIRE(mind().get_strike_count() == 2);
}

TEST_CASE("a brain holds its strike while an ally stands between it and the enemy", "[game][brain]") {
    duel d;
    d.f.world.system<game::combat_system>().resize(d.f.player, 10000);
    const auto front = armed_undead_ahead(d, 30.0F);
    const auto back  = armed_undead_ahead(d, 52.0F);
    d.f.world.system<game::brain_system>().grant(
        back, {.melee = {.strike_range = 60.0F, .reach_range = 70.0F, .retreat_every = 0}}
    );

    d.f.run_for(3.0F);
    REQUIRE(mind_of(d, back).get_state() == game::brain_state::striking);
    REQUIRE(mind_of(d, back).get_strike_count() == 0);

    d.f.world.system<ecs::transform_system>().modify(front).set_position(d.spot_ahead(30.0F, 60.0F));
    d.f.ticks_until([&] { return mind_of(d, back).get_strike_count() == 1; }, 300);
    REQUIRE(mind_of(d, back).get_strike_count() == 1);
}

TEST_CASE("a brain under a drawn bow raises its shield and keeps walking at the archer", "[game][brain]") {
    duel d{false};
    archer(d);
    const auto skeleton = armed_undead_ahead(d, 220.0F);
    d.f.world.system<game::brain_system>().grant(skeleton, {.melee = {.guard_share = 1.0F}});
    d.f.run_for(0.3F);

    d.f.hold(true);
    d.f.run_for(0.6F);
    REQUIRE(game::fighter_view{d.f.world, skeleton}.guard().is_raised());
    const float32 from = along_look(d, skeleton);
    d.f.run_for(1.5F);
    REQUIRE(game::fighter_view{d.f.world, skeleton}.guard().is_raised());
    REQUIRE(mind_of(d, skeleton).get_state() == game::brain_state::guarding);
    REQUIRE(along_look(d, skeleton) < from - 15.0F);

    d.f.hold(false);
    d.f.run_for(0.5F);
    REQUIRE(d.f.state().bow().get_arrows_loosed() == 1);
    REQUIRE(mind_of(d, skeleton).get_state() == game::brain_state::guarding);
    d.f.run_for(1.0F);
    REQUIRE(mind_of(d, skeleton).get_state() != game::brain_state::guarding);
}

// см. docs/ENGINE.md#толпа
TEST_CASE("no more than two brains press one enemy at a time, and the rest wait in a ring", "[game][brain]") {
    duel d;
    d.f.world.system<game::combat_system>().resize(d.f.player, 100000);
    auto& brains = d.f.world.system<game::brain_system>();
    std::vector<ecs::entity> pack;
    for (const float32 aside : {-45.0F, -15.0F, 15.0F, 45.0F}) {
        auto recipe = game::skeleton_recipe;
        recipe.body = "p_humanoid";
        const auto one = d.f.world.system<game::fighter_system>().spawn(recipe);
        d.f.world.system<ecs::transform_system>().modify(one).set_position(d.spot_ahead(150.0F, aside));
        d.f.world.system<game::body_drive_system>().face(one, d.look() * -1.0F);
        pack.push_back(one);
    }
    d.f.run_for(0.4F);
    for (const auto one : pack) {
        brains.grant(one, {.melee = {.retreat_every = 0}});
    }

    const auto holders = [&] {
        return std::ranges::count_if(pack, [&](ecs::entity one) { return mind_of(d, one).holds_token(); });
    };
    bool two_at_once = false;
    for (int32 tick = 0; tick < 500; ++tick) {
        d.f.tick();
        REQUIRE(holders() <= 2);
        two_at_once = two_at_once || holders() == 2;
    }
    REQUIRE(two_at_once);
    REQUIRE(d.f.state().vigor().get_health() < 100000);

    const vec3f centre = d.f.world.get<ecs::transform_component>(d.f.player).get_position();
    for (const auto one : pack) {
        const vec3f at     = d.f.world.get<ecs::transform_component>(one).get_position();
        const float32 away = math::length(vec3f{at.x - centre.x, 0.0F, at.z - centre.z});
        if (mind_of(d, one).holds_token()) {
            REQUIRE(away < 70.0F);
        } else {
            REQUIRE(mind_of(d, one).get_state() == game::brain_state::waiting);
            REQUIRE(mind_of(d, one).get_strike_count() == 0);
            REQUIRE(away > 75.0F);
            REQUIRE(away < 130.0F);
        }
    }
}

TEST_CASE("a brain that steps back gives its turn to one that waited", "[game][brain]") {
    duel d;
    d.f.world.system<game::combat_system>().resize(d.f.player, 100000);
    auto& brains = d.f.world.system<game::brain_system>();
    brains.crowd().tokens.attackers_per_target = 1;
    std::vector<ecs::entity> pack;
    for (const float32 aside : {-20.0F, 20.0F}) {
        auto recipe = game::skeleton_recipe;
        recipe.body = "p_humanoid";
        const auto one = d.f.world.system<game::fighter_system>().spawn(recipe);
        d.f.world.system<ecs::transform_system>().modify(one).set_position(d.spot_ahead(120.0F, aside));
        d.f.world.system<game::body_drive_system>().face(one, d.look() * -1.0F);
        pack.push_back(one);
    }
    d.f.run_for(0.4F);
    for (const auto one : pack) {
        brains.grant(one, {.melee = {.combo_every = 0, .retreat_every = 1}});
    }

    std::array<bool, 2> pressed{};
    for (int32 tick = 0; tick < 1500 && !(pressed[0] && pressed[1]); ++tick) {
        d.f.tick();
        REQUIRE((mind_of(d, pack[0]).holds_token() && mind_of(d, pack[1]).holds_token()) == false);
        pressed[0] = pressed[0] || mind_of(d, pack[0]).get_strike_count() > 0;
        pressed[1] = pressed[1] || mind_of(d, pack[1]).get_strike_count() > 0;
    }
    REQUIRE(pressed[0]);
    REQUIRE(pressed[1]);
}

TEST_CASE("a path goes round a fighter that stands in the way", "[game][path]") {
    duel d;
    const auto* grid = d.f.world.system<ecs::world_grid_system>().grid();
    game::path_search search;
    const game::walker_shape walker;
    const vec3f from = d.f.world.get<ecs::transform_component>(d.f.player).get_position();
    const vec3f to   = d.spot_ahead(120.0F);
    const std::array<vec3f, 1> standing{d.spot_ahead(60.0F)};

    REQUIRE(search.walks_straight(*grid, walker, from, to));
    search.set_crowd(standing);
    REQUIRE_FALSE(search.walks_straight(*grid, walker, from, to));

    std::vector<vec3f> path;
    REQUIRE(search.find(*grid, walker, from, to, path) == game::path_outcome::reached);
    for (const vec3f& at : path) {
        REQUIRE(math::length(vec3f{at.x - standing[0].x, 0.0F, at.z - standing[0].z}) > 0.7F * units_per_voxel);
    }
}

namespace {

auto pack_ahead(duel& d, std::initializer_list<std::pair<float32, float32>> spots) -> std::vector<ecs::entity> {
    std::vector<ecs::entity> pack;
    for (const auto& [ahead, aside] : spots) {
        auto recipe = game::skeleton_recipe;
        recipe.body = "p_humanoid";
        const auto one = d.f.world.system<game::fighter_system>().spawn(recipe);
        d.f.world.system<ecs::transform_system>().modify(one).set_position(d.spot_ahead(ahead, aside));
        d.f.world.system<game::body_drive_system>().face(one, d.look() * -1.0F);
        pack.push_back(one);
    }
    d.f.run_for(0.4F);
    return pack;
}

auto flat_spot(const duel& d, ecs::entity fighter) -> vec3f {
    const vec3f at = d.f.world.get<ecs::transform_component>(fighter).get_position();
    return {at.x, 0.0F, at.z};
}

}  // namespace

// см. docs/ENGINE.md#строй
TEST_CASE("brains that run the same way keep a gap instead of running as a heap", "[game][brain]") {
    duel d;
    d.f.world.system<game::combat_system>().resize(d.f.player, 10000);
    const auto pack = pack_ahead(d, {{380.0F, 0.0F}, {400.0F, 4.0F}, {420.0F, -4.0F}, {440.0F, 0.0F}});
    auto& brains    = d.f.world.system<game::brain_system>();
    for (const auto one : pack) {
        brains.grant(one);
    }

    float32 closest = 1000.0F;
    d.f.run_for(1.0F);
    for (int32 tick = 0; tick < 150; ++tick) {
        d.f.tick();
        for (std::size_t one = 0; one < pack.size(); ++one) {
            for (std::size_t two = one + 1; two < pack.size(); ++two) {
                closest = std::min(closest, math::length(flat_spot(d, pack[one]) - flat_spot(d, pack[two])));
            }
        }
    }

    REQUIRE(closest >= 18.0F);
    REQUIRE(math::length(flat_spot(d, pack.front()) - flat_spot(d, d.f.player)) < 300.0F);
}

TEST_CASE("brains that wait do not shadow every step of the enemy, only a real move", "[game][brain]") {
    duel d;
    d.f.world.system<game::combat_system>().resize(d.f.player, 100000);
    auto& brains    = d.f.world.system<game::brain_system>();
    const auto pack = pack_ahead(d, {{150.0F, -45.0F}, {150.0F, -15.0F}, {150.0F, 15.0F}, {150.0F, 45.0F}});
    for (const auto one : pack) {
        brains.grant(one, {.melee = {.strike_pause_seconds = 60.0F, .retreat_every = 0}});
    }
    d.f.run_for(7.0F);

    std::vector<ecs::entity> waiting;
    for (const auto one : pack) {
        if (!mind_of(d, one).holds_token()) {
            waiting.push_back(one);
        }
    }
    REQUIRE(waiting.size() == 2);
    const std::array<vec3f, 2> stood{flat_spot(d, waiting[0]), flat_spot(d, waiting[1])};
    REQUIRE(math::length(stood[0] - stood[1]) > 30.0F);
    for (const auto one : waiting) {
        const auto& placed = d.f.world.get<ecs::transform_component>(one);
        const vec3f facing = placed.get_world_matrix() * vec3f{0.0F, 0.0F, 1.0F} -
            placed.get_world_matrix() * vec3f{0.0F, 0.0F, 0.0F};
        const vec3f toward = math::normalize(flat_spot(d, d.f.player) - flat_spot(d, one));
        const vec3f looks  = d.f.world.get<game::control_component>(one).get_frame().look_forward_flat();
        const float32 body_lag = d.f.world.system<game::body_drive_system>().tuning().watch_turn_degrees + 5.0F;
        REQUIRE(math::dot(math::normalize(looks), toward) > 0.9F);
        REQUIRE(math::dot(math::normalize(vec3f{facing.x, 0.0F, facing.z}), toward) > std::cos(math::radians(body_lag)));
    }

    auto& moved      = d.f.world.system<ecs::transform_system>();
    const vec3f home = d.f.world.get<ecs::transform_component>(d.f.player).get_position();
    moved.modify(d.f.player).set_position(home + vec3f{d.look().z, 0.0F, -d.look().x} * 14.0F);
    d.f.run_for(2.5F);
    REQUIRE(math::length(flat_spot(d, waiting[0]) - stood[0]) < 4.0F);
    REQUIRE(math::length(flat_spot(d, waiting[1]) - stood[1]) < 4.0F);

    moved.modify(d.f.player).set_position(home - d.look() * 170.0F);
    d.f.run_for(6.0F);
    const bool followed = std::ranges::any_of(pack, [&](ecs::entity one) {
        return !mind_of(d, one).holds_token() &&
            math::length(flat_spot(d, one) - flat_spot(d, d.f.player)) < 165.0F;
    });
    REQUIRE(followed);
}

TEST_CASE("two brains with a turn come at the enemy from different sides", "[game][brain]") {
    duel d;
    d.f.world.system<game::combat_system>().resize(d.f.player, 100000);
    auto& brains    = d.f.world.system<game::brain_system>();
    const auto pack = pack_ahead(d, {{120.0F, 0.0F}, {160.0F, 0.0F}});
    for (const auto one : pack) {
        brains.grant(one, {.melee = {.retreat_every = 0}});
    }

    d.f.ticks_until([&] {
        return mind_of(d, pack[0]).get_strike_count() > 0 && mind_of(d, pack[1]).get_strike_count() > 0;
    }, 1200);
    REQUIRE(mind_of(d, pack[0]).get_strike_count() > 0);
    REQUIRE(mind_of(d, pack[1]).get_strike_count() > 0);

    const vec3f centre = flat_spot(d, d.f.player);
    const vec3f one    = math::normalize(flat_spot(d, pack[0]) - centre);
    const vec3f two    = math::normalize(flat_spot(d, pack[1]) - centre);
    REQUIRE(math::dot(one, two) < std::cos(math::radians(40.0F)));
}

TEST_CASE("a brain keeps the distance of a strike instead of pressing into the enemy's body", "[game][brain]") {
    duel d;
    d.f.world.system<game::combat_system>().resize(d.f.player, 100000);
    const auto skeleton = armed_undead_ahead(d, 60.0F);
    d.f.world.system<game::brain_system>().grant(skeleton, {.melee = {.retreat_every = 0}});
    const auto its = [&] { return game::fighter_view{d.f.world, skeleton}; };

    int32 resting = 0;
    int32 pressed = 0;
    for (int32 tick = 0; tick < 700; ++tick) {
        d.f.tick();
        const float32 away = math::length(flat_spot(d, skeleton) - flat_spot(d, d.f.player));
        if (!its().sword().is_swinging() && mind_of(d, skeleton).get_strike_count() >= 2) {
            ++resting;
            pressed += away < 18.0F ? 1 : 0;
        }
    }
    REQUIRE(mind_of(d, skeleton).get_strike_count() >= 4);
    REQUIRE(resting > 60);
    REQUIRE(pressed * 2 < resting);
    REQUIRE(d.f.state().vigor().get_health() < 100000);

    float32 settled = 0.0F;
    int32 samples   = 0;
    for (int32 tick = 0; tick < 300; ++tick) {
        d.f.tick();
        if (!its().sword().is_swinging() && mind_of(d, skeleton).get_state() == game::brain_state::striking) {
            settled += math::length(flat_spot(d, skeleton) - flat_spot(d, d.f.player));
            ++samples;
        }
    }
    REQUIRE(samples > 0);
    REQUIRE(settled / static_cast<float32>(samples) > 19.0F);
}

namespace {

auto archer_ahead(duel& d, float32 ahead) -> ecs::entity {
    auto recipe = game::skeleton_archer_recipe;
    recipe.body = "p_humanoid";
    const auto one = d.f.world.system<game::fighter_system>().spawn(recipe);
    d.f.world.system<ecs::transform_system>().modify(one).set_position(d.spot_ahead(ahead));
    d.f.world.system<ecs::transform_system>().modify(one).set_rotation(math::quat_look_y(d.look() * -1.0F));
    d.f.world.system<game::body_drive_system>().face(one, d.look() * -1.0F);
    d.f.run_for(0.4F);
    return one;
}

}  // namespace

// см. docs/ENGINE.md#лучник
TEST_CASE("an archer's brain draws in full, looses and hits a fighter standing in its range", "[game][brain]") {
    duel d{false};
    d.f.world.system<game::combat_system>().resize(d.f.player, 10000);
    const auto bowman = archer_ahead(d, 300.0F);
    d.f.world.system<game::brain_system>().grant(bowman, {.behavior = game::brain_behavior::ranged});
    const float32 stood_at = along_look(d, bowman);

    d.f.ticks_until([&] { return d.f.state().vigor().get_health() < 10000; }, 500);
    REQUIRE(d.f.state().vigor().get_health() < 10000);
    REQUIRE(mind_of(d, bowman).get_shot_count() >= 1);
    REQUIRE(game::fighter_view{d.f.world, bowman}.bow().get_shot_power() == Catch::Approx(1.0F));
    REQUIRE(along_look(d, bowman) == Catch::Approx(stood_at).margin(6.0F));

    d.f.ticks_until([&] { return mind_of(d, bowman).get_shot_count() >= 3; }, 900);
    REQUIRE(mind_of(d, bowman).get_shot_count() >= 3);
}

// см. docs/ENGINE.md#лучник-не-мечется
TEST_CASE("an archer that has backed away stands facing its enemy", "[game][brain]") {
    duel d{false};
    d.f.world.system<game::combat_system>().resize(d.f.player, 100000);
    const auto bowman = archer_ahead(d, 120.0F);
    d.f.world.system<game::brain_system>().grant(
        bowman, {.behavior = game::brain_behavior::ranged, .ranged = {.shot_pause_seconds = 60.0F}}
    );

    const float32 turn = d.f.world.get<game::brain_component>(bowman).get_profile().legs.turn_degrees_per_second;
    const auto longest = static_cast<int32>(std::ceil(180.0F / turn / tick_seconds)) + 2;
    int32 turned_away  = 0;
    int32 longest_away = 0;
    int32 standing     = 0;
    for (int32 tick = 0; tick < 480; ++tick) {
        d.f.tick();
        const auto& frame = d.f.world.get<game::control_component>(bowman).get_frame();
        if (frame.move_forward != 0.0F || tick < 30) {
            turned_away = 0;
            continue;
        }
        ++standing;
        const vec3f to_enemy = flat_spot(d, d.f.player) - flat_spot(d, bowman);
        const bool away      = math::dot(frame.look_forward_flat(), math::normalize(to_enemy)) < 0.9F;
        turned_away          = away ? turned_away + 1 : 0;
        longest_away         = std::max(longest_away, turned_away);
    }

    REQUIRE(standing > 60);
    REQUIRE(longest_away <= longest);
}

// см. docs/ENGINE.md#голова-первой
TEST_CASE("a watchful fighter turns its head for a glance and its body with steps for a turn", "[game][body]") {
    duel d{false};
    const auto watcher = d.stand_ahead(60.0F);
    d.f.world.system<game::body_drive_system>().keep_watch(watcher, true);
    const auto& tuning = d.f.world.system<game::body_drive_system>().tuning();
    const auto yaw_of_body = [&] {
        const vec3f ahead = math::rotation_matrix(d.f.world.get<ecs::transform_component>(watcher).get_rotation()) *
            vec3f{0.0F, 0.0F, 1.0F};
        return math::degrees(std::atan2(ahead.x, ahead.z));
    };
    const auto look_for = [&](float32 yaw, float32 seconds) {
        for (float32 passed = 0.0F; passed < seconds; passed += tick_seconds) {
            game::input_frame frame;
            frame.tick             = d.f.world.tick_count() + 1;
            frame.look_yaw_degrees = yaw;
            d.f.world.system<game::control_system>().submit(watcher, frame);
            d.f.tick();
        }
    };
    const float32 start = yaw_of_body();
    look_for(start, 0.5F);
    const uint32 steps = game::fighter_view{d.f.world, watcher}.pose().turn_steps;

    look_for(start + 20.0F, 1.0F);
    CHECK(std::abs(std::remainder(yaw_of_body() - start, 360.0F)) < 1.0F);
    CHECK(std::abs(game::fighter_view{d.f.world, watcher}.pose().head_yaw_degrees) > 15.0F);
    CHECK(game::fighter_view{d.f.world, watcher}.pose().turn_steps == steps);

    look_for(start + 140.0F, 2.0F);
    CHECK(std::abs(std::remainder(yaw_of_body() - (start + 140.0F), 360.0F)) <= tuning.watch_settle_degrees + 0.5F);
    CHECK(game::fighter_view{d.f.world, watcher}.pose().turn_steps >= steps + 2);
}

// см. docs/ENGINE.md#поворот-мозга
TEST_CASE("a brain turns its look no faster than its limit, however the enemy darts about", "[game][brain]") {
    duel d{false};
    d.f.world.system<game::combat_system>().resize(d.f.player, 100000);
    auto& brains        = d.f.world.system<game::brain_system>();
    const auto bowman   = archer_ahead(d, 90.0F);
    const auto skeleton = armed_undead_ahead(d, 50.0F);
    brains.grant(bowman, {.behavior = game::brain_behavior::ranged});
    brains.grant(skeleton);
    const float32 turn = d.f.world.get<game::brain_component>(bowman).get_profile().legs.turn_degrees_per_second;
    d.f.tick();

    const auto yaw_of = [&](ecs::entity fighter) {
        return d.f.world.get<game::control_component>(fighter).get_frame().look_yaw_degrees;
    };
    std::array<float32, 2> last{yaw_of(bowman), yaw_of(skeleton)};
    float32 fastest = 0.0F;
    for (int32 tick = 0; tick < 60 * 10; ++tick) {
        const bool left = (tick / 40) % 2 == 0;
        d.f.mapper().key(keys::A, left);
        d.f.mapper().key(keys::D, !left);
        d.f.tick();
        const std::array<float32, 2> now{yaw_of(bowman), yaw_of(skeleton)};
        for (std::size_t one = 0; one < now.size(); ++one) {
            fastest = std::max(fastest, std::abs(std::remainder(now[one] - last[one], 360.0F)));
        }
        last = now;
    }
    CHECK(fastest > 0.0F);
    CHECK(fastest <= turn * tick_seconds + 0.01F);
}

// см. docs/ENGINE.md#место-лучника
TEST_CASE("an archer with nowhere better to stand holds its ground and shoots", "[game][brain]") {
    duel d{false};
    d.f.world.system<game::combat_system>().resize(d.f.player, 100000);
    const auto bowman = archer_ahead(d, 120.0F);
    d.f.world.system<game::brain_system>().grant(
        bowman, {.behavior = game::brain_behavior::ranged, .ranged = {.keep_min_range = 200.0F, .keep_max_range = 210.0F}}
    );
    const vec3f stood = flat_spot(d, bowman);

    float32 strayed = 0.0F;
    for (int32 tick = 0; tick < 420; ++tick) {
        d.f.tick();
        strayed = std::max(strayed, math::length(flat_spot(d, bowman) - stood));
    }

    REQUIRE(strayed < 12.0F);
    REQUIRE(mind_of(d, bowman).get_shot_count() >= 2);
}

TEST_CASE("an archer pressed by its enemy walks once to a place with room and a clear shot", "[game][brain]") {
    duel d{false};
    d.f.world.system<game::combat_system>().resize(d.f.player, 100000);
    const auto bowman = archer_ahead(d, 120.0F);
    d.f.world.system<game::brain_system>().grant(bowman, {.behavior = game::brain_behavior::ranged});

    int32 turns        = 0;
    float32 last_range = math::length(flat_spot(d, bowman) - flat_spot(d, d.f.player));
    int32 trend        = 0;
    for (int32 tick = 0; tick < 600; ++tick) {
        d.f.tick();
        const float32 range = math::length(flat_spot(d, bowman) - flat_spot(d, d.f.player));
        const int32 now     = range > last_range + 0.2F ? 1 : (range < last_range - 0.2F ? -1 : 0);
        if (now != 0) {
            turns += trend != 0 && now != trend ? 1 : 0;
            trend = now;
        }
        last_range = range;
    }

    REQUIRE(last_range >= 200.0F);
    REQUIRE(turns <= 1);
    REQUIRE(mind_of(d, bowman).get_shot_count() >= 1);
}

// см. docs/ENGINE.md#очередь-на-выстрел
TEST_CASE("archers on one target do not start their draws together", "[game][brain]") {
    duel d{false};
    d.f.world.system<game::combat_system>().resize(d.f.player, 100000);
    std::vector<ecs::entity> bowmen;
    for (const float32 aside : {-60.0F, 0.0F, 60.0F}) {
        auto recipe = game::skeleton_archer_recipe;
        recipe.body = "p_humanoid";
        const auto one = d.f.world.system<game::fighter_system>().spawn(recipe);
        d.f.world.system<ecs::transform_system>().modify(one).set_position(d.spot_ahead(300.0F, aside));
        d.f.world.system<game::body_drive_system>().face(one, d.look() * -1.0F);
        bowmen.push_back(one);
    }
    d.f.run_for(0.4F);
    for (const auto one : bowmen) {
        d.f.world.system<game::brain_system>().grant(one, {.behavior = game::brain_behavior::ranged});
    }

    std::vector<int32> begun(bowmen.size(), -1);
    for (int32 tick = 0; tick < 400; ++tick) {
        d.f.tick();
        for (std::size_t at = 0; at < bowmen.size(); ++at) {
            const bool drawing = game::fighter_view{d.f.world, bowmen[at]}.bow().get_bow_phase() !=
                game::bow_phase::rest;
            if (begun[at] < 0 && drawing) {
                begun[at] = tick;
            }
        }
    }

    std::ranges::sort(begun);
    REQUIRE(begun.front() >= 0);
    REQUIRE(begun[1] - begun[0] >= 30);
    REQUIRE(begun[2] - begun[1] >= 30);
}

// см. docs/ENGINE.md#упреждение
TEST_CASE("an archer's brain aims ahead of a fighter that moves across", "[game][brain]") {
    duel d{false};
    d.f.world.system<game::combat_system>().resize(d.f.player, 100000);
    const auto bowman = archer_ahead(d, 300.0F);
    d.f.world.system<game::brain_system>().grant(
        bowman, {.behavior = game::brain_behavior::ranged, .ranged = {.aim_seconds = 30.0F}}
    );
    const auto its_bow = [&] { return game::fighter_view{d.f.world, bowman}.bow(); };
    d.f.ticks_until([&] { return its_bow().get_bow_phase() == game::bow_phase::holding; }, 400);
    REQUIRE(its_bow().get_bow_phase() == game::bow_phase::holding);
    d.f.run_for(0.2F);

    const auto yaw = [&] { return d.f.world.get<game::control_component>(bowman).get_frame().look_yaw_degrees; };
    const float32 still = yaw();

    const vec3f side{d.look().z, 0.0F, -d.look().x};
    d.f.world.system<ecs::physics_system>().modify(d.f.player).set_velocity(side * 90.0F);
    d.f.tick();
    const float32 led = yaw();

    REQUIRE(std::abs(led - still) > 3.0F);
    REQUIRE(std::abs(led - still) < 25.0F);
}

TEST_CASE("an archer's brain backs away from a fighter that comes close and walks up to one too far", "[game][brain]") {
    duel d{false};
    d.f.world.system<game::combat_system>().resize(d.f.player, 10000);
    const auto pressed = archer_ahead(d, 90.0F);
    d.f.world.system<game::brain_system>().grant(pressed, {.behavior = game::brain_behavior::ranged});
    const float32 from = along_look(d, pressed);
    d.f.run_for(1.5F);
    REQUIRE(along_look(d, pressed) > from + 40.0F);

    duel far{false};
    far.f.world.system<game::combat_system>().resize(far.f.player, 10000);
    const auto distant = archer_ahead(far, 620.0F);
    far.f.world.system<game::brain_system>().grant(distant, {.behavior = game::brain_behavior::ranged});
    far.f.run_for(0.3F);
    REQUIRE(mind_of(far, distant).get_state() == game::brain_state::chasing);
    far.f.ticks_until([&] { return mind_of(far, distant).get_shot_count() >= 1; }, 900);
    REQUIRE(mind_of(far, distant).get_shot_count() >= 1);
    REQUIRE(along_look(far, distant) - along_look(far, far.f.player) < 470.0F);
    REQUIRE(along_look(far, distant) - along_look(far, far.f.player) > 300.0F);
}

TEST_CASE("a skeleton archer cannot loose a half-drawn arrow or use the bow's abilities", "[game][moves]") {
    duel d{false};
    const auto bowman = archer_ahead(d, 300.0F);
    const auto its    = [&] { return game::fighter_view{d.f.world, bowman}; };
    auto& control     = d.f.world.system<game::control_system>();
    auto& shots       = d.f.world.system<game::projectile_system>();
    const uint32 before = shots.get_launched_count();

    game::input_frame held;
    held.held    = game::action_bit(game::input_action::attack);
    held.pressed = held.held;
    control.submit(bowman, held);
    d.f.tick();
    held.pressed = 0;
    for (int32 tick = 0; tick < 25; ++tick) {
        control.submit(bowman, held);
        d.f.tick();
    }
    REQUIRE(its().bow().get_bow_phase() == game::bow_phase::drawing);
    game::input_frame let_go;
    let_go.released = held.held;
    control.submit(bowman, let_go);
    d.f.run_for(1.0F);
    REQUIRE(its().bow().get_arrows_loosed() == 0);
    REQUIRE(its().bow().get_bow_phase() == game::bow_phase::rest);

    order(d, bowman, game::input_action::ability_1);
    order(d, bowman, game::input_action::ability_3);
    d.f.run_for(0.8F);
    REQUIRE(its().bow().get_volley_count() == 0);
    REQUIRE(its().bow().get_backstep_count() == 0);
    REQUIRE(shots.get_launched_count() == before);
}

TEST_CASE("an archer that has begun to draw looses at the enemy before it moves away", "[game][brain]") {
    duel d{false};
    d.f.world.system<game::combat_system>().resize(d.f.player, 10000);
    const auto bowman = archer_ahead(d, 300.0F);
    d.f.world.system<game::brain_system>().grant(bowman, {.behavior = game::brain_behavior::ranged});
    const auto its = [&] { return game::fighter_view{d.f.world, bowman}; };

    d.f.ticks_until([&] { return its().bow().get_bow_phase() == game::bow_phase::drawing; }, 300);
    REQUIRE(its().bow().get_bow_phase() == game::bow_phase::drawing);
    const vec3f stood = flat_spot(d, bowman);
    const vec3f home  = d.f.world.get<ecs::transform_component>(d.f.player).get_position();
    d.f.world.system<ecs::transform_system>().modify(d.f.player).set_position(home + d.look() * 190.0F);

    d.f.ticks_until([&] { return its().bow().get_arrows_loosed() == 1; }, 300);
    REQUIRE(its().bow().get_arrows_loosed() == 1);
    REQUIRE(math::length(flat_spot(d, bowman) - stood) < 3.0F);
    d.f.ticks_until([&] { return d.f.state().vigor().get_health() < 10000; }, 120);
    REQUIRE(d.f.state().vigor().get_health() < 10000);

    d.f.run_for(1.5F);
    REQUIRE(math::length(flat_spot(d, bowman) - stood) > 30.0F);
}

TEST_CASE("an archer that sees its enemy over a low wall finds a place the arrow can fly from", "[game][brain]") {
    duel d{false};
    d.f.world.system<game::combat_system>().resize(d.f.player, 10000);
    const auto bowman = archer_ahead(d, 300.0F);
    wall_ahead(d, 280.0F, voxels::gray[4], 2);
    d.f.world.system<game::brain_system>().grant(bowman, {.behavior = game::brain_behavior::ranged});
    const vec3f stood = flat_spot(d, bowman);

    d.f.run_for(0.8F);
    REQUIRE(mind_of(d, bowman).sees_target());
    REQUIRE(mind_of(d, bowman).seeks_fire_spot());
    REQUIRE(mind_of(d, bowman).get_state() == game::brain_state::chasing);
    REQUIRE(game::fighter_view{d.f.world, bowman}.bow().get_bow_phase() == game::bow_phase::rest);

    d.f.ticks_until([&] { return mind_of(d, bowman).get_shot_count() >= 1; }, 900);
    REQUIRE(mind_of(d, bowman).get_shot_count() >= 1);
    REQUIRE(math::length(flat_spot(d, bowman) - stood) > 15.0F);
    d.f.ticks_until([&] { return d.f.state().vigor().get_health() < 10000; }, 600);
    REQUIRE(d.f.state().vigor().get_health() < 10000);
}

// см. docs/ENGINE.md#убывающее-оглушение
TEST_CASE("each stun that follows another on the same fighter is shorter, until it holds no more", "[game][combat]") {
    duel d{false};
    const auto target  = d.stand_ahead(60.0F);
    auto& reactions    = d.f.world.system<game::humanoid_reaction_system>();
    const auto status    = [&] { return game::fighter_view{d.f.world, target}.status(); };
    const auto effects = [&] { return game::fighter_view{d.f.world, target}.effects(); };
    d.f.run_for(0.3F);

    for (const float32 held : {5.0F, 2.5F, 1.25F}) {
        REQUIRE(reactions.stagger(target, 5.0F));
        REQUIRE(effects().get_seconds_left(game::effect_kind::stun) == Catch::Approx(held));
        d.f.run_for(held + 0.3F);
        REQUIRE(effects().get_seconds_left(game::effect_kind::stun) <= 0.0F);
    }
    const uint32 staggers = status().get_staggers();
    REQUIRE(reactions.stagger(target, 5.0F));
    REQUIRE(status().get_staggers() == staggers + 1);
    REQUIRE(effects().get_seconds_left(game::effect_kind::stun) <= 0.0F);

    d.f.run_for(14.0F);
    REQUIRE(effects().get_stun_tier() > 0);
    d.f.run_for(1.5F);
    REQUIRE(effects().get_stun_tier() == 0);
    REQUIRE(reactions.stagger(target, 5.0F));
    REQUIRE(effects().get_seconds_left(game::effect_kind::stun) == Catch::Approx(5.0F));
}

TEST_CASE("a broken guard and a parried blow stun in full every time", "[game][combat]") {
    duel d{false};
    const auto target  = d.stand_ahead(60.0F);
    auto& reactions    = d.f.world.system<game::humanoid_reaction_system>();
    const auto status    = [&] { return game::fighter_view{d.f.world, target}.status(); };
    const auto effects = [&] { return game::fighter_view{d.f.world, target}.effects(); };
    d.f.run_for(0.3F);

    for (int32 round = 0; round < 3; ++round) {
        REQUIRE(reactions.stagger(target, 1.0F, game::stagger_kind::guard_break));
        REQUIRE(effects().get_seconds_left(game::effect_kind::guard_broken) == Catch::Approx(1.0F));
        d.f.run_for(1.3F);
        REQUIRE(reactions.stagger(target, 0.8F, game::stagger_kind::parried));
        REQUIRE(effects().get_seconds_left(game::effect_kind::parried) == Catch::Approx(0.8F));
        d.f.run_for(1.1F);
    }
    REQUIRE(effects().get_stun_tier() == 0);
    REQUIRE(status().get_stagger_tier() == 0);
}

// см. docs/ENGINE.md#убывающее-сбивание
TEST_CASE("each stagger by a blow that follows another is shorter, and the fourth gives a second of immunity", "[game][combat]") {
    duel d{false};
    const auto target  = d.stand_ahead(60.0F);
    auto& reactions    = d.f.world.system<game::humanoid_reaction_system>();
    const auto status    = [&] { return game::fighter_view{d.f.world, target}.status(); };
    const auto effects = [&] { return game::fighter_view{d.f.world, target}.effects(); };
    d.f.run_for(0.3F);

    const auto locked_seconds = [&] {
        d.f.tick();
        int32 ticks = 0;
        while (status().is_body_locked() && ticks < 120) {
            d.f.tick();
            ++ticks;
        }
        return static_cast<float32>(ticks) * tick_seconds;
    };
    for (const float32 held : {0.32F, 0.16F, 0.08F}) {
        REQUIRE(reactions.stagger(target));
        CHECK(locked_seconds() == Catch::Approx(held).margin(2.0F * tick_seconds));
    }
    REQUIRE(status().get_stagger_tier() == 3);

    const uint32 staggers = status().get_staggers();
    REQUIRE_FALSE(reactions.stagger(target));
    REQUIRE(status().is_stagger_immune());
    REQUIRE(status().get_stagger_tier() == 0);
    d.f.run_for(0.9F);
    REQUIRE_FALSE(reactions.stagger(target, 5.0F));
    REQUIRE(status().get_staggers() == staggers);
    REQUIRE(effects().get_seconds_left(game::effect_kind::stun) <= 0.0F);

    d.f.run_for(0.2F);
    REQUIRE_FALSE(status().is_stagger_immune());
    REQUIRE(reactions.stagger(target));
    REQUIRE(status().get_stagger_tier() == 1);
}

TEST_CASE("a fighter left unstaggered for five seconds is staggered in full again", "[game][combat]") {
    duel d{false};
    const auto target = d.stand_ahead(60.0F);
    auto& reactions   = d.f.world.system<game::humanoid_reaction_system>();
    const auto status   = [&] { return game::fighter_view{d.f.world, target}.status(); };
    d.f.run_for(0.3F);

    REQUIRE(reactions.stagger(target));
    d.f.run_for(0.5F);
    REQUIRE(reactions.stagger(target));
    d.f.run_for(4.8F);
    REQUIRE(status().get_stagger_tier() == 2);
    d.f.run_for(0.3F);
    REQUIRE(status().get_stagger_tier() == 0);
}

TEST_CASE("a blow on a fighter immune to staggers makes it flinch, and its swing goes on", "[game][combat]") {
    duel d;
    without_luck(d);
    const auto skeleton = armed_undead_ahead(d, 18.0F);
    auto& reactions     = d.f.world.system<game::humanoid_reaction_system>();
    const auto its      = [&] { return game::fighter_view{d.f.world, skeleton}; };
    d.f.run_for(0.3F);

    for (int32 blow = 0; blow < 3; ++blow) {
        REQUIRE(reactions.stagger(skeleton));
    }
    REQUIRE_FALSE(reactions.stagger(skeleton));
    d.f.run_for(0.2F);
    order(d, skeleton, game::input_action::attack);
    d.f.ticks_until([&] { return its().sword().is_swinging(); });
    REQUIRE(its().sword().is_swinging());
    REQUIRE(its().status().is_stagger_immune());

    const uint32 flinches = its().status().get_flinches();
    const auto outcome    = d.f.world.system<game::combat_system>().land(
        {.attacker = d.f.player, .target = skeleton}
    );
    REQUIRE(outcome.result == game::blow_result::hurt);
    d.f.tick();
    REQUIRE(its().status().get_flinches() == flinches + 1);
    REQUIRE_FALSE(its().status().is_struck());
    REQUIRE(its().sword().is_swinging());
}

TEST_CASE("two fighters striking a skeleton by turns cannot keep it from striking back", "[game][combat]") {
    const auto strikes_back = [](float32 memory_seconds) {
        duel d;
        d.f.world.system<game::humanoid_reaction_system>().tuning().stagger_memory_seconds = memory_seconds;
        auto& combat = d.f.world.system<game::combat_system>();
        combat.resize(d.f.player, 10000);
        const auto skeleton = armed_undead_ahead(d, 30.0F);
        combat.resize(skeleton, 10000);
        const auto ally = d.stand_ahead(10.0F, 30.0F);
        combat.resize(ally, 10000);
        d.f.world.system<game::brain_system>().grant(skeleton);
        d.f.run_for(0.3F);

        const auto hurt = [&](ecs::entity fighter) {
            return game::fighter_view{d.f.world, fighter}.vigor().get_health() < 10000;
        };
        for (int32 tick = 0; tick < 10 * 60; ++tick) {
            if (tick % 9 == 0) {
                const auto striker = tick % 18 == 0 ? d.f.player : ally;
                static_cast<void>(combat.land({.attacker = striker, .target = skeleton}));
            }
            d.f.tick();
            if (hurt(d.f.player) || hurt(ally)) {
                return true;
            }
        }
        return false;
    };
    REQUIRE_FALSE(strikes_back(0.0F));
    REQUIRE(strikes_back(5.0F));
}

// см. docs/optimization.md#цена-толпы-с-мозгами
TEST_CASE("the cost of a crowd of fighters with brains", "[.brain_measure]") {
    enum class setup { bodies, open_field, out_of_reach };
    struct named_setup {
        setup kind;
        std::string_view name;
    };
    constexpr std::array<named_setup, 3> setups{
        named_setup{setup::bodies, "bodies only"},
        named_setup{setup::open_field, "brains, open field"},
        named_setup{setup::out_of_reach, "brains, target out of reach"},
    };

    for (const auto& chosen : setups) {
        for (const int32 count : {10, 25, 50}) {
            duel d;
            d.f.world.system<game::combat_system>().resize(d.f.player, 1000000);
            if (chosen.kind == setup::out_of_reach) {
                const stair_site site{d};
                static_cast<void>(site.grid->fill_voxels(
                    {site.feet.x - 1, site.feet.y, site.feet.z - 1},
                    {site.feet.x + 1, site.feet.y + 5, site.feet.z + 1}, voxels::gray[8]
                ));
                d.f.world.system<ecs::transform_system>().modify(d.f.player).set_position(
                    site.point(0, 6, 0) + vec3f{0.0F, 2.0F, 0.0F}
                );
            }

            std::vector<ecs::entity> pack;
            for (int32 index = 0; index < count; ++index) {
                auto recipe = game::skeleton_recipe;
                recipe.body = "p_humanoid";
                const auto one = d.f.world.system<game::fighter_system>().spawn(recipe);
                const float32 ahead = 150.0F + (30.0F * static_cast<float32>(index / 10));
                const float32 aside = -135.0F + (30.0F * static_cast<float32>(index % 10));
                d.f.world.system<ecs::transform_system>().modify(one).set_position(d.spot_ahead(ahead, aside));
                d.f.world.system<game::body_drive_system>().face(one, 
                    d.look() * -1.0F
                );
                pack.push_back(one);
            }
            d.f.run_for(0.5F);
            if (chosen.kind != setup::bodies) {
                for (const auto one : pack) {
                    d.f.world.system<game::brain_system>().grant(one);
                }
            }
            d.f.run_for(1.0F);

            constexpr int32 ticks = 400;
            std::map<std::string, float64> by_system;
            float64 whole = 0.0;
            float64 worst = 0.0;
            float64 physics = 0.0;
            float64 worst_brain = 0.0;
            for (int32 tick = 0; tick < ticks; ++tick) {
                const auto before = std::chrono::steady_clock::now();
                d.f.world.step();
                const float64 took = std::chrono::duration<float64, std::milli>(
                    std::chrono::steady_clock::now() - before
                ).count();
                d.f.world.clear_changed();
                whole += took;
                worst = std::max(worst, took);
                physics += d.f.world.system<ecs::physics_system>().get_stats().step_ms;
                for (const auto& timing : d.f.world.get_extension_timings()) {
                    by_system[std::string{timing.name}] += timing.ms;
                    if (timing.name == "brain") {
                        worst_brain = std::max(worst_brain, static_cast<float64>(timing.ms));
                    }
                }
            }
            std::println(
                "{:28} {:3} fighters: tick {:.3f} ms avg, {:.3f} ms worst; physics {:.3f}; brain {:.3f}; "
                "humanoid {:.3f}; strike {:.3f}; combat {:.3f}; last path nodes {}; brain worst {:.3f}",
                chosen.name, count, whole / ticks, worst, physics / ticks, by_system["brain"] / ticks,
                by_system["humanoid"] / ticks, by_system["strike"] / ticks, by_system["combat"] / ticks,
                d.f.world.system<game::brain_system>().paths().get_last_expanded(), worst_brain
            );
        }
    }
    SUCCEED();
}
