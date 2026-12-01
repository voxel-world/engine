export module vw.world:components.model;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :spatial;
import :components.transform;

export namespace vw::ecs {

class animation_fsm_system;
class animation_system;
class hierarchy_system;
class light_system;
class model_system;
class physics_system;
class socket_system;
class spatial_system;
class transform_system;
class world_grid_system;

enum class model_instance_mode : uint8 { library_default, static_instance, editable_instance };

struct model_component final {
    [[nodiscard]] auto read() const -> ::vw::content::model_view {
        return handle.read().value_or(::vw::content::model_view{});
    }

    [[nodiscard]] auto has_model() const -> bool {
        return handle.valid();
    }

    [[nodiscard]] auto size() const -> vec3i {
        const auto view = handle.read();
        return view ? view->size() : vec3i{};
    }

    [[nodiscard]] auto get_pivot() const -> vec3f {
        const auto view = handle.read();
        return view ? view->pivot() : vec3f{};
    }

    ::vw::content::model handle;
    ::vw::content::asset_ref source;
    bool visible = true;
};

struct model_bounds_component final {
    using written_by = model_system;

    spatial::aabb local_bounds{};
    spatial::aabb raw_tick_bounds{};
    spatial::aabb tick_bounds{};
    spatial::aabb shown_bounds{};
    bool valid      = false;
    uint64 revision = 0;
};

struct flash_component final {
    using written_by = model_system;

    [[nodiscard]] auto get_strength() const -> float32 {
        return static_cast<float32>(level) / 255.0f;
    }

    [[nodiscard]] auto packed() const -> float32 {
        return static_cast<float32>(color.value) + static_cast<float32>(level) / 256.0f;
    }

    color_id color;
    uint8 level = 0;
};

[[nodiscard]] inline auto model_matrix(
    const mat4f& placed, const model_component& model_comp
) -> mat4f {
    return placed * math::translation_matrix(-model_comp.get_pivot());
}

}  // namespace vw::ecs
