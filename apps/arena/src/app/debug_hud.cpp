module;

#include <imgui.h>

module vw.arena;

import std;

import vw.core;
import vw.gfx.window;
import vw.world;
import vw.game;
import vw.game.client;
import vw.gfx;

namespace vw::arena {
namespace {

constexpr std::string_view game_menu = "Game";

struct tuning_slider final {
    const char* label  = nullptr;
    float32* value     = nullptr;
    float32 least      = 0.0f;
    float32 most       = 1.0f;
    const char* format = "%.2f";
    float32 fallback   = 0.0f;
};

template <typename Tuning>
auto slider(
    const char* label,
    Tuning& tuning,
    float32 Tuning::* field,
    float32 least,
    float32 most,
    const char* format
) -> tuning_slider {
    return {
        .label    = label,
        .value    = &(tuning.*field),
        .least    = least,
        .most     = most,
        .format   = format,
        .fallback = Tuning{}.*field
    };
}

auto divider() -> tuning_slider {
    return {};
}

auto render_sliders(
    std::span<const tuning_slider> sliders, bool resettable = true
) -> bool {
    for (const tuning_slider& one : sliders) {
        if (one.value == nullptr) {
            ImGui::Separator();
            continue;
        }
        ImGui::SliderFloat(one.label, one.value, one.least, one.most, one.format);
    }
    if (!resettable || !ImGui::Button("defaults")) {
        return false;
    }
    for (const tuning_slider& one : sliders) {
        if (one.value != nullptr) {
            *one.value = one.fallback;
        }
    }
    return true;
}

auto bound_inputs(
    const client::input_bindings& bindings, client::input_action action
) -> std::string {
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

auto lay_backpacks(
    ecs::world& world, ecs::entity player
) -> void {
    const auto* feet = world.try_get<ecs::transform_component>(player);
    if (feet == nullptr) {
        return;
    }
    const game::item_catalog& catalog = world.resource<game::item_catalog>();
    const vec3f ahead = math::rotation_matrix(feet->get_rotation()) * vec3f{0.0f, 0.0f, 1.0f};
    const vec3f aside{ahead.z, 0.0f, -ahead.x};
    float32 offset = 0.0f;
    for (uint32 index = 0; index < catalog.kinds().size(); ++index) {
        if (catalog.kind(index).wear.slot != game::item_slot::back) {
            continue;
        }
        const vec3f at =
            feet->get_position() + (ahead * 30.0f) + (aside * offset) + vec3f{0.0f, 10.0f, 0.0f};
        static_cast<void>(world.system<game::ground_item_system>().drop(at, catalog.plain(index)));
        offset += 14.0f;
    }
}

auto render_arrow_count(
    ecs::world& world, ecs::entity player
) -> void {
    auto& outfit      = world.system<game::outfit_system>();
    const auto& items = world.resource<game::item_catalog>();
    const auto kind   = items.arrow_kind();
    if (!kind || !world.has<game::inventory_component>(player)) {
        return;
    }
    const auto held = static_cast<int32>(outfit.count_of(player, *kind));
    int32 wanted    = held;
    if (!ImGui::SliderInt("arrows in the bag", &wanted, 0, 100) || wanted == held) {
        return;
    }
    if (wanted < held) {
        static_cast<void>(outfit.spend(player, *kind, static_cast<uint32>(held - wanted)));
        return;
    }
    game::item more = items.plain(*kind);
    more.count      = static_cast<uint32>(wanted - held);
    static_cast<void>(outfit.give(player, more));
}

auto render_input_panel(
    ecs::world& world, ecs::entity player
) -> void {
    const auto* input = world.try_get<game::control_component>(player);
    if (input == nullptr) {
        return;
    }

    const auto& frame    = input->frame;
    const auto& bindings = world.system<client::local_control_system>().mapper().bindings();

    ImGui::Text("move %+.2f %+.2f", frame.move_forward, frame.move_right);
    ImGui::Text("look yaw %.1f pitch %.1f", frame.look_yaw_degrees, frame.look_pitch_degrees);

    for (std::size_t i = 0; i < game::command_action_count; ++i) {
        const auto action = static_cast<game::command_action>(i);
        const auto name   = game::command_action_name(action);
        const auto keys   = bound_inputs(bindings, client::to_input_action(action));

        if (frame.is_held(action)) {
            ImGui::Text(
                "%-14.*s %-14s held %.2f s",
                static_cast<int>(name.size()),
                name.data(),
                keys.c_str(),
                input->hold_seconds(action)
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
    const client::third_person_camera_controller& camera_controller
) -> void {
    if (world.system<game::surface_placement_system>().is_waiting(player)) {
        ImGui::TextDisabled("waiting for the ground");
        return;
    }

    const auto pos = world.get<ecs::transform_component>(player).get_position();
    ImGui::Text("Position: (%.1f, %.1f, %.1f)", pos.x, pos.y, pos.z);

    const auto& rb = world.get<ecs::rigid_body_component>(player);
    const auto vel = rb.velocity;
    ImGui::Text("Velocity: (%.1f, %.1f, %.1f)", vel.x, vel.y, vel.z);
    const auto imp = rb.impulse;
    ImGui::Text("Impulse: (%.1f, %.1f, %.1f)", imp.x, imp.y, imp.z);
    const auto& contact = world.get<ecs::rigid_body_state_component>(player);
    ImGui::Text("Grounded: %s", contact.grounded ? "yes" : "no");
    ImGui::Text("Frozen: %s", contact.frozen ? "yes" : "no");
    ImGui::Text("Arm length: %.1f", camera_controller.get_actual_arm_length());
}

auto run_sliders(
    const game::fighter_tuning& tuning
) -> std::vector<tuning_slider> {
    auto& drive = tuning.drive();
    return {
        slider(
            "turn, deg/s",
            drive,
            &game::drive_tuning::run_turn_degrees_per_second,
            90.0f,
            1440.0f,
            "%.0f"
        ),
        slider(
            "acceleration, s", drive, &game::drive_tuning::acceleration_seconds, 0.0f, 1.0f, "%.2f"
        ),
        slider(
            "deceleration, s", drive, &game::drive_tuning::deceleration_seconds, 0.0f, 1.0f, "%.2f"
        ),
    };
}

auto lean_sliders(
    const game::fighter_tuning& tuning
) -> std::vector<tuning_slider> {
    auto& pose = tuning.pose();
    return {
        slider(
            "lean forward, deg", pose, &game::pose_tuning::lean_forward_degrees, 0.0f, 20.0f, "%.1f"
        ),
        slider("lean back, deg", pose, &game::pose_tuning::lean_back_degrees, 0.0f, 20.0f, "%.1f"),
        slider("lean side, deg", pose, &game::pose_tuning::lean_side_degrees, 0.0f, 25.0f, "%.1f"),
        slider("lean follow, s", pose, &game::pose_tuning::lean_follow_seconds, 0.0f, 0.5f, "%.2f"),
        slider("head turn, deg", pose, &game::pose_tuning::head_turn_degrees, 0.0f, 90.0f, "%.0f"),
        slider("head follow, s", pose, &game::pose_tuning::head_follow_seconds, 0.0f, 0.5f, "%.2f"),
    };
}

auto jump_sliders(
    const game::fighter_tuning& tuning
) -> std::vector<tuning_slider> {
    auto& air   = tuning.air();
    auto& drive = tuning.drive();
    auto& pose  = tuning.pose();
    return {
        slider("jump impulse, u/s", air, &game::air_tuning::jump_impulse, 50.0f, 1000.0f, "%.0f"),
        slider(
            "input buffer, s", drive, &game::drive_tuning::input_buffer_seconds, 0.0f, 0.5f, "%.2f"
        ),
        slider("coyote time, s", air, &game::air_tuning::coyote_seconds, 0.0f, 0.5f, "%.2f"),
        slider(
            "step height, voxels (0 off)",
            air,
            &game::air_tuning::step_hop_voxels,
            0.0f,
            2.0f,
            "%.1f"
        ),
        slider(
            "ramp starts ahead, voxels",
            air,
            &game::air_tuning::ride_lead_voxels,
            0.0f,
            3.0f,
            "%.2f"
        ),
        slider(
            "body rises at most, u/s",
            air,
            &game::air_tuning::ride_rise_speed,
            50.0f,
            1000.0f,
            "%.0f"
        ),
        slider(
            "body sinks at most, u/s",
            air,
            &game::air_tuning::ride_sink_speed,
            50.0f,
            1000.0f,
            "%.0f"
        ),
        slider(
            "model sinks in, s (0 off)",
            pose,
            &game::pose_tuning::model_sink_seconds,
            0.0f,
            0.6f,
            "%.2f"
        ),
        slider(
            "model stays above by at most",
            pose,
            &game::pose_tuning::model_lift_limit,
            0.0f,
            32.0f,
            "%.0f"
        ),
        slider("fall after, s", air, &game::air_tuning::fall_after_seconds, 0.0f, 0.5f, "%.2f"),
        slider(
            "hard landing, voxels", air, &game::air_tuning::hard_landing_voxels, 0.5f, 10.0f, "%.1f"
        ),
        slider("stride, voxels", pose, &game::pose_tuning::stride_voxels, 0.0f, 10.0f, "%.1f"),
        slider(
            "stride lead toe, deg",
            pose,
            &game::pose_tuning::stride_lead_pitch_degrees,
            0.0f,
            45.0f,
            "%.0f"
        ),
        slider(
            "stride trail toe, deg",
            pose,
            &game::pose_tuning::stride_trail_pitch_degrees,
            0.0f,
            60.0f,
            "%.0f"
        ),
        slider(
            "stride arms, voxels",
            pose,
            &game::pose_tuning::stride_arm_swing_voxels,
            0.0f,
            8.0f,
            "%.1f"
        ),
        slider(
            "stride follow, s", pose, &game::pose_tuning::stride_follow_seconds, 0.0f, 0.5f, "%.2f"
        ),
    };
}

auto render_gravity(
    ecs::world& world
) -> void {
    auto& physics   = world.system<ecs::physics_system>();
    float32 gravity = -physics.get_gravity();
    if (ImGui::SliderFloat("gravity, u/s2", &gravity, 100.0f, 4000.0f, "%.0f")) {
        physics.set_gravity(-gravity);
    }
}

auto things_sliders(
    ecs::world& world
) -> std::vector<tuning_slider> {
    auto& solving = world.system<ecs::physics_system>().solver_tuning();
    using solver  = physics::solver_tuning;
    return {
        slider("contact margin", solving, &solver::contact_margin, 0.0f, 2.0f, "%.2f"),
        slider("contact stiffness, Hz", solving, &solver::contact_hertz, 1.0f, 120.0f, "%.0f"),
        slider("contact damping", solving, &solver::contact_damping, 0.0f, 20.0f, "%.1f"),
        slider("sleep below, u/s", solving, &solver::sleep_speed, 0.0f, 20.0f, "%.1f"),
        slider("sleep after, s", solving, &solver::sleep_seconds, 0.0f, 3.0f, "%.2f"),
        slider("wake from, u/s", solving, &solver::wake_speed, 0.0f, 100.0f, "%.0f"),
        slider("spin damping, per s", solving, &solver::spin_damping, 0.0f, 5.0f, "%.2f"),
        slider("mass ratio at most", solving, &solver::most_mass_ratio, 1.0f, 100.0f, "%.0f"),
        slider("keep touches within", solving, &solver::touch_slack, 0.0f, 0.15f, "%.2f"),
    };
}

auto render_things_report(
    ecs::world& world
) -> void {
    auto& physics      = world.system<ecs::physics_system>();
    const auto& report = physics.solver_report();
    ImGui::Text(
        "awake %u, asleep %u, frozen %u, contacts %u, unloaded %u, woken %u, reused %u",
        report.awake,
        report.asleep,
        report.frozen,
        report.contacts,
        report.unloaded,
        report.woken,
        report.reused
    );
}

auto render_substeps(
    ecs::world& world
) -> void {
    constexpr uint32 fewest = 1;
    constexpr uint32 most   = 32;
    ImGui::SliderScalar(
        "substeps",
        ImGuiDataType_U32,
        &world.system<ecs::physics_system>().solver_tuning().substeps,
        &fewest,
        &most
    );
}

auto strike_sliders(
    const game::fighter_tuning& tuning
) -> std::vector<tuning_slider> {
    auto& sword = tuning.sword();
    auto& drive = tuning.drive();
    using blade = game::sword_tuning;
    return {
        slider("attack speed", sword, &blade::attack_playback_rate, 0.3f, 1.5f, "%.2f"),
        slider(
            "attack turn, deg/s",
            drive,
            &game::drive_tuning::attack_turn_degrees_per_second,
            360.0f,
            4000.0f,
            "%.0f"
        ),
        slider("lunge time, s", sword, &blade::lunge_seconds, 0.0f, 0.5f, "%.2f"),
        slider("lunge distance", sword, &blade::lunge_distance, 0.0f, 40.0f, "%.1f"),
        slider(
            "thrust lunge distance", sword, &blade::finisher_lunge_distance, 0.0f, 60.0f, "%.1f"
        ),
        slider("chain reset, s", sword, &blade::chain_reset_seconds, 0.0f, 1.0f, "%.2f"),
        divider(),
        slider("charge decided at, s", sword, &blade::charge_decide_seconds, 0.05f, 0.4f, "%.2f"),
        slider("charge full at, s", sword, &blade::charge_full_seconds, 0.2f, 1.5f, "%.2f"),
        slider("charge pace, share of guard", sword, &blade::charge_move_scale, 0.0f, 1.0f, "%.2f"),
        slider(
            "charged lunge distance", sword, &blade::charged_lunge_distance, 0.0f, 60.0f, "%.1f"
        ),
        slider("whirl turns", sword, &blade::whirl_turns, 1.0f, 5.0f, "%.0f"),
        slider("whirl one turn, s", sword, &blade::whirl_turn_seconds, 0.1f, 0.8f, "%.2f"),
        slider("whirl gathers pace, s", sword, &blade::whirl_gather_seconds, 0.0f, 0.6f, "%.2f"),
        slider("whirl brakes, s", sword, &blade::whirl_brake_seconds, 0.0f, 0.6f, "%.2f"),
        slider("whirl move share", sword, &blade::whirl_move_scale, 0.0f, 1.0f, "%.2f"),
        slider("pommel lunge distance", sword, &blade::pommel_lunge_distance, 0.0f, 40.0f, "%.1f"),
    };
}

auto dodge_sliders(
    const game::fighter_tuning& tuning
) -> std::vector<tuning_slider> {
    auto& dodge   = tuning.dodge();
    auto& stamina = tuning.stamina();
    using dodging = game::dodge_tuning;
    return {
        slider("roll distance", dodge, &dodging::roll_distance, 10.0f, 120.0f, "%.0f"),
        slider("roll time, s", dodge, &dodging::roll_seconds, 0.1f, 1.5f, "%.2f"),
        slider("roll recovery, s", dodge, &dodging::roll_recovery_seconds, 0.0f, 0.6f, "%.2f"),
        slider("roll pivot height", dodge, &dodging::roll_pivot_height, 0.0f, 25.0f, "%.1f"),
        slider("roll dive, s", dodge, &dodging::roll_dive_seconds, 0.0f, 0.4f, "%.2f"),
        slider("roll dive, deg", dodge, &dodging::roll_dive_degrees, 0.0f, 90.0f, "%.0f"),
        slider("roll dive lift", dodge, &dodging::roll_dive_lift, 0.0f, 8.0f, "%.1f"),
        slider("roll height up, s", dodge, &dodging::roll_height_rise_seconds, 0.0f, 0.2f, "%.3f"),
        slider(
            "roll height down, s", dodge, &dodging::roll_height_fall_seconds, 0.0f, 0.3f, "%.3f"
        ),
        slider("dash distance", dodge, &dodging::dash_distance, 5.0f, 80.0f, "%.0f"),
        slider("dash time, s", dodge, &dodging::dash_seconds, 0.05f, 0.8f, "%.2f"),
        slider("dash recovery, s", dodge, &dodging::dash_recovery_seconds, 0.0f, 0.6f, "%.2f"),
        divider(),
        slider("stamina regen, /s", stamina, &game::stamina_tuning::regen, 10.0f, 300.0f, "%.0f"),
        slider(
            "stamina regen delay, s",
            stamina,
            &game::stamina_tuning::regen_delay,
            0.0f,
            2.0f,
            "%.2f"
        ),
    };
}

auto render_dodge_kind(
    const game::fighter_tuning& tuning
) -> void {
    if (ImGui::RadioButton("roll (light)", tuning.dodge().dodge == game::dodge_kind::roll)) {
        tuning.dodge().dodge = game::dodge_kind::roll;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("dash (heavy)", tuning.dodge().dodge == game::dodge_kind::dash)) {
        tuning.dodge().dodge = game::dodge_kind::dash;
    }
    constexpr uint32 fewest_segments = 1;
    constexpr uint32 most_segments   = 4;
    ImGui::SliderScalar(
        "stamina segments",
        ImGuiDataType_U32,
        &tuning.stamina().segments,
        &fewest_segments,
        &most_segments
    );
}

auto bow_sliders(
    ecs::world& world,
    const game::fighter_tuning& tuning,
    client::third_person_camera_controller& camera_controller
) -> std::vector<tuning_slider> {
    auto& bow    = tuning.bow();
    auto& arrows = world.system<game::projectile_system>().tuning();
    auto& camera = camera_controller.get_params();
    using bowing = game::bow_tuning;
    using flight = game::projectile_tuning;
    using view   = client::third_person_camera_params;
    return {
        slider("draw speed", bow, &bowing::bow_draw_playback_rate, 0.3f, 2.0f, "%.2f"),
        slider("full draw, s", bow, &bowing::bow_full_draw_seconds, 0.2f, 2.0f, "%.2f"),
        slider("quick draw, s", bow, &bowing::bow_quick_draw_seconds, 0.0f, 1.0f, "%.2f"),
        slider("quick arrow, u/s", bow, &bowing::bow_quick_arrow_speed, 100.0f, 2000.0f, "%.0f"),
        slider("full arrow, u/s", bow, &bowing::bow_full_arrow_speed, 100.0f, 3000.0f, "%.0f"),
        slider("aim reach", bow, &bowing::bow_aim_reach, 500.0f, 10000.0f, "%.0f"),
        slider("arrow gravity, share", arrows, &flight::gravity_scale, 0.0f, 2.0f, "%.2f"),
        slider("arrow sinks in, units", arrows, &flight::sink_units, 0.0f, 8.0f, "%.1f"),
        slider("arrow flies at most, s", arrows, &flight::flight_seconds, 1.0f, 20.0f, "%.1f"),
        slider("arrow stays in a body, s", arrows, &flight::stuck_seconds, 1.0f, 120.0f, "%.0f"),
        divider(),
        slider("shoulder arm", camera, &view::shoulder_arm_length, 10.0f, 120.0f, "%.0f"),
        slider("shoulder aside", camera, &view::shoulder_offset, -30.0f, 30.0f, "%.1f"),
        slider("shoulder up", camera, &view::shoulder_rise, -20.0f, 20.0f, "%.1f"),
        slider("shoulder follow, s", camera, &view::shoulder_follow_seconds, 0.0f, 0.5f, "%.2f"),
    };
}

auto render_stuck_limit(
    ecs::world& world
) -> void {
    constexpr uint32 fewest_stuck = 1;
    constexpr uint32 most_stuck   = 256;
    ImGui::SliderScalar(
        "stuck arrows at most",
        ImGuiDataType_U32,
        &world.system<game::projectile_system>().tuning().stuck_limit,
        &fewest_stuck,
        &most_stuck
    );
}

auto camera_sliders(
    client::third_person_camera_controller& camera_controller
) -> std::vector<tuning_slider> {
    auto& camera = camera_controller.get_params();
    using view   = client::third_person_camera_params;
    return {
        slider(
            "arm", camera, &view::arm_length, camera.arm_length_min, camera.arm_length_max, "%.0f"
        ),
        slider("pivot above head", camera, &view::pivot_rise, -10.0f, 40.0f, "%.1f"),
        slider("arm share looking up", camera, &view::look_up_arm_share, 0.1f, 1.5f, "%.2f"),
        slider("full at, degrees up", camera, &view::look_up_full_degrees, 5.0f, 90.0f, "%.0f"),
        slider("arm share looking down", camera, &view::look_down_arm_share, 0.5f, 2.0f, "%.2f"),
        slider("full at, degrees down", camera, &view::look_down_full_degrees, 5.0f, 90.0f, "%.0f"),
        slider("probe radius", camera, &view::probe_radius, 0.0f, 12.0f, "%.1f"),
        slider("wall skin", camera, &view::collision_skin, 0.0f, 12.0f, "%.1f"),
        slider("arm returns in, s", camera, &view::arm_return_seconds, 0.0f, 1.0f, "%.2f"),
        slider(
            "height follows in, s (0 off)", camera, &view::height_follow_seconds, 0.0f, 0.5f, "%.2f"
        ),
    };
}

auto hits_sliders(
    ecs::world& world
) -> std::vector<tuning_slider> {
    auto& blade = world.system<game::strike_system>().tuning();
    return {slider(
        "grow the striking box, units", blade, &game::strike_tuning::padding, 0.0f, 4.0f, "%.1f"
    )};
}

auto impact_sliders(
    ecs::world& world
) -> std::vector<tuning_slider> {
    auto& impact       = world.system<game::impact_system>().tuning();
    auto& sword        = world.system<game::sword_moves_system>().tuning();
    using felt         = game::impact_tuning;
    auto& shown        = world.system<client::presentation_impact_system>().tuning();
    using shown_tuning = client::presentation_impact_tuning;
    return {
        slider("stop on a light blow, s", impact, &felt::light_stop_seconds, 0.0f, 0.3f, "%.3f"),
        slider("stop on a heavy blow, s", impact, &felt::heavy_stop_seconds, 0.0f, 0.3f, "%.3f"),
        slider("a crit stops longer, times", impact, &felt::crit_stop_scale, 1.0f, 4.0f, "%.1f"),
        divider(),
        slider("flash, s", shown, &shown_tuning::flash_seconds, 0.0f, 0.5f, "%.3f"),
        divider(),
        slider(
            "push of the third blow",
            sword,
            &game::sword_tuning::finisher_push,
            0.0f,
            1000.0f,
            "%.0f"
        ),
        slider("push of the whirl", sword, &game::sword_tuning::whirl_push, 0.0f, 1000.0f, "%.0f"),
        divider(),
        slider("camera shake, units", shown, &shown_tuning::shake_distance, 0.0f, 10.0f, "%.1f"),
        slider("camera shake, s", shown, &shown_tuning::shake_seconds, 0.05f, 1.0f, "%.2f"),
    };
}

auto render_flash_color(
    ecs::world& world
) -> void {
    auto& impact      = world.system<client::presentation_impact_system>().tuning();
    int32 flash_color = impact.flash_color.value;
    if (ImGui::SliderInt("flash colour, palette slot", &flash_color, 1, 87)) {
        impact.flash_color = color_id{static_cast<uint8>(flash_color)};
    }
}

auto guard_sliders(
    const game::fighter_tuning& tuning
) -> std::vector<tuning_slider> {
    auto& drive   = tuning.drive();
    auto& pose    = tuning.pose();
    using driving = game::drive_tuning;
    using posing  = game::pose_tuning;
    return {
        slider("guard speed forward", drive, &driving::guard_speed_scale, 0.2f, 1.0f, "%.2f"),
        slider("guard speed back", drive, &driving::guard_back_speed_scale, 0.2f, 1.0f, "%.2f"),
        slider("guard speed aside", drive, &driving::guard_side_speed_scale, 0.2f, 1.0f, "%.2f"),
        slider(
            "guard turn, deg/s",
            drive,
            &driving::guard_turn_degrees_per_second,
            90.0f,
            1440.0f,
            "%.0f"
        ),
        slider("stance step pace, u/s", pose, &posing::stance_step_speed, 10.0f, 100.0f, "%.0f"),
        slider("run clip pace, u/s", pose, &posing::run_step_speed, 30.0f, 200.0f, "%.0f"),
        slider("sprint pace, x run", drive, &driving::sprint_pace, 1.0f, 2.5f, "%.2f"),
        slider(
            "sprint speed-up, s", drive, &driving::sprint_acceleration_seconds, 0.05f, 1.0f, "%.2f"
        ),
        slider("sprint lean, deg", pose, &posing::sprint_lean_degrees, 0.0f, 20.0f, "%.0f"),
        slider(
            "sprint stamina, /s",
            tuning.stamina(),
            &game::stamina_tuning::sprint_per_second,
            0.0f,
            100.0f,
            "%.0f"
        ),
        slider(
            "turn step after, deg", pose, &posing::stance_turn_step_degrees, 10.0f, 90.0f, "%.0f"
        ),
        slider(
            "other foot follows after, deg",
            pose,
            &posing::stance_turn_follow_degrees,
            0.0f,
            45.0f,
            "%.0f"
        ),
        slider("turn step time, s", pose, &posing::stance_turn_step_seconds, 0.05f, 0.5f, "%.2f"),
        slider("turn step lift", pose, &posing::stance_turn_step_lift, 0.0f, 4.0f, "%.1f"),
    };
}

auto bow_phase_name(
    game::bow_phase phase
) -> const char* {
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

auto strike_name(
    game::strike_kind strike
) -> const char* {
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

auto zone_name(
    game::body_zone zone
) -> const char* {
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
ecs::tick_event_cursor arrow_cursor;

auto render_fighter_state(
    ecs::world& world, ecs::entity player
) -> void {
    const game::fighter_view fighter{world, player};
    ImGui::Text(
        "Sword: %s%s%s%s  chain %u/3, swings %u",
        fighter.hands().has_weapon() ? "equipped" : "none",
        fighter.sword().is_swinging() ? ", swinging" : "",
        fighter.sword().is_hitting() ? ", HIT" : "",
        fighter.sword().can_cancel() ? ", cancel" : "",
        fighter.sword().chain_step,
        fighter.sword().swing_count
    );
    ImGui::Text(
        "Strike: %s%s%s, charge %.2f s",
        strike_name(fighter.sword().strike),
        fighter.sword().charging ? ", CHARGING" : "",
        fighter.sword().is_charge_ready() ? ", READY" : "",
        fighter.sword().charging ? fighter.sword().charge_seconds : 0.0f
    );
    ImGui::Text(
        "Strikes: charges %u, heavy %u, whirls %u, pommels %u",
        fighter.sword().charge_count,
        fighter.sword().heavy_strike_count,
        fighter.sword().whirl_count,
        fighter.sword().pommel_count
    );
    ImGui::Text(
        "Shield: %s%s%s, blocked %u, broken %u",
        fighter.hands().has_shield() ? "equipped" : "none",
        fighter.locomotion().in_stance ? ", STANCE" : "",
        fighter.shield().guarding ? ", GUARD" : "",
        fighter.shield().blocked_hits,
        fighter.shield().guard_breaks
    );
    ImGui::Text(
        "Hits taken: %u%s", fighter.status().staggers, fighter.status().dead ? ", DEAD" : ""
    );
    const auto& arrows = world.system<game::projectile_system>();
    ImGui::Text(
        "Bow: %s%s, %s, draw %.0f%%, power %.0f%%, loosed %u",
        fighter.hands().has_bow() ? "equipped" : "none",
        fighter.bow().aiming ? ", AIM" : "",
        bow_phase_name(fighter.bow().phase),
        fighter.bow().draw_share * 100.0f,
        fighter.bow().shot_power * 100.0f,
        fighter.bow().arrows_loosed
    );
    const auto weapon = fighter.hands().get_item_entity(game::hand_side::right);
    if (const auto* blade = world.try_get<game::strike_component>(weapon)) {
        ImGui::Text(
            "Blade: touched %u, last %s%s",
            blade->touch_count,
            zone_name(blade->last_zone),
            blade->open ? ", OPEN" : ""
        );
    }
    for (const auto& hit : world.tick_events<game::projectile_hit>(arrow_cursor)) {
        last_arrow_zone = hit.zone;
    }
    ImGui::Text("Arrow: last struck %s", zone_name(last_arrow_zone));
    ImGui::Text(
        "Arrows: flying %u, stuck %zu, in bodies %u",
        arrows.get_flying_count(),
        arrows.get_stuck_count(),
        arrows.get_entity_hit_count()
    );
    ImGui::Text(
        "Feet: twist %+.0f / %+.0f deg%s%s, turn steps %u",
        fighter.pose().foot_twist_degrees(0),
        fighter.pose().foot_twist_degrees(1),
        fighter.pose().is_foot_stepping(0) ? ", LEFT STEP" : "",
        fighter.pose().is_foot_stepping(1) ? ", RIGHT STEP" : "",
        fighter.pose().turn_steps
    );
    ImGui::Text(
        "Landings: soft %u, hard %u, model above the body %.1f%s",
        fighter.locomotion().soft_landings,
        fighter.locomotion().hard_landings,
        fighter.pose().model_lift,
        fighter.status().body_locked ? ", LOCKED" : ""
    );
    ImGui::Text(
        "Dodge: stamina %.0f/%.0f, rest %.2f s, dodges %u%s%s",
        fighter.stamina().stamina,
        game::fighter_tuning{world}.stamina().most(),
        fighter.stamina().rest_left,
        fighter.dodge().count,
        fighter.dodge().is_rolling() ?
            ", ROLL" :
            fighter.dodge().is_dashing() ?
            ", DASH" :
            "",
        fighter.dodge().invulnerable ? ", IFRAME" : ""
    );

    const auto& machines = world.get<ecs::animation_fsm_component>(player);
    for (std::size_t i = 0; i < machines.machine_count(); ++i) {
        ImGui::Text("Layer %zu: %s", i, machines.machines[i].get_current_state().c_str());
    }
}

// см. docs/architecture/world.md#резидентность
auto render_loading(
    const gfx::engine& engine
) -> void {
    const auto& status = engine.get_world().system<ecs::world_grid_system>().status();
    if (!status.has_viewers || !engine.is_world_loading()) {
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(
            viewport->WorkPos.x + (viewport->WorkSize.x * 0.5f),
            viewport->WorkPos.y + (viewport->WorkSize.y * 0.5f)
        ),
        ImGuiCond_Always,
        ImVec2(0.5f, 0.5f)
    );
    ImGui::SetNextWindowBgAlpha(0.7f);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    ImGui::Begin("loading", nullptr, flags);
    ImGui::TextUnformatted("Loading the world around you");
    ImGui::ProgressBar(status.progress(), ImVec2(240.0f, 0.0f));
    ImGui::End();
}

}  // namespace

auto register_debug_panels(
    gfx::engine& engine,
    ecs::entity player,
    client::third_person_camera_controller& camera_controller,
    gfx::day_night_cycle& day_night
) -> void {
    auto& tool  = engine.get_debug_tool();
    auto& world = engine.get_world();
    tool.set_tracked_position("player", [&world, player]() -> std::optional<vec3f> {
        if (const auto* placed = world.try_get<ecs::transform_component>(player)) {
            return placed->get_position();
        }
        return std::nullopt;
    });
    const game::fighter_tuning tuning{world};
    const std::string menu{game_menu};

    tool.add_panel(menu, "Run", [sliders = run_sliders(tuning)] { render_sliders(sliders); });
    tool.add_panel(menu, "Lean and head", [sliders = lean_sliders(tuning)] {
        render_sliders(sliders);
    });
    tool.add_panel(menu, "Jump", [&world, sliders = jump_sliders(tuning)] {
        render_gravity(world);
        render_sliders(sliders);
    });
    tool.add_panel(menu, "Things", [&world, sliders = things_sliders(world)] {
        render_things_report(world);
        render_sliders(sliders, false);
        render_substeps(world);
    });
    tool.add_panel(menu, "Strike", [sliders = strike_sliders(tuning)] { render_sliders(sliders); });
    tool.add_panel(menu, "Guard", [sliders = guard_sliders(tuning)] { render_sliders(sliders); });
    tool.add_panel(menu, "Hits", [sliders = hits_sliders(world)] {
        ImGui::TextDisabled("F2 shows the boxes: the striking one is purple, red while it cuts");
        ImGui::TextDisabled("The boxes themselves are drawn in Sculptor, on the item's node");
        render_sliders(sliders);
    });
    tool.add_panel(menu, "Impact", [&world, sliders = impact_sliders(world)] {
        render_flash_color(world);
        if (render_sliders(sliders)) {
            world.system<client::presentation_impact_system>().tuning().flash_color =
                client::presentation_impact_tuning{}.flash_color;
        }
    });
    tool.add_panel(menu, "Dodge", [tuning, sliders = dodge_sliders(tuning)] {
        render_dodge_kind(tuning);
        if (render_sliders(sliders)) {
            tuning.dodge().dodge      = game::dodge_tuning{}.dodge;
            tuning.stamina().segments = game::stamina_tuning{}.segments;
        }
    });
    tool.add_panel(
        menu, "Camera", [&camera_controller, sliders = camera_sliders(camera_controller)] {
            render_sliders(sliders, false);
            ImGui::Text("arm now: %.1f", camera_controller.get_actual_arm_length());
        }
    );
    tool.add_panel(
        menu, "Bow", [&world, player, sliders = bow_sliders(world, tuning, camera_controller)] {
            render_arrow_count(world, player);
            render_stuck_limit(world);
            if (render_sliders(sliders)) {
                world.system<game::projectile_system>().tuning().stuck_limit =
                    game::projectile_tuning{}.stuck_limit;
            }
        }
    );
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
    tool.add_panel(menu, "Pockets", [&world, player] {
        const auto* outfit = world.try_get<game::outfit_component>(player);
        if (outfit == nullptr) {
            return;
        }
        auto open = static_cast<int32>(outfit->open_pockets);
        if (ImGui::SliderInt(
                "open", &open, 1, static_cast<int32>(game::outfit_component::pocket_count)
            )) {
            world.system<game::outfit_system>().open_pockets(
                player, static_cast<std::size_t>(open)
            );
        }
        if (ImGui::Button("lay backpacks")) {
            lay_backpacks(world, player);
        }
    });
}

auto render_debug_hud(
    const gfx::engine& engine,
    std::span<const debug_key> keys,
    bool mouse_captured,
    float32 ground_built_share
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

    constexpr ImGuiWindowFlags window_flags = ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing;

    render_loading(engine);
    ImGui::Begin("Arena", nullptr, window_flags);
    ImGui::TextDisabled("Esc   menu");
    ImGui::TextDisabled("Tab   gear");
    ImGui::TextDisabled("Shift sprint");
    ImGui::TextDisabled("Ctrl  dodge");
    ImGui::TextDisabled("F     pick up, open");
    ImGui::TextDisabled("Q E R abilities");
    ImGui::TextDisabled("Z     class ability");
    ImGui::TextDisabled("C     compass");
    ImGui::TextDisabled("1-4   pockets");
    ImGui::Separator();
    for (const debug_key& one : keys) {
        const std::string line = one.state ?
            std::format("{:<3} {} ({})", one.name, one.label, one.state() ? "on" : "off") :
            std::format("{:<3} {}", one.name, one.label);
        ImGui::TextDisabled("%s", line.c_str());
    }
    ImGui::TextDisabled("Debug Tool > %.*s", static_cast<int>(game_menu.size()), game_menu.data());
    ImGui::Separator();

    if (ground_built_share < 1.0f) {
        ImGui::ProgressBar(ground_built_share, ImVec2(260.0f, 0.0f), "building the ground");
    }
    ImGui::End();
}

}  // namespace vw::arena
