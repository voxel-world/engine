export module vw.core:model.area_lights;

import std;
import :types;
import :vector;
import :spatial.cube;
import :voxel.colors;
import :voxel.materials;
import :model.occupancy;
import :model.content;

export namespace vw::content {

inline constexpr uint32 area_light_limit = 128;
inline constexpr int32 area_light_block  = 16;

struct area_light {
    vec3i low{};
    vec3i size{};
    color_id color{};
    uint8 level      = 0;
    uint8 open_faces = 0;
    bool coarse      = false;
    uint32 voxels    = 0;

    [[nodiscard]] auto weight() const -> uint64 {
        return uint64{voxels} * level;
    }

    auto operator==(const area_light&) const -> bool = default;
};

struct area_light_overflow {
    uint32 boxes  = 0;
    uint32 coarse = 0;

    auto operator==(const area_light_overflow&) const -> bool = default;
};

class emitter_surface {
public:
    static constexpr int32 side       = voxel_occupancy::side;
    static constexpr int32 cell_count = side * side * side;

    using neighbour_faces = spatial::cube::per_face<const face_occupancy*>;

    emitter_surface();

    auto from_voxels(
        model_view view, const material_levels& emission, const neighbour_faces& beside
    ) -> void;

    auto put(vec3i cell, color_id color, uint8 level, uint8 open_faces) -> void;

    auto clear() -> void;

    [[nodiscard]] auto empty() const -> bool {
        return cells_.empty();
    }

    [[nodiscard]] auto cells() const -> std::span<const uint32> {
        return cells_;
    }

    [[nodiscard]] auto key_at(
        uint32 index
    ) const -> uint16 {
        return keys_[index];
    }

    [[nodiscard]] auto open_at(
        uint32 index
    ) const -> uint8 {
        return open_[index];
    }

    auto take(
        uint32 index
    ) -> void {
        keys_[index] = 0;
    }

    [[nodiscard]] static constexpr auto index_of(
        int32 x, int32 y, int32 z
    ) -> uint32 {
        return static_cast<uint32>(x + (side * (y + (side * z))));
    }

    [[nodiscard]] static constexpr auto key_of(
        color_id color, uint8 level
    ) -> uint16 {
        return static_cast<uint16>((uint32{color.value} << 4U) | (level & 0x0FU));
    }

private:
    std::vector<uint16> keys_;
    std::vector<uint8> open_;
    std::vector<uint32> cells_;
};

[[nodiscard]] auto merge_area_lights(
    emitter_surface& surface, uint32 limit, std::vector<area_light>& out
) -> area_light_overflow;

}  // namespace vw::content
