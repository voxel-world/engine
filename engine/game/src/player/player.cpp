module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

local_player::local_player(
    ecs::world& w, ecs::entity body, third_person_camera_params camera
)
    : world_{&w}, body_{body}, camera_{w, camera} {
    world_->system<control_system>().control_locally(body_);
}

auto local_player::is_placed() const -> bool {
    return !world_->system<surface_placement_system>().is_waiting(body_);
}

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
auto local_player::update(
    float32 delta_time
) -> void {
    if (!is_placed()) {
        return;
    }
    auto& control = world_->system<control_system>();
    auto& mapper  = control.mapper();
    // см. docs/architecture/app-loop.md#цикл-приложений
    camera_.update(
        body_, control.shown_look_yaw_degrees(), control.shown_look_pitch_degrees(), mapper.take_zoom(),
        fighter_view{*world_, body_}.bow().aiming, delta_time
    );
    mapper.aim_from(camera_.get_pose().position);
    mapper.focus_on(world_->system<interaction_system>().focus_of(body_, mapper.peek_frame()));
}

auto local_player::respawn() -> void {
    world_->system<fighter_system>().revive(body_);
}

auto local_player::become(
    class_kind wanted
) -> void {
    world_->system<fighter_system>().become(body_, wanted);
}

}  // namespace vw::game
