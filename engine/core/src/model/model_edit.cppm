export module vw.core:model.edit;

import std;

import :types;
import :vector;
import :voxel.colors;
import :voxel.catalog;
import :voxel.materials;
import :model;

export namespace vw::content {

struct voxel_bounds {
    vec3i min;
    vec3i max;

    [[nodiscard]] auto size() const -> vec3i {
        return vec3i{max.x - min.x + 1, max.y - min.y + 1, max.z - min.z + 1};
    }
};

enum class voxel_axis : uint8 { x, y, z };
struct voxel_orientation {
    std::array<voxel_axis, 3> source_axis{voxel_axis::x, voxel_axis::y, voxel_axis::z};
    std::array<bool, 3> flipped{};
    [[nodiscard]] auto operator==(const voxel_orientation&) const -> bool = default;
    [[nodiscard]] auto source_at(
        vec3i at, vec3i source_size
    ) const -> vec3i {
        vec3i from;
        for (std::size_t i = 0; i < 3; ++i) {
            const auto axis = static_cast<std::size_t>(source_axis[i]);
            from[axis]      = flipped[i] ? source_size[axis] - 1 - at[i] : at[i];
        }
        return from;
    }
};
[[nodiscard]] auto mirrored_orientation(voxel_axis axis) -> voxel_orientation;
[[nodiscard]] auto rotated_orientation(voxel_axis axis, int32 quarter_turns) -> voxel_orientation;

struct voxel_edit {
    vec3i position;
    voxel value;
};

[[nodiscard]] auto contains(vec3i size, vec3i position) -> bool;

}  // namespace vw::content
