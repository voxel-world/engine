export module vw.world:components.transform;

import std;

import vw.core;
import vw.ecs;
import :spatial;

export namespace vw::ecs {

class animation_fsm_system;
class animation_system;
class character_controller_system;
class hierarchy_system;
class light_system;
class model_system;
class physics_system;
class socket_system;
class spatial_system;
class transform_system;
class world_grid_system;

struct shown_transform final {};

struct transform_component final {
    [[nodiscard]] auto get_local_matrix() const -> mat4f {
        if (local_dirty_) {
            local_matrix_ = transform_.calc_matrix();
            local_dirty_  = false;
        }
        return local_matrix_;
    }

    [[nodiscard]] auto get_world_matrix() const -> mat4f {
        return world_matrix_;
    }

    [[nodiscard]] auto get_transform() const -> const transform& {
        return transform_;
    }

    [[nodiscard]] auto get_position() const -> const vec3f& {
        return transform_.get_position();
    }

    [[nodiscard]] auto get_rotation() const -> const quat& {
        return transform_.get_rotation();
    }

    [[nodiscard]] auto get_rotation_euler() const -> vec3f {
        return transform_.get_rotation_euler();
    }

    [[nodiscard]] auto get_scale() const -> const vec3f& {
        return transform_.get_scale();
    }

    // см. docs/ENGINE.md#положение-для-показа
    [[nodiscard]] auto get_shown_matrix() const -> const mat4f& {
        return shown_matrix_;
    }

    [[nodiscard]] auto get_shown_position() const -> vec3f {
        return shown_matrix_ * vec3f{0.0F, 0.0F, 0.0F};
    }

private:
    friend class hierarchy_system;
    friend class transform_system;

    transform transform_;
    transform prior_;
    uint64 prior_tick_ = 0;
    uint64 snap_tick_  = 0;

    mutable mat4f local_matrix_;
    mutable bool local_dirty_ = true;

    mutable mat4f world_matrix_;
    mutable bool world_dirty_ = true;

    mat4f shown_matrix_ = math::identity_matrix();
    uint32 shown_stamp_ = 0;

    uint32 subtree_stamp_ = 0;
};

struct hierarchy_component final {
    [[nodiscard]] auto has_parent() const -> bool {
        return parent_.is_valid();
    }

    [[nodiscard]] auto get_parent() const -> entity {
        return parent_;
    }

    [[nodiscard]] auto has_child(entity child) const -> bool {
        return std::ranges::contains(children_, child);
    }

    [[nodiscard]] auto get_children() const -> const std::vector<entity>& {
        return children_;
    }

private:
    friend class hierarchy_system;
    friend class transform_system;

    entity parent_;
    std::vector<entity> children_;
};

}  // namespace vw::ecs
