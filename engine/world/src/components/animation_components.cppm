export module vw.world:components.animation;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :spatial;

export namespace vw::ecs {

class animation_system;

struct animation_machines_component final {
    auto remove(std::size_t index) -> void;
    auto move(std::size_t from, std::size_t to) -> void;

    std::vector<::vw::content::asset_ref> sources;
};

struct rig_component final {
    std::string name;
};

struct animation_target_component final {
    std::string name;
    transform rest;
};

struct pose_adjustment_component final {
    quat rotation{0.0F, 0.0F, 0.0F, 1.0F};
    vec3f translation{0.0F, 0.0F, 0.0F};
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
        return layers.size();
    }

    [[nodiscard]] auto has_layer(
        std::size_t index
    ) const -> bool {
        return index < layers.size();
    }

    [[nodiscard]] auto layer(
        std::size_t index
    ) const -> const ::vw::content::animation_layer& {
        return layers[index];
    }

    auto layer(
        std::size_t index
    ) -> ::vw::content::animation_layer& {
        add_layer(index);
        return layers[index];
    }

    auto add_layer(
        std::size_t index
    ) -> void {
        if (index >= layers.size()) {
            layers.resize(index + 1);
        }
    }

    [[nodiscard]] auto is_any_playing() const -> bool {
        return std::ranges::any_of(layers, [](const auto& one) { return one.is_active(); });
    }

    std::vector<::vw::content::animation_layer> layers;
    float32 time_scale = 1.0f;
};

struct animation_events_component final {
    using written_by = animation_system;

    std::vector<fired_animation_event> fired;
};

struct animation_fsm_component final {
    using trigger_set      = ::vw::content::animation_fsm::trigger_set;
    using pinned_parameter = std::pair<std::string, float32>;

    [[nodiscard]] auto machine_count() const -> std::size_t {
        return machines.size();
    }

    [[nodiscard]] auto is_pinned(
        std::string_view name
    ) const -> bool {
        return std::ranges::any_of(pinned, [name](const pinned_parameter& one) {
            return one.first == name;
        });
    }

    auto add_machine(std::size_t index, ::vw::content::animation_fsm machine) -> void;
    auto fire_trigger(std::string_view name) -> void;
    auto set_parameter(std::string_view name, float32 value) -> void;
    auto declare_parameters(const ::vw::content::voxf_data& data) -> void;
    auto pin_parameter(std::string_view name, float32 value) -> void;
    auto unpin_parameter(std::string_view name) -> void;
    auto unpin_all_parameters() -> void;

    std::vector<::vw::content::animation_fsm> machines;
    trigger_set triggers;
    ::vw::content::fsm_blackboard board;
    std::vector<::vw::content::animation_parameter> declared;
    std::vector<pinned_parameter> pinned;
};

}  // namespace vw::ecs
