module vw.gfx;

import std;
import vw.core;

namespace vw::gfx {
namespace {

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

auto face_is_open(
    vw::content::model_view voxels,
    vec3i cell,
    spatial::cube::face face,
    const emitter_neighbours& beside
) -> bool {
    const vec3i next   = cell + spatial::cube::normal_offset(face);
    const bool outside = next.x < 0 || next.y < 0 || next.z < 0 || next.x >= emitter_chunk_side ||
        next.y >= emitter_chunk_side || next.z >= emitter_chunk_side;
    if (!outside) {
        return voxels.voxel_at(next).is_empty();
    }

    const vw::content::face_occupancy* across = beside[face];
    const vec2i on_plane                      = spatial::cube::project_onto_face_plane(face, cell);
    return across == nullptr || !across->test(on_plane.x, on_plane.y);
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

auto pack_emitter_face(
    const emitter_face& face
) -> uint32 {
    return static_cast<uint32>(face.cell.x) | (static_cast<uint32>(face.cell.y) << 6U) |
        (static_cast<uint32>(face.cell.z) << 12U) | (static_cast<uint32>(face.facing) << 18U) |
        (static_cast<uint32>(face.level) << 21U);
}

auto unpack_emitter_face(
    uint32 packed
) -> emitter_face {
    return {
        .cell =
            {static_cast<int32>(packed & 63U),
             static_cast<int32>((packed >> 6U) & 63U),
             static_cast<int32>((packed >> 12U) & 63U)},
        .facing = static_cast<spatial::cube::face>((packed >> 18U) & 7U),
        .level  = static_cast<uint8>((packed >> 21U) & 255U),
    };
}

auto emitter_cluster::total_power() const -> float32 {
    float32 sum = 0.0F;
    for (const float32 value : power) {
        sum += value;
    }
    return sum;
}

auto emitter_cluster::add_face(
    const emitter_face& face
) -> void {
    const vec3i next = face.cell + vec3i{1, 1, 1};
    if (faces == 0) {
        low  = face.cell;
        high = next;
    } else {
        low = {
            std::min(low.x, face.cell.x), std::min(low.y, face.cell.y), std::min(low.z, face.cell.z)
        };
        high = {std::max(high.x, next.x), std::max(high.y, next.y), std::max(high.z, next.z)};
    }

    power[static_cast<std::size_t>(face.facing)] +=
        static_cast<float32>(face.level) / full_emission;
    brightest = std::max(brightest, face.level);
    ++faces;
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
    for (std::size_t direction = 0; direction < power.size(); ++direction) {
        power[direction] += other.power[direction];
    }
    brightest = std::max(brightest, other.brightest);
    faces += other.faces;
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

emitter_tree::emitter_tree() : clusters_(cluster_total), faces_(emitter_page_count) {}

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
        for (std::vector<uint32>& page : faces_) {
            page.clear();
        }
        counts_     = {};
        face_count_ = 0;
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

auto emitter_tree::faces(
    uint32 page
) const -> std::span<const uint32> {
    return faces_[page];
}

auto emitter_tree::face_count() const -> uint32 {
    return face_count_;
}

auto emitter_tree::scan_page_(
    vw::content::model_view voxels,
    const material_levels& emission,
    const emitter_neighbours& beside,
    vec3i page
) -> void {
    const uint32 index       = emitter_page_index(page);
    emitter_cluster& cluster = clusters_[index];
    std::vector<uint32>& out = faces_[index];
    cluster                  = {};
    out.clear();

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

                const vec3i cell = (page * emitter_page_side) + vec3i{lx, ly, lz};
                bool lit         = false;
                for (const spatial::cube::face facing : spatial::cube::faces) {
                    if (!face_is_open(voxels, cell, facing, beside)) {
                        continue;
                    }
                    const emitter_face face{.cell = cell, .facing = facing, .level = level};
                    cluster.add_face(face);
                    out.push_back(pack_emitter_face(face));
                    lit = true;
                }
                if (lit) {
                    ++cluster.voxels;
                }
            }
        }
    }
}

auto emitter_tree::gather_levels_() -> void {
    counts_[0]  = static_cast<uint32>(std::ranges::count_if(level(0), [](const emitter_cluster& c) {
        return !c.empty();
    }));
    face_count_ = 0;
    for (const std::vector<uint32>& page : faces_) {
        face_count_ += static_cast<uint32>(page.size());
    }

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
