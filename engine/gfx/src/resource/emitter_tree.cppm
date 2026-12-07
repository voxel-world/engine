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

struct emitter_cluster {
    vec3i low{};
    vec3i high{};
    vec3f weighted{};
    vec3f facing{};
    float32 power   = 0.0F;
    uint32 voxels   = 0;
    uint8 brightest = 0;

    [[nodiscard]] auto empty() const -> bool {
        return voxels == 0;
    }

    [[nodiscard]] auto centre() const -> vec3f {
        return weighted * (1.0F / power);
    }

    [[nodiscard]] auto density() const -> float32;
    [[nodiscard]] auto emission_point() const -> vec3f;

    auto add_voxel(vec3i cell, uint8 level, vec3i open = {}) -> void;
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
    std::array<uint32, emitter_level_count> counts_{};
};

}  // namespace vw::gfx
