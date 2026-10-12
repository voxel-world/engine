module;

#include <imgui.h>

module vw.arena;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import vw.game;
import vw.platform;
import vw.gfx;

namespace vw::arena {
namespace {

constexpr std::string_view game_menu = "Game";

template <typename Tuning>
auto reset_fields(Tuning& tuning, std::initializer_list<float32 Tuning::*> fields) -> void {
    const Tuning defaults{};
    for (const auto field : fields) {
        tuning.*field = defaults.*field;
    }
}

template <typename Tuning>
auto defaults_button(Tuning& tuning, std::initializer_list<float32 Tuning::*> fields) -> void {
    if (ImGui::Button("defaults")) {
        reset_fields(tuning, fields);
    }
}

auto bound_inputs(const game::input_bindings& bindings, game::input_action action) -> std::string {
    std::string out;
    const auto append = [&out](std::string_view name) {
        if (!out.empty()) {
            out += ", ";
        }
        out += name;
    };

    for (const auto& binding : bindings.key_actions) {
        if (binding.action == action) {
            append(keyboard::key_name(binding.key));
        }
    }
    for (const auto& binding : bindings.button_actions) {
        if (binding.action == action) {
            append(mouse::button_name(binding.button));
        }
    }
    return out;
}

auto render_input_panel(ecs::world& world, ecs::entity player) -> void {
    const auto* input = world.try_get<game::control_component>(player);
    if (input == nullptr) {
        return;
    }

    const auto& frame    = input->get_frame();
    const auto& bindings = world.system<game::control_system>().mapper().bindings();

    ImGui::Text("move %+.2f %+.2f", frame.move_forward, frame.move_right);
    ImGui::Text("look yaw %.1f pitch %.1f", frame.look_yaw_degrees, frame.look_pitch_degrees);

    for (std::size_t i = 0; i < game::input_action_count; ++i) {
        const auto action = static_cast<game::input_action>(i);
        const auto name   = game::input_action_name(action);
        const auto keys   = bound_inputs(bindings, action);

        if (frame.is_held(action)) {
            ImGui::Text(
                "%-14.*s %-14s held %.2f s", static_cast<int>(name.size()), name.data(),
                keys.c_str(), input->hold_seconds(action)
            );
        } else {
            ImGui::TextDisabled(
                "%-14.*s %-14s", static_cast<int>(name.size()), name.data(), keys.c_str()
            );
        }
    }
}

auto render_body_panel(
    ecs::world& world,
    ecs::entity player,
    const gfx::third_person_camera_controller& camera_controller
) -> void {
    if (world.system<game::surface_placement_system>().is_waiting(player)) {
        ImGui::TextDisabled("waiting for the ground");
        return;
    }

    const auto pos = world.get<ecs::transform_component>(player).get_position();
    ImGui::Text("Position: (%.1f, %.1f, %.1f)", pos.x, pos.y, pos.z);

    const auto& rb = world.get<ecs::rigid_body_component>(player);
    const auto vel = rb.get_velocity();
    ImGui::Text("Velocity: (%.1f, %.1f, %.1f)", vel.x, vel.y, vel.z);
    const auto imp = rb.get_impulse();
    ImGui::Text("Impulse: (%.1f, %.1f, %.1f)", imp.x, imp.y, imp.z);
    ImGui::Text("Grounded: %s", rb.is_grounded() ? "yes" : "no");
    ImGui::Text("Frozen: %s", rb.is_frozen() ? "yes" : "no");
    ImGui::Text("Arm length: %.1f", camera_controller.get_actual_arm_length());
}

auto render_run_panel(const game::fighter_tuning& tuning) -> void {
    ImGui::SliderFloat("turn, deg/s", &tuning.body().run_turn_degrees_per_second, 90.0f, 1440.0f, "%.0f");
    ImGui::SliderFloat("acceleration, s", &tuning.body().acceleration_seconds, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("deceleration, s", &tuning.body().deceleration_seconds, 0.0f, 1.0f, "%.2f");
    defaults_button(
        tuning.body(),
        {&game::humanoid_tuning::run_turn_degrees_per_second,
         &game::humanoid_tuning::acceleration_seconds,
         &game::humanoid_tuning::deceleration_seconds}
    );
}

auto render_lean_panel(const game::fighter_tuning& tuning) -> void {
    ImGui::SliderFloat("lean forward, deg", &tuning.body().lean_forward_degrees, 0.0f, 20.0f, "%.1f");
    ImGui::SliderFloat("lean back, deg", &tuning.body().lean_back_degrees, 0.0f, 20.0f, "%.1f");
    ImGui::SliderFloat("lean side, deg", &tuning.body().lean_side_degrees, 0.0f, 25.0f, "%.1f");
    ImGui::SliderFloat("lean follow, s", &tuning.body().lean_follow_seconds, 0.0f, 0.5f, "%.2f");
    ImGui::SliderFloat("head turn, deg", &tuning.body().head_turn_degrees, 0.0f, 90.0f, "%.0f");
    ImGui::SliderFloat("head follow, s", &tuning.body().head_follow_seconds, 0.0f, 0.5f, "%.2f");
    defaults_button(
        tuning.body(),
        {&game::humanoid_tuning::lean_forward_degrees, &game::humanoid_tuning::lean_back_degrees,
         &game::humanoid_tuning::lean_side_degrees, &game::humanoid_tuning::lean_follow_seconds,
         &game::humanoid_tuning::head_turn_degrees, &game::humanoid_tuning::head_follow_seconds}
    );
}

auto render_jump_panel(ecs::world& world, const game::fighter_tuning& tuning) -> void {
    auto& physics = world.system<ecs::physics_system>();

    float32 gravity = -physics.get_gravity();
    if (ImGui::SliderFloat("gravity, u/s2", &gravity, 100.0f, 4000.0f, "%.0f")) {
        physics.set_gravity(-gravity);
    }
    ImGui::SliderFloat("jump impulse, u/s", &tuning.body().jump_impulse, 50.0f, 1000.0f, "%.0f");
    ImGui::SliderFloat("input buffer, s", &tuning.body().input_buffer_seconds, 0.0f, 0.5f, "%.2f");
    ImGui::SliderFloat("coyote time, s", &tuning.body().coyote_seconds, 0.0f, 0.5f, "%.2f");
    ImGui::SliderFloat("step height, voxels (0 off)", &tuning.body().step_hop_voxels, 0.0f, 2.0f, "%.1f");
    ImGui::SliderFloat("ramp starts ahead, voxels", &tuning.body().ride_lead_voxels, 0.0f, 3.0f, "%.2f");
    ImGui::SliderFloat("body rises at most, u/s", &tuning.body().ride_rise_speed, 50.0f, 1000.0f, "%.0f");
    ImGui::SliderFloat("body sinks at most, u/s", &tuning.body().ride_sink_speed, 50.0f, 1000.0f, "%.0f");
    ImGui::SliderFloat("model sinks in, s (0 off)", &tuning.body().model_sink_seconds, 0.0f, 0.6f, "%.2f");
    ImGui::SliderFloat("model stays above by at most", &tuning.body().model_lift_limit, 0.0f, 32.0f, "%.0f");
    ImGui::SliderFloat("fall after, s", &tuning.body().fall_after_seconds, 0.0f, 0.5f, "%.2f");
    ImGui::SliderFloat("hard landing, u/s", &tuning.body().hard_landing_speed, 50.0f, 400.0f, "%.0f");
    ImGui::SliderFloat("stride, voxels", &tuning.body().stride_voxels, 0.0f, 10.0f, "%.1f");
    ImGui::SliderFloat("stride lead toe, deg", &tuning.body().stride_lead_pitch_degrees, 0.0f, 45.0f, "%.0f");
    ImGui::SliderFloat("stride trail toe, deg", &tuning.body().stride_trail_pitch_degrees, 0.0f, 60.0f, "%.0f");
    ImGui::SliderFloat("stride arms, voxels", &tuning.body().stride_arm_swing_voxels, 0.0f, 8.0f, "%.1f");
    ImGui::SliderFloat("stride follow, s", &tuning.body().stride_follow_seconds, 0.0f, 0.5f, "%.2f");
    defaults_button(
        tuning.body(),
        {&game::humanoid_tuning::jump_impulse, &game::humanoid_tuning::input_buffer_seconds,
         &game::humanoid_tuning::coyote_seconds, &game::humanoid_tuning::step_hop_voxels,
         &game::humanoid_tuning::fall_after_seconds, &game::humanoid_tuning::hard_landing_speed,
         &game::humanoid_tuning::stride_voxels, &game::humanoid_tuning::stride_lead_pitch_degrees,
         &game::humanoid_tuning::stride_trail_pitch_degrees,
         &game::humanoid_tuning::stride_arm_swing_voxels,
         &game::humanoid_tuning::stride_follow_seconds}
    );
}

auto render_strike_panel(const game::fighter_tuning& tuning) -> void {
    ImGui::SliderFloat("attack speed", &tuning.sword().attack_playback_rate, 0.3f, 1.5f, "%.2f");
    ImGui::SliderFloat(
        "attack turn, deg/s", &tuning.body().attack_turn_degrees_per_second, 360.0f, 4000.0f, "%.0f"
    );
    ImGui::SliderFloat("lunge time, s", &tuning.sword().lunge_seconds, 0.0f, 0.5f, "%.2f");
    ImGui::SliderFloat("lunge distance", &tuning.sword().lunge_distance, 0.0f, 40.0f, "%.1f");
    ImGui::SliderFloat("thrust lunge distance", &tuning.sword().finisher_lunge_distance, 0.0f, 60.0f, "%.1f");
    ImGui::SliderFloat("chain reset, s", &tuning.sword().chain_reset_seconds, 0.0f, 1.0f, "%.2f");
    ImGui::Separator();
    ImGui::SliderFloat("charge decided at, s", &tuning.sword().charge_decide_seconds, 0.05f, 0.4f, "%.2f");
    ImGui::SliderFloat("charge full at, s", &tuning.sword().charge_full_seconds, 0.2f, 1.5f, "%.2f");
    ImGui::SliderFloat("charge pace, share of guard", &tuning.sword().charge_move_scale, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("charged lunge distance", &tuning.sword().charged_lunge_distance, 0.0f, 60.0f, "%.1f");
    ImGui::SliderFloat("whirl turns", &tuning.sword().whirl_turns, 1.0f, 5.0f, "%.0f");
    ImGui::SliderFloat("whirl one turn, s", &tuning.sword().whirl_turn_seconds, 0.1f, 0.8f, "%.2f");
    ImGui::SliderFloat("whirl gathers pace, s", &tuning.sword().whirl_gather_seconds, 0.0f, 0.6f, "%.2f");
    ImGui::SliderFloat("whirl brakes, s", &tuning.sword().whirl_brake_seconds, 0.0f, 0.6f, "%.2f");
    ImGui::SliderFloat("whirl move share", &tuning.sword().whirl_move_scale, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("pommel lunge distance", &tuning.sword().pommel_lunge_distance, 0.0f, 40.0f, "%.1f");
    if (ImGui::Button("defaults")) {
        reset_fields(tuning.body(), {&game::humanoid_tuning::attack_turn_degrees_per_second});
        reset_fields(
            tuning.sword(),
        {&game::sword_tuning::attack_playback_rate,
         &game::sword_tuning::lunge_seconds, &game::sword_tuning::lunge_distance,
         &game::sword_tuning::finisher_lunge_distance,
         &game::sword_tuning::chain_reset_seconds,
         &game::sword_tuning::charge_decide_seconds,
         &game::sword_tuning::charge_full_seconds, &game::sword_tuning::charge_move_scale,
         &game::sword_tuning::charged_lunge_distance,
         &game::sword_tuning::whirl_turns, &game::sword_tuning::whirl_turn_seconds,
         &game::sword_tuning::whirl_gather_seconds, &game::sword_tuning::whirl_brake_seconds,
         &game::sword_tuning::whirl_move_scale,
         &game::sword_tuning::pommel_lunge_distance}
        );
    }
}

auto render_dodge_panel(const game::fighter_tuning& tuning) -> void {
    if (ImGui::RadioButton("roll (light)", tuning.dodge().dodge == game::dodge_kind::roll)) {
        tuning.dodge().dodge = game::dodge_kind::roll;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("dash (heavy)", tuning.dodge().dodge == game::dodge_kind::dash)) {
        tuning.dodge().dodge = game::dodge_kind::dash;
    }

    ImGui::SliderFloat("roll distance", &tuning.dodge().roll_distance, 10.0f, 120.0f, "%.0f");
    ImGui::SliderFloat("roll time, s", &tuning.dodge().roll_seconds, 0.1f, 1.5f, "%.2f");
    ImGui::SliderFloat("roll recovery, s", &tuning.dodge().roll_recovery_seconds, 0.0f, 0.6f, "%.2f");
    ImGui::SliderFloat("roll pivot height", &tuning.dodge().roll_pivot_height, 0.0f, 25.0f, "%.1f");
    ImGui::SliderFloat("roll dive, s", &tuning.dodge().roll_dive_seconds, 0.0f, 0.4f, "%.2f");
    ImGui::SliderFloat("roll dive, deg", &tuning.dodge().roll_dive_degrees, 0.0f, 90.0f, "%.0f");
    ImGui::SliderFloat("roll dive lift", &tuning.dodge().roll_dive_lift, 0.0f, 8.0f, "%.1f");
    ImGui::SliderFloat("roll height up, s", &tuning.dodge().roll_height_rise_seconds, 0.0f, 0.2f, "%.3f");
    ImGui::SliderFloat("roll height down, s", &tuning.dodge().roll_height_fall_seconds, 0.0f, 0.3f, "%.3f");
    ImGui::SliderFloat("dash distance", &tuning.dodge().dash_distance, 5.0f, 80.0f, "%.0f");
    ImGui::SliderFloat("dash time, s", &tuning.dodge().dash_seconds, 0.05f, 0.8f, "%.2f");
    ImGui::SliderFloat("dash recovery, s", &tuning.dodge().dash_recovery_seconds, 0.0f, 0.6f, "%.2f");

    constexpr uint32 fewest_dodge_charges = 1;
    constexpr uint32 most_dodge_charges   = 4;
    ImGui::SliderScalar(
        "dodge charges", ImGuiDataType_U32, &tuning.dodge().dodge_charges, &fewest_dodge_charges,
        &most_dodge_charges
    );
    ImGui::SliderFloat("dodge recharge, s", &tuning.dodge().dodge_recharge_seconds, 0.0f, 5.0f, "%.2f");

    if (ImGui::Button("defaults")) {
        const game::dodge_tuning defaults{};
        tuning.dodge().dodge = defaults.dodge;
        tuning.dodge().dodge_charges = defaults.dodge_charges;
        reset_fields(
            tuning.dodge(),
             {&game::dodge_tuning::roll_distance, &game::dodge_tuning::roll_seconds,
              &game::dodge_tuning::roll_recovery_seconds,
              &game::dodge_tuning::roll_pivot_height, &game::dodge_tuning::roll_dive_seconds,
              &game::dodge_tuning::roll_dive_degrees, &game::dodge_tuning::roll_dive_lift,
              &game::dodge_tuning::roll_height_rise_seconds,
              &game::dodge_tuning::roll_height_fall_seconds,
              &game::dodge_tuning::dash_distance, &game::dodge_tuning::dash_seconds,
              &game::dodge_tuning::dash_recovery_seconds,
              &game::dodge_tuning::dodge_recharge_seconds}
        );
    }
}

auto render_bow_panel(
    ecs::world& world,
    const game::fighter_tuning& tuning,
    gfx::third_person_camera_controller& camera_controller
) -> void {
    auto& arrows = world.system<game::projectile_system>().tuning();
    auto& camera = camera_controller.get_params();

    ImGui::SliderFloat("draw speed", &tuning.bow().bow_draw_playback_rate, 0.3f, 2.0f, "%.2f");
    ImGui::SliderFloat("full draw, s", &tuning.bow().bow_full_draw_seconds, 0.2f, 2.0f, "%.2f");
    ImGui::SliderFloat("quick draw, s", &tuning.bow().bow_quick_draw_seconds, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("quick arrow, u/s", &tuning.bow().bow_quick_arrow_speed, 100.0f, 2000.0f, "%.0f");
    ImGui::SliderFloat("full arrow, u/s", &tuning.bow().bow_full_arrow_speed, 100.0f, 3000.0f, "%.0f");
    ImGui::SliderFloat("aim reach", &tuning.bow().bow_aim_reach, 500.0f, 10000.0f, "%.0f");
    ImGui::SliderFloat("arrow gravity, share", &arrows.gravity_scale, 0.0f, 2.0f, "%.2f");
    ImGui::SliderFloat("arrow sinks in, units", &arrows.sink_units, 0.0f, 8.0f, "%.1f");
    ImGui::SliderFloat("arrow flies at most, s", &arrows.flight_seconds, 1.0f, 20.0f, "%.1f");
    ImGui::SliderFloat("arrow stays stuck, s", &arrows.stuck_seconds, 1.0f, 120.0f, "%.0f");

    constexpr uint32 fewest_stuck = 1;
    constexpr uint32 most_stuck   = 256;
    ImGui::SliderScalar(
        "stuck arrows at most", ImGuiDataType_U32, &arrows.stuck_limit, &fewest_stuck, &most_stuck
    );

    ImGui::Separator();
    ImGui::SliderFloat("shoulder arm", &camera.shoulder_arm_length, 10.0f, 120.0f, "%.0f");
    ImGui::SliderFloat("shoulder aside", &camera.shoulder_offset, -30.0f, 30.0f, "%.1f");
    ImGui::SliderFloat("shoulder up", &camera.shoulder_rise, -20.0f, 20.0f, "%.1f");
    ImGui::SliderFloat("shoulder follow, s", &camera.shoulder_follow_seconds, 0.0f, 0.5f, "%.2f");

    if (ImGui::Button("defaults")) {
        reset_fields(
            tuning.bow(),
             {&game::bow_tuning::bow_draw_playback_rate,
              &game::bow_tuning::bow_full_draw_seconds,
              &game::bow_tuning::bow_quick_draw_seconds,
              &game::bow_tuning::bow_quick_arrow_speed,
              &game::bow_tuning::bow_full_arrow_speed,
              &game::bow_tuning::bow_aim_reach}
        );
        arrows = game::projectile_tuning{};

        const gfx::third_person_camera_params shoulder{};
        camera.shoulder_arm_length     = shoulder.shoulder_arm_length;
        camera.shoulder_offset         = shoulder.shoulder_offset;
        camera.shoulder_rise           = shoulder.shoulder_rise;
        camera.shoulder_follow_seconds = shoulder.shoulder_follow_seconds;
    }
}

auto render_camera_panel(gfx::third_person_camera_controller& camera_controller) -> void {
    auto& camera = camera_controller.get_params();

    ImGui::SliderFloat("arm", &camera.arm_length, camera.arm_length_min, camera.arm_length_max, "%.0f");
    ImGui::SliderFloat("pivot above head", &camera.pivot_rise, -10.0f, 40.0f, "%.1f");
    ImGui::SliderFloat("arm share looking up", &camera.look_up_arm_share, 0.1f, 1.5f, "%.2f");
    ImGui::SliderFloat("full at, degrees up", &camera.look_up_full_degrees, 5.0f, 90.0f, "%.0f");
    ImGui::SliderFloat("arm share looking down", &camera.look_down_arm_share, 0.5f, 2.0f, "%.2f");
    ImGui::SliderFloat("full at, degrees down", &camera.look_down_full_degrees, 5.0f, 90.0f, "%.0f");
    ImGui::SliderFloat("probe radius", &camera.probe_radius, 0.0f, 12.0f, "%.1f");
    ImGui::SliderFloat("wall skin", &camera.collision_skin, 0.0f, 12.0f, "%.1f");
    ImGui::SliderFloat("arm returns in, s", &camera.arm_return_seconds, 0.0f, 1.0f, "%.2f");
    ImGui::SliderFloat("height follows in, s (0 off)", &camera.height_follow_seconds, 0.0f, 0.5f, "%.2f");
    ImGui::Text("arm now: %.1f", camera_controller.get_actual_arm_length());
}

auto bow_phase_name(game::bow_phase phase) -> const char* {
    switch (phase) {
        case game::bow_phase::rest:
            return "rest";
        case game::bow_phase::drawing:
            return "DRAW";
        case game::bow_phase::holding:
            return "HOLD";
        case game::bow_phase::releasing:
            return "RELEASE";
    }
    return "";
}

auto render_hits_panel(ecs::world& world) -> void {
    auto& blade = world.system<game::strike_system>().tuning();
    ImGui::TextDisabled("F2 shows the boxes: the striking one is purple, red while it cuts");
    ImGui::TextDisabled("The boxes themselves are drawn in Sculptor, on the item's node");
    ImGui::SliderFloat("grow the striking box, units", &blade.padding, 0.0f, 4.0f, "%.1f");
    if (ImGui::Button("defaults")) {
        blade = game::strike_tuning{};
    }
}

// см. docs/ENGINE.md#отдача
auto render_impact_panel(ecs::world& world) -> void {
    auto& impact = world.system<game::impact_system>().tuning();
    auto& sword  = world.system<game::sword_moves_system>().tuning();
    ImGui::SliderFloat("stop on a light blow, s", &impact.light_stop_seconds, 0.0f, 0.3f, "%.3f");
    ImGui::SliderFloat("stop on a heavy blow, s", &impact.heavy_stop_seconds, 0.0f, 0.3f, "%.3f");
    ImGui::SliderFloat("a crit stops longer, times", &impact.crit_stop_scale, 1.0f, 4.0f, "%.1f");
    ImGui::Separator();
    ImGui::SliderFloat("flash, s", &impact.flash_seconds, 0.0f, 0.5f, "%.3f");
    int32 flash_color = impact.flash_color.value;
    if (ImGui::SliderInt("flash colour, palette slot", &flash_color, 1, 87)) {
        impact.flash_color = voxel{static_cast<uint8>(flash_color)};
    }
    ImGui::Separator();
    ImGui::SliderFloat("push of the third blow", &sword.finisher_push, 0.0f, 1000.0f, "%.0f");
    ImGui::SliderFloat("push of the whirl", &sword.whirl_push, 0.0f, 1000.0f, "%.0f");
    ImGui::Separator();
    ImGui::SliderFloat("camera shake, units", &impact.shake_distance, 0.0f, 10.0f, "%.1f");
    ImGui::SliderFloat("camera shake, s", &impact.shake_seconds, 0.05f, 1.0f, "%.2f");
    if (ImGui::Button("defaults")) {
        const game::sword_tuning fresh;
        impact              = game::impact_tuning{};
        sword.finisher_push = fresh.finisher_push;
        sword.whirl_push    = fresh.whirl_push;
    }
}

auto render_guard_tuning(const game::fighter_tuning& tuning) -> void {

    ImGui::SliderFloat("guard speed forward", &tuning.body().guard_speed_scale, 0.2f, 1.0f, "%.2f");
    ImGui::SliderFloat("guard speed back", &tuning.body().guard_back_speed_scale, 0.2f, 1.0f, "%.2f");
    ImGui::SliderFloat("guard speed aside", &tuning.body().guard_side_speed_scale, 0.2f, 1.0f, "%.2f");
    ImGui::SliderFloat("guard turn, deg/s", &tuning.body().guard_turn_degrees_per_second, 90.0f, 1440.0f, "%.0f");
    ImGui::SliderFloat("stance step pace, u/s", &tuning.body().stance_step_speed, 10.0f, 100.0f, "%.0f");
    ImGui::SliderFloat("turn step after, deg", &tuning.body().stance_turn_step_degrees, 10.0f, 90.0f, "%.0f");
    ImGui::SliderFloat("other foot follows after, deg", &tuning.body().stance_turn_follow_degrees, 0.0f, 45.0f, "%.0f");
    ImGui::SliderFloat("turn step time, s", &tuning.body().stance_turn_step_seconds, 0.05f, 0.5f, "%.2f");
    ImGui::SliderFloat("turn step lift", &tuning.body().stance_turn_step_lift, 0.0f, 4.0f, "%.1f");

    if (ImGui::Button("defaults")) {
        const game::humanoid_tuning defaults{};
        tuning.body().guard_speed_scale             = defaults.guard_speed_scale;
        tuning.body().guard_back_speed_scale        = defaults.guard_back_speed_scale;
        tuning.body().guard_side_speed_scale        = defaults.guard_side_speed_scale;
        tuning.body().guard_turn_degrees_per_second = defaults.guard_turn_degrees_per_second;
        tuning.body().stance_step_speed             = defaults.stance_step_speed;
        tuning.body().stance_turn_step_degrees      = defaults.stance_turn_step_degrees;
        tuning.body().stance_turn_follow_degrees    = defaults.stance_turn_follow_degrees;
        tuning.body().stance_turn_step_seconds      = defaults.stance_turn_step_seconds;
        tuning.body().stance_turn_step_lift         = defaults.stance_turn_step_lift;
    }
}

auto strike_name(game::strike_kind strike) -> const char* {
    switch (strike) {
        case game::strike_kind::none:
            return "none";
        case game::strike_kind::light:
            return "light";
        case game::strike_kind::overhead:
            return "overhead";
        case game::strike_kind::heavy:
            return "HEAVY";
        case game::strike_kind::whirl:
            return "whirl";
        case game::strike_kind::pommel:
            return "pommel";
        case game::strike_kind::telegraphed:
            return "telegraphed";
        case game::strike_kind::telegraphed_heavy:
            return "TELEGRAPHED HEAVY";
    }
    return "?";
}

auto zone_name(game::body_zone zone) -> const char* {
    switch (zone) {
        case game::body_zone::none:
            return "nothing";
        case game::body_zone::torso:
            return "torso";
        case game::body_zone::head:
            return "HEAD";
        case game::body_zone::limb:
            return "limb";
        case game::body_zone::shield:
            return "shield";
    }
    return "?";
}

game::body_zone last_arrow_zone = game::body_zone::none;
game::blow_outcome last_blow;

auto render_fighter_state(ecs::world& world, ecs::entity player) -> void {
    const game::fighter_view fighter{world, player};
    ImGui::Text(
        "Sword: %s%s%s%s  chain %u/3, swings %u", fighter.hands().has_weapon() ? "equipped" : "none",
        fighter.sword().is_swinging() ? ", swinging" : "", fighter.sword().is_hitting() ? ", HIT" : "",
        fighter.sword().can_cancel() ? ", cancel" : "", fighter.sword().get_chain_step(), fighter.sword().get_swing_count()
    );
    ImGui::Text(
        "Strike: %s%s%s, charge %.2f s", strike_name(fighter.sword().get_strike()),
        fighter.sword().is_charging() ? ", CHARGING" : "", fighter.sword().is_charge_ready() ? ", READY" : "",
        fighter.sword().is_charging() ? fighter.sword().get_charge_seconds() : 0.0f
    );
    ImGui::Text(
        "Strikes: charges %u, heavy %u, whirls %u, pommels %u", fighter.sword().get_charge_count(),
        fighter.sword().get_heavy_strike_count(), fighter.sword().get_whirl_count(), fighter.sword().get_pommel_count()
    );
    ImGui::Text(
        "Shield: %s%s%s, blocked %u, broken %u", fighter.hands().has_shield() ? "equipped" : "none",
        fighter.body().is_in_stance() ? ", STANCE" : "", fighter.shield().is_guarding() ? ", GUARD" : "",
        fighter.shield().get_blocked_hits(), fighter.shield().get_guard_breaks()
    );
    ImGui::Text("Hits taken: %u%s", fighter.body().get_staggers(), fighter.body().is_dead() ? ", DEAD" : "");
    const auto& arrows = world.system<game::projectile_system>();
    ImGui::Text(
        "Bow: %s%s, %s, draw %.0f%%, power %.0f%%, loosed %u", fighter.hands().has_bow() ? "equipped" : "none",
        fighter.bow().is_aiming() ? ", AIM" : "", bow_phase_name(fighter.bow().get_bow_phase()),
        fighter.bow().get_draw_share() * 100.0f, fighter.bow().get_shot_power() * 100.0f,
        fighter.bow().get_arrows_loosed()
    );
    const auto weapon = fighter.hands().get_item_entity(game::hand_side::right);
    if (const auto* blade = world.try_get<game::strike_component>(weapon)) {
        ImGui::Text(
            "Blade: touched %u, last %s%s", blade->get_touch_count(),
            zone_name(blade->get_last_zone()), blade->is_open() ? ", OPEN" : ""
        );
    }
    for (const auto& hit : arrows.hits()) {
        last_arrow_zone = hit.zone;
    }
    ImGui::Text("Arrow: last struck %s", zone_name(last_arrow_zone));
    ImGui::Text(
        "Arrows: flying %u, stuck %zu, in bodies %u", arrows.get_flying_count(),
        arrows.get_stuck_count(), arrows.get_entity_hit_count()
    );
    ImGui::Text(
        "Feet: twist %+.0f / %+.0f deg%s%s, turn steps %u", fighter.body().get_foot_twist_degrees(0),
        fighter.body().get_foot_twist_degrees(1), fighter.body().is_foot_stepping(0) ? ", LEFT STEP" : "",
        fighter.body().is_foot_stepping(1) ? ", RIGHT STEP" : "", fighter.body().get_turn_steps()
    );
    ImGui::Text(
        "Landings: soft %u, hard %u, model above the body %.1f%s", fighter.body().get_soft_landings(),
        fighter.body().get_hard_landings(),
        world.get<ecs::rigid_body_component>(player).get_model_lift(),
        fighter.body().is_body_locked() ? ", LOCKED" : ""
    );
    ImGui::Text(
        "Dodge: charges %u/%u, recharge %.2f s, dodges %u%s%s", fighter.dodge().get_dodge_charges(),
        game::fighter_tuning{world}.dodge().dodge_charges,
        fighter.dodge().get_dodge_recharge_left(), fighter.dodge().get_dodge_count(),
        fighter.dodge().is_rolling() ? ", ROLL" : fighter.dodge().is_dashing() ? ", DASH" : "",
        fighter.dodge().is_invulnerable() ? ", IFRAME" : ""
    );

    const auto& machines = world.get<ecs::animation_fsm_component>(player);
    for (std::size_t i = 0; i < machines.machine_count(); ++i) {
        ImGui::Text("Layer %zu: %s", i, machines.get_machine(i).get_current_state().c_str());
    }
}

}  // namespace

auto register_debug_panels(
    gfx::engine& engine,
    ecs::entity player,
    gfx::third_person_camera_controller& camera_controller,
    gfx::day_night_cycle& day_night
) -> void {
    auto& tool   = engine.get_debug_tool();
    auto& world  = engine.get_world();
    const game::fighter_tuning tuning{world};
    const std::string menu{game_menu};

    tool.add_panel(menu, "Run", [tuning] { render_run_panel(tuning); });
    tool.add_panel(menu, "Lean and head", [tuning] { render_lean_panel(tuning); });
    tool.add_panel(menu, "Jump", [&world, tuning] { render_jump_panel(world, tuning); });
    tool.add_panel(menu, "Strike", [tuning] { render_strike_panel(tuning); });
    tool.add_panel(menu, "Guard", [tuning] { render_guard_tuning(tuning); });
    tool.add_panel(menu, "Hits", [&world] { render_hits_panel(world); });
    tool.add_panel(menu, "Impact", [&world] { render_impact_panel(world); });
    tool.add_panel(menu, "Dodge", [tuning] { render_dodge_panel(tuning); });
    tool.add_panel(menu, "Camera", [&camera_controller] {
        render_camera_panel(camera_controller);
    });
    tool.add_panel(menu, "Bow", [&world, tuning, &camera_controller] {
        render_bow_panel(world, tuning, camera_controller);
    });
    tool.add_panel(menu, "Input", [&world, player] { render_input_panel(world, player); });
    tool.add_panel(menu, "Sky", [&day_night, &renderer = engine.get_renderer()] {
        day_night.draw_controls(renderer);
    });
    tool.add_panel(menu, "Fighter state", [&world, player] {
        if (!world.system<game::surface_placement_system>().is_waiting(player)) {
            render_fighter_state(world, player);
        }
    });
    tool.add_panel(menu, "Body", [&world, player, &camera_controller] {
        render_body_panel(world, player, camera_controller);
    });
}

auto health_bar(const ecs::world& world, const char* name, ecs::entity fighter) -> void {
    const auto& vigor = game::fighter_view{world, fighter}.vigor();
    const float32 share = vigor.get_max_health() > 0
        ? static_cast<float32>(vigor.get_health()) / static_cast<float32>(vigor.get_max_health())
        : 0.0f;
    const std::string label = std::format("{} {}/{}", name, vigor.get_health(), vigor.get_max_health());
    ImGui::ProgressBar(share, ImVec2(260.0f, 0.0f), label.c_str());

    const auto* guard = world.try_get<game::guard_component>(fighter);
    if (guard == nullptr) {
        return;
    }
    const std::string held = std::format(
        "guard {:.0f}/{:.0f}{}", guard->get_durability(), guard->get_max_durability(),
        guard->is_broken() ? "  BROKEN" : guard->is_raised() ? "  up" : ""
    );
    ImGui::ProgressBar(
        guard->get_durability() / guard->get_max_durability(), ImVec2(260.0f, 0.0f), held.c_str()
    );
}

// см. docs/ENGINE.md#ресурс-и-откаты
auto class_bar(const ecs::world& world, ecs::entity fighter) -> void {
    const auto* chosen = world.try_get<game::class_component>(fighter);
    const auto* held   = world.try_get<game::resource_component>(fighter);
    const auto* waits  = world.try_get<game::cooldown_component>(fighter);
    if (chosen == nullptr || held == nullptr || waits == nullptr) {
        ImGui::TextDisabled("no class: abilities are free");
        return;
    }

    const bool rages = held->get_kind() == game::resource_kind::rage;
    const std::string label = std::format(
        "{} {:.0f}/{:.0f}{}", rages ? "rage" : "energy", held->get_value(), held->get_max(),
        held->is_stalled() ? "  stalled" : ""
    );
    ImGui::ProgressBar(held->get_value() / held->get_max(), ImVec2(260.0f, 0.0f), label.c_str());
    ImGui::Text(
        "%s   Q %.1f s   E %.1f s   R %.1f s",
        chosen->get_kind() == game::class_kind::warrior ? "Warrior" : "Archer",
        waits->get_seconds_left(game::ability_slot::first),
        waits->get_seconds_left(game::ability_slot::second),
        waits->get_seconds_left(game::ability_slot::third)
    );
}

// см. docs/ENGINE.md#сумка-и-надетое
auto render_gear(ecs::world& world, ecs::entity player) -> void {
    const auto* outfit = world.try_get<game::outfit_component>(player);
    const auto* bag    = world.try_get<game::inventory_component>(player);
    if (outfit == nullptr || bag == nullptr || !ImGui::CollapsingHeader("Gear")) {
        return;
    }
    auto& wearing     = world.system<game::outfit_system>();
    const auto& items = wearing.catalog();
    if (const auto* stats = world.try_get<game::combat_stats_component>(player)) {
        ImGui::Text(
            "damage %.0f + %.0f   armour %.0f   crit %.0f%%", stats->weapon_damage, stats->main_attribute,
            stats->armor, stats->crit_chance * 100.0f
        );
    }
    ImGui::Text(
        "vitality %.0f   load %.0f / %.0f   pace %.0f%%", outfit->get_vitality(), outfit->get_load(),
        outfit->get_capacity(), outfit->get_pace() * 100.0f
    );

    const auto label = [&](const game::item& one) {
        const game::item_template& kind = items.kind(one.kind);
        return std::format(
            "{} [{}] dmg {:.0f} arm {:.0f} +{} main +{} vit crit {:.0f}%", kind.id, game::name_of(one.rarity),
            one.damage, one.armor, one.main_attribute, one.vitality_bonus, one.crit_chance * 100.0f
        );
    };

    ImGui::SeparatorText("worn");
    for (std::size_t index = 0; index < game::item_slot_count; ++index) {
        const auto slot  = static_cast<game::item_slot>(index);
        const auto& worn = outfit->get_worn(slot);
        ImGui::PushID(static_cast<int>(index));
        if (worn) {
            if (ImGui::SmallButton("off")) {
                static_cast<void>(wearing.take_off(player, slot));
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(label(*worn).c_str());
        } else {
            const std::string_view name = game::name_of(slot);
            ImGui::TextDisabled("%.*s: empty", static_cast<int>(name.size()), name.data());
        }
        ImGui::PopID();
    }

    ImGui::SeparatorText("bag");
    const auto slots = bag->get_bag();
    for (std::size_t index = 0; index < slots.size(); ++index) {
        if (!slots[index]) {
            continue;
        }
        const std::string text = label(*slots[index]);
        ImGui::PushID(static_cast<int>(100 + index));
        if (ImGui::SmallButton("wear")) {
            static_cast<void>(wearing.wear(player, index));
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) {
            static_cast<void>(wearing.discard(player, index));
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopID();
    }

    ImGui::SeparatorText("give");
    static int chosen_kind   = 0;
    static int chosen_rarity = 0;
    static std::mt19937 dice{std::random_device{}()};
    const auto kinds = items.kinds();
    if (!kinds.empty()) {
        chosen_kind = std::clamp(chosen_kind, 0, static_cast<int>(kinds.size()) - 1);
        if (ImGui::BeginCombo("##kind", kinds[static_cast<std::size_t>(chosen_kind)].id.c_str())) {
            for (std::size_t index = 0; index < kinds.size(); ++index) {
                if (ImGui::Selectable(kinds[index].id.c_str(), static_cast<int>(index) == chosen_kind)) {
                    chosen_kind = static_cast<int>(index);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::RadioButton("white", &chosen_rarity, 0);
        ImGui::SameLine();
        ImGui::RadioButton("green", &chosen_rarity, 1);
        ImGui::SameLine();
        ImGui::RadioButton("blue", &chosen_rarity, 2);
        ImGui::SameLine();
        if (ImGui::SmallButton("give")) {
            static_cast<void>(wearing.give(
                player,
                items.roll(static_cast<uint32>(chosen_kind), static_cast<game::item_rarity>(chosen_rarity), dice)
            ));
        }
    }
}

auto result_name(game::blow_result result) -> const char* {
    switch (result) {
        case game::blow_result::killed:
            return ", KILLED";
        case game::blow_result::staggered:
            return ", staggered";
        case game::blow_result::blocked:
            return ", blocked";
        case game::blow_result::parried:
            return ", PARRIED";
        case game::blow_result::guard_broken:
            return ", GUARD BROKEN";
        case game::blow_result::ignored:
        case game::blow_result::hurt:
            break;
    }
    return "";
}

auto render_debug_hud(
    const gfx::engine& engine, ecs::entity player, std::span<const ecs::entity> skeletons,
    bool show_colliders, bool mouse_captured, float32 ground_built_share
) -> void {
    ImGuiIO& io = ImGui::GetIO();
    if (mouse_captured) {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
    } else {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const auto window_pos         = ImVec2(viewport->WorkPos.x + 10, viewport->WorkPos.y + 10);
    ImGui::SetNextWindowPos(window_pos, ImGuiCond_Always, ImVec2(0.0f, 0.0f));

    constexpr ImGuiWindowFlags window_flags =
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_NoFocusOnAppearing;

    ImGui::Begin("Arena", nullptr, window_flags);
    auto& world = engine.get_world();
    const bool thinking = !skeletons.empty() && world.has<game::brain_component>(skeletons.front());
    ImGui::TextDisabled("Esc menu");
    ImGui::TextDisabled("F1  cursor");
    ImGui::TextDisabled("F2  boxes and paths (%s)", show_colliders ? "on" : "off");
    ImGui::TextDisabled("F3  armour of the class into the bag");
    ImGui::TextDisabled("F6  everyone to posts");
    ImGui::TextDisabled("F7  revive all");
    ImGui::TextDisabled("F8  skeleton body");
    ImGui::TextDisabled("F9  brains (%s)", thinking ? "on" : "off");
    ImGui::TextDisabled("F10 reload the interface atlas");
    ImGui::TextDisabled("F11 interface language");
    ImGui::TextDisabled("1   warrior");
    ImGui::TextDisabled("2   archer");
    ImGui::TextDisabled("Debug Tool > %.*s", static_cast<int>(game_menu.size()), game_menu.data());
    ImGui::Separator();

    if (ground_built_share < 1.0f) {
        ImGui::ProgressBar(ground_built_share, ImVec2(260.0f, 0.0f), "building the ground");
    }
    health_bar(world, "you", player);
    class_bar(world, player);
    render_gear(world, player);

    static constexpr std::array<const char*, 8> brain_states{
        "idle", "chasing", "striking", "guarding", "searching", "retreating", "waiting", "shooting"
    };
    uint32 standing = 0;
    for (const ecs::entity skeleton : skeletons) {
        standing += game::fighter_view{world, skeleton}.body().is_dead() ? 0 : 1;
    }
    ImGui::Text("Skeletons: %u of %zu standing", standing, skeletons.size());
    for (std::size_t index = 0; index < skeletons.size(); ++index) {
        const game::fighter_view its{world, skeletons[index]};
        const auto* mind  = world.try_get<game::brain_component>(skeletons[index]);
        const char* state = its.body().is_dead() ? "dead"
            : mind != nullptr                    ? brain_states[std::to_underlying(mind->get_state())]
                                                 : "no brain";
        ImGui::TextDisabled(
            "%2zu  %3d/%d  %s", index + 1, its.vigor().get_health(), its.vigor().get_max_health(), state
        );
    }

    for (const auto& outcome : world.system<game::combat_system>().outcomes()) {
        last_blow = outcome;
    }
    if (last_blow.result != game::blow_result::ignored) {
        ImGui::Text(
            "Last blow: %d to the %s%s%s", last_blow.damage, zone_name(last_blow.zone),
            last_blow.crit ? ", CRIT" : "", result_name(last_blow.result)
        );
    }

    ImGui::End();
}

}  // namespace vw::arena
