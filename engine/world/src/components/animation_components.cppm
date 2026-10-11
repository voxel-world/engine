export module vw.world:components.animation;

import std;

import vw.core;
import vw.asset;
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

struct animation_machines_component final {
    [[nodiscard]] auto get_sources() const -> std::span<const asset::asset_ref> {
        return sources_;
    }

private:
    friend class animation_fsm_system;

    std::vector<asset::asset_ref> sources_;
};

struct rig_component final {
    [[nodiscard]] auto get_name() const -> const std::string& {
        return rig_name_;
    }

private:
    friend class animation_system;

    std::string rig_name_;
};

struct animation_target_component final {
    [[nodiscard]] auto get_name() const -> const std::string& {
        return target_name_;
    }

    [[nodiscard]] auto get_rest_transform() const -> const transform& {
        return rest_transform_;
    }

private:
    friend class animation_system;

    std::string target_name_;
    transform rest_transform_;
};

struct pose_adjustment_component final {
    [[nodiscard]] auto get_rotation() const -> const quat& {
        return rotation_;
    }

    [[nodiscard]] auto get_translation() const -> const vec3f& {
        return translation_;
    }

private:
    friend class animation_system;

    quat rotation_{0.0F, 0.0F, 0.0F, 1.0F};
    vec3f translation_{0.0F, 0.0F, 0.0F};
};

struct fired_animation_event {
    std::size_t layer = 0;
    std::string clip;
    std::string name;
    std::string payload;

    [[nodiscard]] auto operator==(const fired_animation_event& other) const -> bool = default;
};

struct animation_player_component final {
    [[nodiscard]] auto layer_count() const -> std::size_t {
        return layers_.size();
    }

    [[nodiscard]] auto has_layer(std::size_t index) const -> bool {
        return index < layers_.size();
    }

    [[nodiscard]] auto get_layer(std::size_t index) const -> const asset::animation_layer& {
        return layers_[index];
    }

    [[nodiscard]] auto is_any_playing() const -> bool {
        return std::ranges::any_of(layers_, [](const auto& layer) { return layer.is_active(); });
    }

    [[nodiscard]] auto get_fired_events() const -> std::span<const fired_animation_event> {
        return fired_events_;
    }

    [[nodiscard]] auto get_time_scale() const -> float32 {
        return time_scale_;
    }

private:
    friend class animation_system;

    std::vector<asset::animation_layer> layers_;
    std::vector<fired_animation_event> fired_events_;
    float32 time_scale_ = 1.0f;
};

struct animation_fsm_component final {
    [[nodiscard]] auto machine_count() const -> std::size_t {
        return machines_.size();
    }

    [[nodiscard]] auto get_machine(std::size_t index) -> asset::animation_fsm& {
        return machines_[index];
    }

    [[nodiscard]] auto get_machine(std::size_t index) const -> const asset::animation_fsm& {
        return machines_[index];
    }

    [[nodiscard]] auto get_board() const -> const asset::fsm_blackboard& {
        return board_;
    }

    [[nodiscard]] auto get_declared_parameters() const -> std::span<const asset::voxf_param> {
        return declared_;
    }

    [[nodiscard]] auto is_pinned(std::string_view name) const -> bool {
        return std::ranges::any_of(pinned_, [name](const pinned_parameter& pinned) {
            return pinned.first == name;
        });
    }

private:
    friend class animation_fsm_system;

    using trigger_set      = asset::animation_fsm::trigger_set;
    using pinned_parameter = std::pair<std::string, float32>;

    std::vector<asset::animation_fsm> machines_;
    trigger_set triggers_;
    asset::fsm_blackboard board_;
    std::vector<asset::voxf_param> declared_;
    std::vector<pinned_parameter> pinned_;
};

}  // namespace vw::ecs
