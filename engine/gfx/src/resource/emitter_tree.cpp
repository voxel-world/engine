module vw.gfx;

import std;
import vw.core;

namespace vw::gfx {
namespace {

constexpr float32 full_emission = 255.0F;

constexpr auto level_offset(
    uint32 level
) -> uint32 {
    uint32 offset = 0;
    for (uint32 below = 0; below < level; ++below) {
        const auto cells = static_cast<uint32>(emitter_level_cells(below));
        offset += cells * cells * cells;
    }
    return offset;
}

constexpr uint32 cluster_total = level_offset(emitter_level_count);

auto cell_index(
    vec3i cell, int32 side
) -> uint32 {
    return static_cast<uint32>(cell.x + (side * (cell.y + (side * cell.z))));
}

struct open_faces {
    vec3i facing{};
    uint32 count = 0;
};

auto open_faces_of(
    vw::content::model_view voxels, vec3i cell, const emitter_neighbours& beside
) -> open_faces {
    open_faces found;
    for (const spatial::cube::face face : spatial::cube::faces) {
        const vec3i step   = spatial::cube::normal_offset(face);
        const vec3i next   = cell + step;
        const bool outside = next.x < 0 || next.y < 0 || next.z < 0 ||
            next.x >= emitter_chunk_side || next.y >= emitter_chunk_side ||
            next.z >= emitter_chunk_side;

        bool open = false;
        if (!outside) {
            open = voxels.voxel_at(next).is_empty();
        } else {
            const vw::content::face_occupancy* across = beside[face];
            const vec2i on_plane = spatial::cube::project_onto_face_plane(face, cell);
            open                 = across == nullptr || !across->test(on_plane.x, on_plane.y);
        }
        if (open) {
            found.facing = found.facing + step;
            ++found.count;
        }
    }
    return found;
}

auto make_border_pages() -> emitter_page_mask {
    emitter_page_mask border;
    constexpr int32 last = emitter_pages_side - 1;
    for (int32 z = 0; z < emitter_pages_side; ++z) {
        for (int32 y = 0; y < emitter_pages_side; ++y) {
            for (int32 x = 0; x < emitter_pages_side; ++x) {
                if (x == 0 || y == 0 || z == 0 || x == last || y == last || z == last) {
                    border.set(emitter_page_index({x, y, z}));
                }
            }
        }
    }
    return border;
}

template <typename Value>
auto same_channel(
    const vw::content::voxel_channel_view<Value>& before,
    const vw::content::voxel_channel_view<Value>& after
) -> bool {
    if (before.is_uniform() || after.is_uniform()) {
        return before.is_uniform() && after.is_uniform() && before.uniform == after.uniform;
    }
    return before.dense.data() == after.dense.data();
}

}  // namespace

auto emitter_cluster::density() const -> float32 {
    const vec3i size = high - low;
    const auto volume =
        static_cast<float32>(size.x) * static_cast<float32>(size.y) * static_cast<float32>(size.z);
    return volume > 0.0F ? static_cast<float32>(voxels) / volume : 0.0F;
}

auto emitter_cluster::emission_point() const -> vec3f {
    const vec3f middle = centre();
    const float32 lean = math::length(facing);
    if (lean < 0.25F * power) {
        return middle;
    }

    const vec3f toward = facing * (1.0F / lean);
    float32 leaves     = std::numeric_limits<float32>::max();
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float32 along = toward[axis];
        if (std::abs(along) < 1.0e-6F) {
            continue;
        }
        const float32 wall =
            static_cast<float32>(along > 0.0F ? high[axis] : low[axis]) - middle[axis];
        leaves = std::min(leaves, wall / along);
    }
    return middle + (toward * (std::max(leaves, 0.0F) + 0.5F));
}

auto emitter_cluster::add_voxel(
    vec3i cell, uint8 level, vec3i open
) -> void {
    const vec3i next = cell + vec3i{1, 1, 1};
    if (voxels == 0) {
        low  = cell;
        high = next;
    } else {
        low  = {std::min(low.x, cell.x), std::min(low.y, cell.y), std::min(low.z, cell.z)};
        high = {std::max(high.x, next.x), std::max(high.y, next.y), std::max(high.z, next.z)};
    }

    const float32 strength = static_cast<float32>(level) / full_emission;
    const vec3f middle{
        static_cast<float32>(cell.x) + 0.5F,
        static_cast<float32>(cell.y) + 0.5F,
        static_cast<float32>(cell.z) + 0.5F,
    };
    weighted = weighted + (middle * strength);
    facing   = facing +
        (vec3f{
             static_cast<float32>(open.x),
             static_cast<float32>(open.y),
             static_cast<float32>(open.z)
         } *
         strength);
    power     = power + strength;
    brightest = std::max(brightest, level);
    ++voxels;
}

auto emitter_cluster::merge(
    const emitter_cluster& other
) -> void {
    if (other.empty()) {
        return;
    }
    if (empty()) {
        *this = other;
        return;
    }

    low = {
        std::min(low.x, other.low.x), std::min(low.y, other.low.y), std::min(low.z, other.low.z)
    };
    high = {
        std::max(high.x, other.high.x),
        std::max(high.y, other.high.y),
        std::max(high.z, other.high.z)
    };
    weighted  = weighted + other.weighted;
    facing    = facing + other.facing;
    power     = power + other.power;
    brightest = std::max(brightest, other.brightest);
    voxels += other.voxels;
}

auto emitter_border_pages() -> const emitter_page_mask& {
    static const emitter_page_mask border = make_border_pages();
    return border;
}

auto emitter_changed_pages(
    vw::content::model_view before, vw::content::model_view after
) -> emitter_page_mask {
    emitter_page_mask changed;
    const vec3i whole{emitter_chunk_side, emitter_chunk_side, emitter_chunk_side};
    if (before.size() != whole || after.size() != whole) {
        changed.set();
        return changed;
    }

    for (int32 z = 0; z < emitter_pages_side; ++z) {
        for (int32 y = 0; y < emitter_pages_side; ++y) {
            for (int32 x = 0; x < emitter_pages_side; ++x) {
                const vec3i page{x, y, z};
                const auto old_page = before.page_at(page);
                const auto new_page = after.page_at(page);
                if (same_channel(old_page.colors, new_page.colors) &&
                    same_channel(old_page.materials, new_page.materials)) {
                    continue;
                }

                changed.set(emitter_page_index(page));
                for (const spatial::cube::face face : spatial::cube::faces) {
                    const vec3i next  = page + spatial::cube::normal_offset(face);
                    const bool inside = next.x >= 0 && next.y >= 0 && next.z >= 0 &&
                        next.x < emitter_pages_side && next.y < emitter_pages_side &&
                        next.z < emitter_pages_side;
                    if (inside) {
                        changed.set(emitter_page_index(next));
                    }
                }
            }
        }
    }
    return changed;
}

emitter_tree::emitter_tree() : clusters_(cluster_total) {}

auto emitter_tree::rebuild(
    vw::content::model_view voxels,
    const material_levels& emission,
    const emitter_neighbours& beside,
    const emitter_page_mask& pages
) -> uint32 {
    const vec3i size = voxels.size();
    if (size.x != emitter_chunk_side || size.y != emitter_chunk_side ||
        size.z != emitter_chunk_side) {
        std::ranges::fill(clusters_, emitter_cluster{});
        counts_ = {};
        return 0;
    }

    uint32 scanned = 0;
    for (int32 z = 0; z < emitter_pages_side; ++z) {
        for (int32 y = 0; y < emitter_pages_side; ++y) {
            for (int32 x = 0; x < emitter_pages_side; ++x) {
                if (pages.test(emitter_page_index({x, y, z}))) {
                    scan_page_(voxels, emission, beside, {x, y, z});
                    ++scanned;
                }
            }
        }
    }

    gather_levels_();
    return scanned;
}

auto emitter_tree::level(
    uint32 index
) const -> std::span<const emitter_cluster> {
    const auto cells = static_cast<std::size_t>(emitter_level_cells(index));
    return std::span{clusters_}.subspan(level_offset(index), cells * cells * cells);
}

auto emitter_tree::count(
    uint32 index
) const -> uint32 {
    return counts_[index];
}

auto emitter_tree::scan_page_(
    vw::content::model_view voxels,
    const material_levels& emission,
    const emitter_neighbours& beside,
    vec3i page
) -> void {
    emitter_cluster& cluster = clusters_[emitter_page_index(page)];
    cluster                  = {};

    const auto view      = voxels.page_at(page);
    const auto materials = view.materials;
    if (materials.is_uniform() && emission[materials.uniform.value] == 0) {
        return;
    }

    for (int32 lz = 0; lz < emitter_page_side; ++lz) {
        for (int32 ly = 0; ly < emitter_page_side; ++ly) {
            for (int32 lx = 0; lx < emitter_page_side; ++lx) {
                const uint32 local = vw::content::voxel_page_local_index(lx, ly, lz);
                const material_id held =
                    materials.is_uniform() ? materials.uniform : materials.dense[local];
                const uint8 level = emission[held.value];
                if (level == 0) {
                    continue;
                }

                const color_id color =
                    view.colors.is_uniform() ? view.colors.uniform : view.colors.dense[local];
                if (color.is_empty()) {
                    continue;
                }

                const vec3i cell      = (page * emitter_page_side) + vec3i{lx, ly, lz};
                const open_faces open = open_faces_of(voxels, cell, beside);
                if (open.count > 0) {
                    cluster.add_voxel(cell, level, open.facing);
                }
            }
        }
    }
}

auto emitter_tree::gather_levels_() -> void {
    counts_[0] = static_cast<uint32>(std::ranges::count_if(level(0), [](const emitter_cluster& c) {
        return !c.empty();
    }));

    for (uint32 upper = 1; upper < emitter_level_count; ++upper) {
        const int32 side       = emitter_level_cells(upper);
        const int32 below_side = emitter_level_cells(upper - 1);
        const uint32 below     = level_offset(upper - 1);
        const uint32 here      = level_offset(upper);

        uint32 filled = 0;
        for (int32 z = 0; z < side; ++z) {
            for (int32 y = 0; y < side; ++y) {
                for (int32 x = 0; x < side; ++x) {
                    emitter_cluster joined;
                    for (int32 child = 0; child < 8; ++child) {
                        const vec3i at =
                            (vec3i{x, y, z} * 2) + vec3i{child & 1, (child >> 1) & 1, child >> 2};
                        joined.merge(clusters_[below + cell_index(at, below_side)]);
                    }
                    clusters_[here + cell_index({x, y, z}, side)] = joined;
                    if (!joined.empty()) {
                        ++filled;
                    }
                }
            }
        }
        counts_[upper] = filled;
    }
}

}  // namespace vw::gfx
