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
    [[nodiscard]] auto reference() const -> ::vw::content::model_ref {
        return resource.reference();
    }

    [[nodiscard]] auto read() const -> ::vw::content::content_read_view {
        return resource.read();
    }

    [[nodiscard]] auto has_model() const -> bool {
        return resource.valid();
    }

    [[nodiscard]] auto get_color(
        int32 x, int32 y, int32 z
    ) const -> color_id {
        return resource.read().get_color(x, y, z);
    }

    [[nodiscard]] auto get_color(
        vec3i pos
    ) const -> color_id {
        return resource.read().get_color(pos);
    }

    [[nodiscard]] auto is_empty(
        int32 x, int32 y, int32 z
    ) const -> bool {
        return resource.read().is_empty(x, y, z);
    }

    [[nodiscard]] auto is_empty(
        vec3i pos
    ) const -> bool {
        return resource.read().is_empty(pos);
    }

    [[nodiscard]] auto width() const -> int32 {
        return resource.read().width();
    }

    [[nodiscard]] auto height() const -> int32 {
        return resource.read().height();
    }

    [[nodiscard]] auto depth() const -> int32 {
        return resource.read().depth();
    }

    [[nodiscard]] auto size() const -> vec3i {
        return resource.read().size();
    }

    [[nodiscard]] auto get_identity() const -> ::vw::content::model_identity {
        return resource.identity();
    }

    [[nodiscard]] auto get_pivot() const -> vec3f {
        return resource ? resource.read().pivot() : vec3f{};
    }

    template <typename T>
        requires std::same_as<std::remove_cvref_t<T>, ::vw::content::model_resource>
    auto set_model(
        T&& placed
    ) -> void {
        resource = std::forward<T>(placed);
    }

    auto set_model(
        std::shared_ptr<::vw::content::model> placed
    ) -> void {
        resource = ::vw::content::legacy_model_resource(std::move(placed));
    }

    auto set_model(
        std::shared_ptr<::vw::content::model> placed, const ::vw::content::asset_ref& from
    ) -> void {
        source = from;
        set_model(std::move(placed));
    }

    auto set_voxel(
        vec3i at, voxel v
    ) -> void {
        if (resource) {
            resource.edit().set_voxel(at, v);
        }
    }

    auto set_voxel(
        int32 x, int32 y, int32 z, voxel v
    ) -> void {
        set_voxel(vec3i{x, y, z}, v);
    }

    auto fill(
        voxel v
    ) -> void {
        if (resource) {
            resource.edit().fill(v);
        }
    }

    auto set_pivot(
        const vec3f& pivot
    ) -> void {
        if (resource) {
            resource.edit().set_pivot(pivot);
        }
    }

    ::vw::content::model_resource resource;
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
