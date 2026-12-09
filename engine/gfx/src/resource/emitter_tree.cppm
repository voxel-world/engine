export module vw.gfx:resource.emitter_tree;

import std;

import vw.core;

export namespace vw::gfx {

inline constexpr int32 emitter_chunk_side = vw::content::voxel_occupancy::side;
inline constexpr int32 emitter_page_side  = vw::content::voxel_page_size;
inline constexpr int32 emitter_pages_side = emitter_chunk_side / emitter_page_side;
inline constexpr uint32 emitter_page_count =
    emitter_pages_side * emitter_pages_side * emitter_pages_side;
inline constexpr uint32 emitter_level_count = 4;

static_assert(emitter_pages_side == 1 << (emitter_level_count - 1));

using emitter_page_mask  = std::bitset<emitter_page_count>;
using emitter_neighbours = spatial::cube::per_face<const vw::content::face_occupancy*>;

inline constexpr uint32 emitter_directions = spatial::cube::face_count;
inline constexpr float32 full_emission     = light_range_max;

struct emitter_face {
    vec3i cell{};
    spatial::cube::face facing = spatial::cube::face::pos_x;
    uint8 level                = 0;

    auto operator==(const emitter_face&) const -> bool = default;
};

[[nodiscard]] auto pack_emitter_face(const emitter_face& face) -> uint32;
[[nodiscard]] auto unpack_emitter_face(uint32 packed) -> emitter_face;

struct emitter_cluster {
    vec3i low{};
    vec3i high{};
    std::array<float32, emitter_directions> power{};
    uint32 faces    = 0;
    uint32 voxels   = 0;
    uint8 brightest = 0;

    [[nodiscard]] auto empty() const -> bool {
        return faces == 0;
    }

    [[nodiscard]] auto total_power() const -> float32;

    auto add_face(const emitter_face& face) -> void;
    auto merge(const emitter_cluster& other) -> void;

    auto operator==(const emitter_cluster&) const -> bool = default;
};

[[nodiscard]] constexpr auto emitter_level_cells(
    uint32 level
) -> int32 {
    return emitter_pages_side >> level;
}

[[nodiscard]] constexpr auto emitter_page_index(
    vec3i page
) -> uint32 {
    return static_cast<uint32>(
        page.x + (emitter_pages_side * (page.y + (emitter_pages_side * page.z)))
    );
}

[[nodiscard]] auto emitter_border_pages() -> const emitter_page_mask&;

[[nodiscard]] auto emitter_changed_pages(
    vw::content::model_view before, vw::content::model_view after
) -> emitter_page_mask;

class emitter_tree {
public:
    emitter_tree();

    auto rebuild(
        vw::content::model_view voxels,
        const material_levels& emission,
        const emitter_neighbours& beside,
        const emitter_page_mask& pages
    ) -> uint32;

    [[nodiscard]] auto level(uint32 index) const -> std::span<const emitter_cluster>;
    [[nodiscard]] auto count(uint32 index) const -> uint32;
    [[nodiscard]] auto faces(uint32 page) const -> std::span<const uint32>;
    [[nodiscard]] auto face_count() const -> uint32;

    [[nodiscard]] auto empty() const -> bool {
        return count(emitter_level_count - 1) == 0;
    }

private:
    auto scan_page_(
        vw::content::model_view voxels,
        const material_levels& emission,
        const emitter_neighbours& beside,
        vec3i page
    ) -> void;
    auto gather_levels_() -> void;

    std::vector<emitter_cluster> clusters_;
    std::vector<std::vector<uint32>> faces_;
    std::array<uint32, emitter_level_count> counts_{};
    uint32 face_count_ = 0;
};

}  // namespace vw::gfx
