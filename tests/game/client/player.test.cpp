#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.gfx.window;
import vw.world.content;
import vw.world;
import vw.game;
import vw.game.client;
import vw.gfx;

using namespace vw;
using keyboard::keys;

namespace {

struct game_world {
    ecs::world world;
    vw::content::vox_parser_plain parser;
    vw::content::model_library library{
        world.resource<vw::content::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{parser, library};

    game_world() {
        assets.load_prefab("p_humanoid", vw::content::asset_ref{"prefabs/p_humanoid.vox"});
        assets.load_prefab("p_undead", vw::content::asset_ref{"prefabs/p_undead.vox"});
        assets.load_prefab("p_sword", vw::content::asset_ref{"prefabs/p_sword.vox"});
        assets.load_prefab("p_shield", vw::content::asset_ref{"prefabs/p_shield.vox"});
        gfx::install_presentation(world);
        client::install_systems(world, assets);
    }

    [[nodiscard]] auto spawn_controlled() -> ecs::entity {
        const auto player = world.system<game::fighter_system>().spawn();
        world.system<client::local_control_system>().control_locally(player);
        return player;
    }

    [[nodiscard]] auto mapper() -> client::input_mapper& {
        return world.system<client::local_control_system>().mapper();
    }
};

}  // namespace

TEST_CASE(
    "a spawned player is a controllable character without a weapon", "[game][player]"
) {
    game_world g;
    const auto player = g.world.system<game::fighter_system>().spawn();

    REQUIRE(g.world.has<game::humanoid_rig_component>(player));
    REQUIRE(g.world.has<ecs::walker_gait_component>(player));
    REQUIRE(g.world.has<ecs::animation_fsm_component>(player));
    REQUIRE(g.world.get<ecs::animation_fsm_component>(player).machine_count() > 0);
    const auto pose = game::fighter_view{g.world, player}.rig().get_pose();
    REQUIRE(g.world.get<ecs::hierarchy_component>(player).children.size() == 1);
    REQUIRE(g.world.get<ecs::hierarchy_component>(pose).children.size() == 6);
    REQUIRE_FALSE(game::fighter_view{g.world, player}.hands().has_weapon());
}

TEST_CASE(
    "the local player takes the controls and puts its camera behind the body", "[game][player]"
) {
    game_world g;
    const auto body = g.world.system<game::fighter_system>().spawn();
    g.world.edit<ecs::transform_component>(body).set_position({0.0F, 0.0F, 0.0F});
    client::local_player session{g.world, body, {.arm_length = 40.0F, .arm_length_max = 100.0F}};
    REQUIRE(session.body() == body);
    REQUIRE(g.world.has<ecs::world_view_component>(body));
    REQUIRE(session.is_placed());

    g.world.step();
    session.update(ecs::world::tick_seconds);
    const auto& pose = session.camera().get_pose();
    CHECK(std::hypot(pose.position.x, pose.position.z) > 20.0F);
    CHECK(session.shown_pose().position.z == Catch::Approx(pose.position.z));
}

TEST_CASE(
    "a second fighter obeys frames written from outside, not the keyboard", "[game][fighter]"
) {
    game_world g;
    const auto player   = g.spawn_controlled();
    const auto skeleton = g.world.system<game::fighter_system>().spawn(game::skeleton_recipe);
    const game::fighter_view puppet{g.world, skeleton};
    REQUIRE(puppet.hands().has_weapon());
    REQUIRE(puppet.hands().has_shield());
    REQUIRE_FALSE(g.world.has<game::dodge_component>(skeleton));

    const auto step = [&] {
        g.world.step();
        g.world.clear_changed();
    };

    g.mapper().button(mouse::buttons::LEFT, true);
    step();
    g.mapper().button(mouse::buttons::LEFT, false);
    step();
    REQUIRE(puppet.sword().swing_count == 0);
    REQUIRE(game::fighter_view{g.world, player}.sword().swing_count == 0);

    client::input_frame strike;
    strike.pressed = client::action_bit(game::command_action::attack);
    strike.held    = strike.pressed;
    g.world.system<client::local_control_system>().submit(skeleton, strike);
    g.world.system<client::local_control_system>().submit(skeleton, client::input_frame{});
    step();
    REQUIRE(puppet.sword().swing_count == 1);
    REQUIRE(puppet.sword().is_swinging());

    client::input_frame guard;
    guard.held = client::action_bit(game::command_action::block);
    for (int32 tick = 0; tick < 120; ++tick) {
        g.world.system<client::local_control_system>().submit(skeleton, guard);
        step();
    }
    REQUIRE(puppet.shield().guarding);
}

TEST_CASE(
    "the player walks where the look points", "[game][player]"
) {
    game_world g;
    const auto player = g.spawn_controlled();

    const auto run_for = [&](float32 seconds) {
        for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += 0.016F) {
            g.world.step();
        }
    };

    g.mapper().key(keys::W, true);
    g.world.step();

    const float32 speed = g.world.system<game::body_drive_system>().tuning().run_speed;
    auto wish           = g.world.get<ecs::movement_intent_component>(player).wish_velocity;
    REQUIRE(-wish.z > 0.0F);
    REQUIRE(-wish.z < speed * 0.5F);

    run_for(0.6F);
    wish = g.world.get<ecs::movement_intent_component>(player).wish_velocity;

    REQUIRE(wish.z == Catch::Approx(-speed));
    REQUIRE(wish.x == Catch::Approx(0.0F).margin(1.0e-3F));

    g.mapper().key(keys::W, false);
    g.mapper().key(keys::D, true);
    run_for(0.6F);

    wish = g.world.get<ecs::movement_intent_component>(player).wish_velocity;
    REQUIRE(wish.x == Catch::Approx(-speed));
    REQUIRE(wish.z == Catch::Approx(0.0F).margin(1.0e-3F));
}

TEST_CASE(
    "the body leans the way the player gathers speed", "[game][player]"
) {
    game_world g;
    const auto player = g.spawn_controlled();
    const game::fighter_view state{g.world, player};

    const auto run_for = [&](float32 seconds) {
        for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += 0.016F) {
            g.world.step();
        }
    };
    const auto pose_up = [&] {
        const quat root = g.world.get<ecs::transform_component>(player).get_rotation();
        const quat pose =
            g.world.get<ecs::transform_component>(state.rig().get_pose()).get_rotation();
        return math::rotation_matrix(root * pose) * vec3f{0.0F, 1.0F, 0.0F};
    };
    const auto facing = [&] {
        return math::rotation_matrix(g.world.get<ecs::transform_component>(player).get_rotation()) *
            vec3f{0.0F, 0.0F, 1.0F};
    };

    g.mapper().key(keys::W, true);
    run_for(1.0F);
    g.mapper().key(keys::W, false);
    run_for(1.0F);

    g.mapper().key(keys::W, true);
    run_for(0.1F);
    REQUIRE(state.pose().lean_forward_degrees > 1.0F);
    REQUIRE(state.pose().lean_right_degrees == Catch::Approx(0.0F).margin(0.1F));
    REQUIRE(math::dot(pose_up(), facing()) > 0.01F);

    run_for(1.0F);
    REQUIRE(state.pose().lean_forward_degrees == Catch::Approx(0.0F).margin(0.1F));

    g.mapper().key(keys::W, false);
    run_for(0.1F);
    REQUIRE(state.pose().lean_forward_degrees < -1.0F);
    REQUIRE(math::dot(pose_up(), facing()) < -0.01F);

    run_for(1.0F);
    g.mapper().key(keys::W, true);
    run_for(1.0F);
    g.mapper().key(keys::W, false);
    g.mapper().key(keys::D, true);
    run_for(0.05F);
    REQUIRE(state.pose().lean_right_degrees > 1.0F);
    const auto wish = g.world.get<ecs::movement_intent_component>(player).wish_velocity;
    REQUIRE(wish.x < 0.0F);
    REQUIRE(pose_up().x < -0.01F);
}

TEST_CASE(
    "a standing attack strikes where the camera looks, not where the body faces", "[game][player]"
) {
    game_world g;
    const auto player = g.spawn_controlled();
    const game::fighter_view state{g.world, player};

    const auto run_for = [&](float32 seconds) {
        for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += 0.016F) {
            g.world.step();
        }
    };

    g.world.system<game::fighter_system>().arm(player, game::loadout::melee);
    g.mapper().key(keys::W, true);
    run_for(1.0F);
    g.mapper().key(keys::W, false);
    run_for(1.0F);
    REQUIRE(state.hands().has_weapon());

    g.mapper().cursor_at(0.0, 0.0);
    g.world.step();
    g.mapper().cursor_at(900.0, 0.0);
    g.world.step();
    g.mapper().button(mouse::buttons::LEFT, true);
    g.world.step();
    g.mapper().button(mouse::buttons::LEFT, false);

    REQUIRE(state.sword().is_swinging());
    const vec3f look = g.world.get<game::control_component>(player).frame.look_forward_flat();
    REQUIRE(std::abs(look.z) < 0.9F);
    REQUIRE(state.sword().attack_facing.x == Catch::Approx(look.x).margin(1.0e-3F));
    REQUIRE(state.sword().attack_facing.z == Catch::Approx(look.z).margin(1.0e-3F));

    run_for(0.8F);
    REQUIRE_FALSE(state.sword().is_swinging());
    const auto rotation    = g.world.get<ecs::transform_component>(player).get_rotation();
    const auto facing_look = math::quat_look_y(look);
    REQUIRE(std::abs(math::dot(rotation, facing_look)) == Catch::Approx(1.0F).margin(1.0e-3F));
}

TEST_CASE(
    "an attack while moving strikes where the camera looks and steps there", "[game][player]"
) {
    game_world g;
    const auto player = g.spawn_controlled();
    const game::fighter_view state{g.world, player};
    const game::fighter_tuning tuning{g.world};

    const auto run_for = [&](float32 seconds) {
        for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += 0.016F) {
            g.world.step();
        }
    };

    g.world.system<game::fighter_system>().arm(player, game::loadout::melee);
    g.world.step();
    run_for(0.5F);

    g.mapper().key(keys::D, true);
    g.mapper().button(mouse::buttons::LEFT, true);

    float32 travelled_x = 0.0F;
    float32 travelled_z = 0.0F;
    int32 frames        = 0;
    int32 hit_frames    = 0;
    do {
        g.world.step();
        g.mapper().button(mouse::buttons::LEFT, false);
        const auto wish = g.world.get<ecs::movement_intent_component>(player).wish_velocity;
        travelled_x += wish.x * 0.016F;
        travelled_z += wish.z * 0.016F;
        hit_frames += state.sword().is_hitting() ? 1 : 0;
        ++frames;
    } while (state.sword().is_swinging() && frames < 100);

    const auto clip = vw::content::voxa_deserializer{}.deserialize(
        std::filesystem::path{VW_ASSET_DIR} / "animations" / "a_humanoid_attack_1.voxa"
    );
    REQUIRE(clip.has_value());
    const auto& events = (*clip)->get_events();
    const auto unlock =
        std::ranges::find(events, "control.unlock", &vw::content::animation_event::name);
    REQUIRE(unlock != events.end());
    const float32 swing_seconds = unlock->time / tuning.sword().attack_playback_rate;

    REQUIRE(state.sword().attack_facing.x == Catch::Approx(0.0F).margin(1.0e-3F));
    REQUIRE(state.sword().attack_facing.z == Catch::Approx(-1.0F));
    REQUIRE(static_cast<float32>(frames) * 0.016F == Catch::Approx(swing_seconds).margin(0.04F));
    REQUIRE(hit_frames > 0);
    REQUIRE_FALSE(state.sword().is_hitting());
    REQUIRE(-travelled_z == Catch::Approx(tuning.sword().lunge_distance).margin(1.5F));
    REQUIRE(travelled_x == Catch::Approx(0.0F).margin(0.5F));

    const auto rotation = g.world.get<ecs::transform_component>(player).get_rotation();
    REQUIRE(
        std::abs(math::dot(rotation, math::quat_look_y({0.0F, 0.0F, -1.0F}))) ==
        Catch::Approx(1.0F).margin(0.01F)
    );

    run_for(0.6F);
    const auto wish = g.world.get<ecs::movement_intent_component>(player).wish_velocity;
    REQUIRE(-wish.x > 0.0F);
}

namespace {

struct swordsman {
    game_world g;
    ecs::entity player = g.spawn_controlled();
    const game::fighter_view state{g.world, player};

    swordsman() {
        g.world.system<game::fighter_system>().arm(player, game::loadout::melee);
        tick();
        tick();
    }

    auto tick() -> void {
        g.world.step();
    }

    auto ticks(
        int32 count
    ) -> void {
        for (int32 tick_index = 0; tick_index < count; ++tick_index) {
            tick();
        }
    }

    auto click() -> void {
        g.mapper().button(mouse::buttons::LEFT, true);
        tick();
        g.mapper().button(mouse::buttons::LEFT, false);
    }

    [[nodiscard]] auto ticks_until(
        const std::function<bool()>& done
    ) -> int32 {
        int32 count = 0;
        while (!done() && count < 200) {
            tick();
            ++count;
        }
        return count;
    }
};

}  // namespace

TEST_CASE(
    "the head turns toward the look within its reach", "[game][player]"
) {
    game_world g;
    const auto player = g.spawn_controlled();
    const game::fighter_view state{g.world, player};
    const float32 reach = game::fighter_tuning{g.world}.pose().head_turn_degrees;

    g.mapper().cursor_at(0.0, 0.0);
    g.world.step();
    REQUIRE(state.pose().head_yaw_degrees == 0.0F);

    g.mapper().cursor_at(1500.0, 0.0);
    for (int32 tick = 0; tick < 60; ++tick) {
        g.world.step();
    }
    REQUIRE(state.pose().head_yaw_degrees == Catch::Approx(-30.0F).margin(0.5F));
    const auto& adjustment = g.world.get<ecs::pose_adjustment_component>(state.rig().get_head());
    REQUIRE(adjustment.rotation.y == Catch::Approx(std::sin(math::radians(-15.0F))).margin(0.01F));

    g.mapper().cursor_at(1100.0, 0.0);
    for (int32 tick = 0; tick < 60; ++tick) {
        g.world.step();
    }
    REQUIRE(state.pose().head_yaw_degrees == Catch::Approx(-reach).margin(0.5F));

    g.mapper().cursor_at(1800.0 + 1500.0, 0.0);
    for (int32 tick = 0; tick < 60; ++tick) {
        g.world.step();
    }
    REQUIRE(state.pose().head_yaw_degrees == Catch::Approx(0.0F).margin(0.5F));
}

TEST_CASE(
    "a strike pressed early in a swing is dropped", "[game][player]"
) {
    swordsman s;
    game::fighter_tuning{s.g.world}.drive().input_buffer_seconds = 0.05F;

    s.click();
    s.ticks(2);
    s.click();
    s.ticks(60);

    REQUIRE(s.state.sword().swing_count == 1);
    REQUIRE_FALSE(s.state.sword().is_swinging());
}

TEST_CASE(
    "a strike in the cancel window cuts the swing short and keeps to the camera", "[game][player]"
) {
    swordsman s;

    s.click();
    REQUIRE(s.state.sword().swing_count == 1);
    REQUIRE(s.state.sword().attack_facing.z == Catch::Approx(-1.0F));

    static_cast<void>(s.ticks_until([&] {
        return s.state.sword().can_cancel() || !s.state.sword().is_swinging();
    }));
    REQUIRE(s.state.sword().can_cancel());
    REQUIRE(s.state.sword().is_swinging());

    s.g.mapper().key(keys::D, true);
    s.click();

    REQUIRE(s.state.sword().swing_count == 2);
    REQUIRE(s.state.sword().is_swinging());
    REQUIRE_FALSE(s.state.sword().can_cancel());
    REQUIRE(s.state.sword().attack_facing.z == Catch::Approx(-1.0F));
}

TEST_CASE(
    "a strike pressed just before the cancel window opens is taken when it opens", "[game][player]"
) {
    swordsman s;

    s.click();
    const int32 to_cancel = s.ticks_until([&] { return s.state.sword().can_cancel(); });
    const int32 to_unlock = s.ticks_until([&] { return !s.state.sword().is_swinging(); });
    REQUIRE(to_cancel > 4);
    REQUIRE(to_unlock > 0);
    s.ticks(40);

    s.click();
    s.ticks(to_cancel - 4);
    s.click();
    const int32 waited = s.ticks_until([&] { return s.state.sword().swing_count == 3; });

    REQUIRE(s.state.sword().swing_count == 3);
    REQUIRE(waited < 3 + to_unlock);
    REQUIRE(s.state.sword().is_swinging());
}

TEST_CASE(
    "strikes taken in the cancel window run the chain of three and start over", "[game][player]"
) {
    swordsman s;
    const auto& fsm         = s.g.world.get<ecs::animation_fsm_component>(s.player);
    const auto action_state = [&] { return fsm.machines[1].get_current_state(); };

    for (const uint32 step : {1U, 2U, 3U, 1U}) {
        s.click();
        s.tick();
        REQUIRE(s.state.sword().chain_step == step);
        REQUIRE(action_state() == std::format("attack_{}", step));
        static_cast<void>(s.ticks_until([&] {
            return s.state.sword().can_cancel() || !s.state.sword().is_swinging();
        }));
        REQUIRE(s.state.sword().can_cancel());
    }
}

TEST_CASE(
    "the sword hand flows from strike to strike without a jump", "[game][player]"
) {
    swordsman s;
    ecs::entity hand = ecs::invalid_entity;
    s.g.world.for_each<ecs::animation_target_component>(
        [&](ecs::entity ent, const ecs::animation_target_component& target) {
            if (target.name == "hand_right") {
                hand = ent;
            }
        }
    );
    REQUIRE(hand.is_valid());

    const auto hand_position = [&] {
        return s.g.world.get<ecs::transform_component>(hand).get_position();
    };

    vec3f last               = hand_position();
    uint32 last_step         = s.state.sword().chain_step;
    int32 ticks_since_switch = 100;
    uint32 switches          = 0;
    float32 longest_seam_hop = 0.0F;
    for (int32 tick_index = 0; tick_index < 90; ++tick_index) {
        s.g.mapper().button(mouse::buttons::LEFT, tick_index % 6 == 0);
        s.tick();
        const vec3f now = hand_position();
        if (s.state.sword().chain_step != last_step && last_step != 0) {
            ticks_since_switch = 0;
            ++switches;
        }
        if (ticks_since_switch < 5) {
            longest_seam_hop = std::max(longest_seam_hop, math::length(now - last));
        }
        ++ticks_since_switch;
        last_step = s.state.sword().chain_step;
        last      = now;
    }

    REQUIRE(switches == 2);
    REQUIRE(longest_seam_hop < 3.0F);
}

TEST_CASE(
    "a strike long after the last one starts the chain anew", "[game][player]"
) {
    swordsman s;
    const game::fighter_tuning tuning{s.g.world};

    s.click();
    static_cast<void>(s.ticks_until([&] { return !s.state.sword().is_swinging(); }));
    s.click();
    REQUIRE(s.state.sword().chain_step == 2);

    static_cast<void>(s.ticks_until([&] { return !s.state.sword().is_swinging(); }));
    s.ticks(static_cast<int32>(tuning.sword().chain_reset_seconds / 0.016F) + 2);
    s.click();
    REQUIRE(s.state.sword().chain_step == 1);
}

TEST_CASE(
    "the thrust that ends the chain steps further than the slashes", "[game][player]"
) {
    swordsman s;
    const game::fighter_tuning tuning{s.g.world};
    const auto step_length = [&] {
        float32 travelled = 0.0F;
        do {
            s.tick();
            const auto wish = s.g.world.get<ecs::movement_intent_component>(s.player).wish_velocity;
            travelled += std::sqrt(wish.x * wish.x + wish.z * wish.z) * 0.016F;
        } while (!s.state.sword().can_cancel() && s.state.sword().is_swinging());
        return travelled;
    };

    s.click();
    REQUIRE(step_length() == Catch::Approx(tuning.sword().lunge_distance).margin(1.5F));
    s.click();
    REQUIRE(step_length() == Catch::Approx(tuning.sword().lunge_distance).margin(1.5F));
    s.click();
    REQUIRE(s.state.sword().chain_step == 3);
    REQUIRE(step_length() == Catch::Approx(tuning.sword().finisher_lunge_distance).margin(2.0F));
}

TEST_CASE(
    "a pinned parameter drives the machines against the game", "[game][player]"
) {
    game_world g;
    const auto player = g.spawn_controlled();
    const auto& fsm   = g.world.get<ecs::animation_fsm_component>(player);
    auto& machines    = g.world.system<ecs::animation_fsm_system>();

    const auto declared = fsm.declared;
    const auto attack   = std::ranges::find(declared, "attack", &vw::content::voxf_param::name);
    REQUIRE(attack != declared.end());
    REQUIRE(attack->type == vw::content::voxf_param_type::trigger);

    g.world.edit<ecs::animation_fsm_component>(player).pin_parameter("air_state", 0.0F);
    g.world.step();
    REQUIRE(fsm.board.get("air_state") == 0.0F);
    REQUIRE(fsm.machines[0].get_current_state() == "idle");

    g.world.edit<ecs::animation_fsm_component>(player).pin_parameter("speed", 50.0F);
    REQUIRE(fsm.is_pinned("speed"));
    g.world.step();
    g.world.step();
    REQUIRE(fsm.board.get("speed") == 50.0F);
    REQUIRE(fsm.machines[0].get_current_state() == "run");

    g.world.edit<ecs::animation_fsm_component>(player).unpin_parameter("speed");
    REQUIRE_FALSE(fsm.is_pinned("speed"));
    g.world.step();
    g.world.step();
    REQUIRE(fsm.board.get("speed") == 0.0F);
    REQUIRE(fsm.machines[0].get_current_state() == "idle");

    g.world.edit<ecs::animation_fsm_component>(player).unpin_all_parameters();
    g.world.step();
    REQUIRE(fsm.board.get("air_state") == 2.0F);
    g.world.step();
    REQUIRE(fsm.machines[0].get_current_state() == "fall");
}

TEST_CASE(
    "the machines read the move in the body's own frame", "[game][player]"
) {
    game_world g;
    const auto player = g.spawn_controlled();
    const auto& board = g.world.get<ecs::animation_fsm_component>(player).board;

    g.world.step();
    REQUIRE(board.get("dir_x") == 0.0F);
    REQUIRE(board.get("dir_z") == 0.0F);

    g.mapper().key(keys::W, true);
    g.world.step();
    REQUIRE(board.get("dir_z") < -0.9F);

    for (int32 tick_index = 0; tick_index < 90; ++tick_index) {
        g.world.step();
    }
    REQUIRE(board.get("dir_z") == Catch::Approx(1.0F).margin(1.0e-3F));
    REQUIRE(board.get("dir_x") == Catch::Approx(0.0F).margin(1.0e-3F));
}

TEST_CASE(
    "a player still waiting for the ground ignores input", "[game][player]"
) {
    game_world g;
    const auto player = g.spawn_controlled();
    g.world.system<game::surface_placement_system>().place(player, {0.0F, 0.0F});

    g.mapper().key(keys::W, true);
    g.world.step();

    const auto wish = g.world.get<ecs::movement_intent_component>(player).wish_velocity;
    REQUIRE(wish.x == 0.0F);
    REQUIRE(wish.z == 0.0F);
}

TEST_CASE(
    "a drive order of a higher rank wins the tick, and a claim keeps others out", "[game][body]"
) {
    game::body_orders_component orders;
    orders.offer_drive({.move_input = {1.0F, 0.0F, 0.0F}, .rank = game::drive_rank::dodge});
    orders.offer_drive({.move_input = {0.0F, 0.0F, 1.0F}, .rank = game::drive_rank::swing});
    REQUIRE(orders.drive.has_value());
    CHECK(orders.drive->move_input.x == 1.0F);
    orders.offer_drive({.move_input = {0.0F, 0.0F, -1.0F}, .rank = game::drive_rank::dodge});
    CHECK(orders.drive->move_input.z == -1.0F);

    orders.claim("sword", true);
    CHECK_FALSE(orders.held_by_other("sword"));
    CHECK(orders.held_by_other("shield"));
    orders.claim("shield", true);
    CHECK(orders.action_claim == "sword");
    orders.claim("shield", false);
    CHECK(orders.action_claim == "sword");
    orders.claim("sword", false);
    CHECK_FALSE(orders.held_by_other("shield"));
}

TEST_CASE(
    "the orders are cleared every tick, a frozen body too, but a claim stays", "[game][body]"
) {
    game_world g;
    const auto fighter = g.world.system<game::fighter_system>().spawn();
    g.world.step();
    g.world.system<game::humanoid_reaction_system>().freeze(fighter, 1.0F);
    g.world.step();
    g.world.step();
    REQUIRE(g.world.get<game::body_status_component>(fighter).frozen);

    auto& orders  = g.world.edit<game::body_orders_component>(fighter);
    orders.stance = true;
    orders.lift   = 3.0F;
    orders.claim("sword", true);
    g.world.step();
    const auto& after = g.world.get<game::body_orders_component>(fighter);
    CHECK_FALSE(after.stance);
    CHECK(after.lift == 0.0F);
    CHECK(after.action_claim == "sword");
}

namespace {

auto degrees_left(
    const quat& now, const vec3f& facing
) -> float32 {
    const float32 alignment =
        math::clamp(std::abs(math::dot(now, math::quat_look_y(facing))), 0.0F, 1.0F);
    return math::degrees(2.0F * std::acos(alignment));
}

auto turned_after(
    quat now, const vec3f& facing, float32 rate, int32 ticks
) -> quat {
    for (int32 tick = 0; tick < ticks; ++tick) {
        now = game::turned_toward(now, facing, rate, 1.0F / 60.0F);
    }
    return now;
}

}  // namespace

TEST_CASE(
    "a walker gathers speed over its speed-up time and sheds it over its slow-down", "[game][body]"
) {
    const vec3f top{0.0F, 0.0F, 100.0F};
    const float32 dt = 1.0F / 60.0F;
    vec3f now{0.0F, 0.0F, 0.0F};
    now = game::approach_planar(now, top, 100.0F, 0.1F, 0.15F, dt);
    CHECK(math::length(now) == Catch::Approx(100.0F / 6.0F));
    for (int32 tick = 0; tick < 5; ++tick) {
        now = game::approach_planar(now, top, 100.0F, 0.1F, 0.15F, dt);
    }
    CHECK(math::length(now) == Catch::Approx(100.0F));
    CHECK(game::approach_planar(now, top, 100.0F, 0.1F, 0.15F, dt) == top);

    for (int32 tick = 0; tick < 3; ++tick) {
        now = game::approach_planar(now, {}, 100.0F, 0.1F, 0.15F, dt);
    }
    CHECK(math::length(now) == Catch::Approx(100.0F * 2.0F / 3.0F));
    for (int32 tick = 0; tick < 7; ++tick) {
        now = game::approach_planar(now, {}, 100.0F, 0.1F, 0.15F, dt);
    }
    CHECK(math::length(now) == 0.0F);
    CHECK(game::approach_planar(now, top, 100.0F, 0.0F, 0.15F, dt) == top);
}

TEST_CASE(
    "a walker turns to its facing at a constant rate and not past it", "[game][body]"
) {
    const quat ahead = math::quat_look_y({0.0F, 0.0F, 1.0F});
    const vec3f right{1.0F, 0.0F, 0.0F};
    CHECK(
        degrees_left(turned_after(ahead, right, 600.0F, 3), right) ==
        Catch::Approx(60.0F).margin(0.1F)
    );
    CHECK(
        degrees_left(turned_after(ahead, right, 600.0F, 9), right) ==
        Catch::Approx(0.0F).margin(0.1F)
    );

    const vec3f aside{1.0F, 0.0F, 1.0F};
    const quat there = turned_after(ahead, aside, 900.0F, 60);
    CHECK(degrees_left(there, aside) == Catch::Approx(0.0F).margin(0.1F));
    CHECK(
        degrees_left(game::turned_toward(there, aside, 900.0F, 1.0F / 60.0F), aside) ==
        Catch::Approx(0.0F).margin(0.1F)
    );

    const vec3f behind{0.0F, 0.0F, -1.0F};
    CHECK(
        degrees_left(turned_after(ahead, behind, 900.0F, 6), behind) ==
        Catch::Approx(90.0F).margin(0.5F)
    );
    CHECK(game::turned_toward(ahead, {}, 900.0F, 1.0F) == ahead);
}

TEST_CASE(
    "load_content loads every prefab the game and its items name", "[game][content]"
) {
    game_world g;
    const auto items = game::item_catalog::load(std::string{VW_ASSET_DIR} + "/data/items.json");
    REQUIRE(items.has_value());
    client::load_content(g.assets, *items);

    for (const std::string_view name : {
             game::humanoid_prefab,
             game::skeleton_recipe.body,
             game::arrow_prefab,
             game::ground_item_tuning{}.fallback_prefab,
             game::held_prefab(game::item_kind::bow),
         }) {
        INFO(name);
        CHECK(g.assets.get_prefab(name) != nullptr);
    }
    for (const game::item_template& kind : items->kinds()) {
        for (const std::string& name : kind.looks.prefabs) {
            INFO(kind.id << " " << name);
            CHECK(g.assets.get_prefab(name) != nullptr);
        }
    }
}

TEST_CASE(
    "the debug shapes show at least every hurtbox of a fighter", "[game][debug]"
) {
    game_world g;
    static_cast<void>(g.world.system<game::fighter_system>().spawn());
    g.world.step();

    std::vector<client::debug_shape> shapes;
    client::collect_debug_shapes(g.world, shapes);
    std::size_t boxes = 0;
    g.world.for_each<game::hurtbox_component>(
        [&](ecs::entity part, const game::hurtbox_component&) {
            std::vector<physics::oriented_box> one;
            game::hurtbox_boxes(g.world, part, one);
            boxes += one.size();
        }
    );
    CHECK(boxes > 0);
    CHECK(shapes.size() >= boxes);
    CHECK(std::ranges::all_of(shapes, [](const client::debug_shape& one) {
        return one.box.half.x > 0.0F && one.box.half.y > 0.0F && one.box.half.z > 0.0F;
    }));
}
