export module vw.game:player;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :camera;
import :classes;

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
export namespace vw::game {

class local_player final {
public:
    local_player(ecs::world& w, ecs::entity body, third_person_camera_params camera = {});

    auto update(float32 delta_time) -> void;
    auto respawn() -> void;
    auto become(class_kind wanted) -> void;

    [[nodiscard]] auto body() const -> ecs::entity {
        return body_;
    }

    [[nodiscard]] auto is_placed() const -> bool;

    [[nodiscard]] auto camera() -> third_person_camera_controller& {
        return camera_;
    }

    [[nodiscard]] auto shown_pose() const -> const ecs::camera_pose& {
        return camera_.get_shown_pose();
    }

private:
    ecs::world* world_;
    ecs::entity body_;
    third_person_camera_controller camera_;
};

}  // namespace vw::game
