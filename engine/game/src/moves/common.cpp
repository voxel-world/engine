module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

// см. docs/ENGINE.md#общее-у-приёмов
auto swing_track::hear(
    std::string_view event
) -> void {
    if (event == "control.lock") {
        started = true;
    } else if (event == "control.unlock") {
        end();
    } else if (event == "hit.start" && swinging) {
        hit_window = true;
    } else if (event == "hit.end") {
        hit_window = false;
    } else if (event == "cancel.ok" && swinging) {
        cancel_open = true;
    }
}

auto swing_track::outlived(
    bool action_playing
) -> bool {
    if (!swinging) {
        return false;
    }
    started = started || action_playing;
    return (started && !action_playing) || seconds > longest_swing_seconds;
}

auto move_context_of(
    ecs::world& w, ecs::entity fighter, const control_component& input
) -> move_context {
    const auto& layers = w.get<ecs::animation_player_component>(fighter);
    const auto* dodge  = w.try_get<dodge_component>(fighter);
    return {
        .frame    = &input.get_frame(),
        .heading  = heading_of(input.get_frame()),
        .status   = &w.get<body_status_component>(fighter),
        .moving   = &w.get<locomotion_component>(fighter),
        .orders   = &w.edit<body_orders_component>(fighter),
        .drive    = &w.system<body_drive_system>().tuning(),
        .dodging  = dodge != nullptr && dodge->is_mid_dodge(),
        .dodge_started  = dodge != nullptr && dodge->has_just_started(),
        .action_playing = layers.has_layer(humanoid_action_layer) &&
            layers.get_layer(humanoid_action_layer).is_active(),
    };
}

}  // namespace vw::game
