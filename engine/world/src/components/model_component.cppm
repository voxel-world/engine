export module vw.world:components.model;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import :spatial;
import :components.transform;

export namespace vw::ecs {

class animation_fsm_system;
class animation_system;
class hierarchy_system;
class light_system;
class lod_system;
class model_system;
class physics_system;
class socket_system;
class spatial_system;
class transform_system;
class world_grid_system;

enum class model_instance_mode : uint8 { library_default, static_instance, editable_instance };

struct model_component final {
    [[nodiscard]] auto reference() const -> asset::model_ref {
        return resource.reference();
    }

    [[nodiscard]] auto read() const -> asset::content_read_view {
        return resource.read();
    }

    [[nodiscard]] auto has_model() const -> bool {
        return resource.valid();
    }

    [[nodiscard]] auto get_voxel(
        int32 x, int32 y, int32 z
    ) const -> voxel {
        return resource.read().get_voxel(x, y, z);
    }

    [[nodiscard]] auto get_voxel(
        vec3i pos
    ) const -> voxel {
        return resource.read().get_voxel(pos);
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

    [[nodiscard]] auto get_identity() const -> asset::model_identity {
        return resource.identity();
    }

    [[nodiscard]] auto get_pivot() const -> vec3f {
        return resource ? resource.read().pivot() : vec3f{};
    }

    template <typename T>
        requires std::same_as<std::remove_cvref_t<T>, asset::model_resource>
    auto set_model(
        T&& placed
    ) -> void {
        resource = std::forward<T>(placed);
    }

    auto set_model(
        std::shared_ptr<asset::model> placed
    ) -> void {
        resource = asset::legacy_model_resource(std::move(placed));
    }

    auto set_model(
        std::shared_ptr<asset::model> placed, const asset::asset_ref& from
    ) -> void {
        source = from;
        set_model(std::move(placed));
    }

    auto set_voxel(
        vec3i at, matter v
    ) -> void {
        if (resource) {
            resource.edit().set_voxel(at, v);
        }
    }

    auto set_voxel(
        int32 x, int32 y, int32 z, matter v
    ) -> void {
        set_voxel(vec3i{x, y, z}, v);
    }

    auto fill(
        matter v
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

    asset::model_resource resource;
    asset::asset_ref source;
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

// см. docs/architecture/lod.md#lod
struct lod_level_component final {
    using written_by = lod_system;

    uint32 level = 0;
};

// см. docs/architecture/render-diagnostics.md#занятость-и-диагностика-рендера
struct flash_component final {
    using written_by = model_system;

    [[nodiscard]] auto get_strength() const -> float32 {
        return static_cast<float32>(level) / 255.0f;
    }

    [[nodiscard]] auto packed() const -> float32 {
        return static_cast<float32>(color.value) + static_cast<float32>(level) / 256.0f;
    }

    voxel color;
    uint8 level = 0;
};

[[nodiscard]] inline auto model_matrix(
    const mat4f& placed, const model_component& model_comp
) -> mat4f {
    return placed * math::translation_matrix(-model_comp.get_pivot());
}

}  // namespace vw::ecs
