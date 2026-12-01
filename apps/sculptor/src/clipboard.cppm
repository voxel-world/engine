export module vw.sculptor.clipboard;

import std;
import vw.core;

export namespace vw::sculptor {
struct voxel_clip {
    vec3i size;
    std::vector<voxel> voxels;
    vec3f corner_from_pivot;
    std::vector<voxel_state> states;
    int32 world_units_per_voxel = 1;

    [[nodiscard]] auto empty() const -> bool {
        return voxels.empty();
    }

    [[nodiscard]] auto at(
        vec3i pos
    ) const -> voxel {
        return voxels[index_of(pos)];
    }

    [[nodiscard]] auto state_at(
        vec3i pos
    ) const -> voxel_state {
        return states.empty() ? voxel_state{} : states[index_of(pos)];
    }

    [[nodiscard]] auto index_of(
        vec3i pos
    ) const -> std::size_t {
        return static_cast<std::size_t>(pos.x + (pos.y * size.x) + (pos.z * size.x * size.y));
    }
};
enum class paste_mode : uint8 { keep_air, replace };
enum class fill_scope : uint8 { every_cell, solid_only };
[[nodiscard]] auto clamped(const content::voxel_bounds& region, vec3i size)
    -> std::optional<content::voxel_bounds>;
[[nodiscard]] auto copied(content::model_view source, const content::voxel_bounds& region)
    -> voxel_clip;
[[nodiscard]] auto erased(content::model_view source, const content::voxel_bounds& region)
    -> std::expected<content::model_draft, content::model_error>;
[[nodiscard]] auto filled(
    content::model_view source, const content::voxel_bounds& region, voxel value, fill_scope scope
) -> std::expected<content::model_draft, content::model_error>;
[[nodiscard]] auto occupied_bounds(const voxel_clip& clip) -> std::optional<content::voxel_bounds>;
[[nodiscard]] auto paste_origin(content::model_view target, const voxel_clip& clip) -> vec3i;
[[nodiscard]] auto pasted(
    content::model_view target, const voxel_clip& clip, vec3i origin, paste_mode mode
) -> std::expected<content::model_draft, content::model_error>;
[[nodiscard]] auto reoriented(const voxel_clip& source, const content::voxel_orientation& how)
    -> voxel_clip;
}  // namespace vw::sculptor
