module vw.core;

import std;

namespace vw::content {
namespace {

constexpr int32 side         = emitter_surface::side;
constexpr int32 blocks_side  = side / area_light_block;
constexpr uint32 block_count = blocks_side * blocks_side * blocks_side;

auto cell_of(
    uint32 index
) -> vec3i {
    const auto at = static_cast<int32>(index);
    return {at % side, (at / side) % side, at / (side * side)};
}

auto open_faces_at(
    model_view view, vec3i cell, const emitter_surface::neighbour_faces& beside
) -> uint8 {
    uint8 open = 0;
    for (const spatial::cube::face face : spatial::cube::faces) {
        const vec3i next   = cell + spatial::cube::normal_offset(face);
        const bool outside = next.x < 0 || next.y < 0 || next.z < 0 || next.x >= side ||
            next.y >= side || next.z >= side;

        bool empty = true;
        if (!outside) {
            empty = view.voxel_at(next).is_empty();
        } else if (const face_occupancy* across = beside[face]; across != nullptr) {
            const vec2i on_plane = spatial::cube::project_onto_face_plane(face, cell);
            empty                = !across->test(on_plane.x, on_plane.y);
        }

        if (empty) {
            open |= static_cast<uint8>(1U << std::to_underlying(face));
        }
    }
    return open;
}

auto block_of(
    const area_light& light
) -> uint32 {
    const vec3i at = light.low / area_light_block;
    return static_cast<uint32>(at.x + (blocks_side * (at.y + (blocks_side * at.z))));
}

auto fold_into(
    area_light& block, const area_light& light, uint64& heaviest
) -> void {
    if (block.voxels == 0) {
        block        = light;
        block.coarse = true;
        heaviest     = light.weight();
        return;
    }

    const vec3i high = vec3i{
        std::max(block.low.x + block.size.x, light.low.x + light.size.x),
        std::max(block.low.y + block.size.y, light.low.y + light.size.y),
        std::max(block.low.z + block.size.z, light.low.z + light.size.z),
    };
    block.low = vec3i{
        std::min(block.low.x, light.low.x),
        std::min(block.low.y, light.low.y),
        std::min(block.low.z, light.low.z),
    };
    block.size  = high - block.low;
    block.level = std::max(block.level, light.level);
    block.open_faces |= light.open_faces;
    block.voxels += light.voxels;

    if (light.weight() > heaviest) {
        heaviest    = light.weight();
        block.color = light.color;
    }
}

auto heavier_first(
    std::vector<area_light>& lights
) -> void {
    std::ranges::stable_sort(lights, std::greater{}, [](const area_light& light) {
        return light.weight();
    });
}

}  // namespace

emitter_surface::emitter_surface() : keys_(cell_count, 0), open_(cell_count, 0) {}

auto emitter_surface::from_voxels(
    model_view view, const material_levels& emission, const neighbour_faces& beside
) -> void {
    clear();

    const vec3i size = view.size();
    if (size.x != side || size.y != side || size.z != side ||
        !detail::model_view_access::has_materials(view)) {
        return;
    }

    constexpr int32 pages = side / voxel_page_size;
    for (int32 pz = 0; pz < pages; ++pz) {
        for (int32 py = 0; py < pages; ++py) {
            for (int32 px = 0; px < pages; ++px) {
                const auto page      = view.page_at({px, py, pz});
                const auto materials = page.materials;
                if (materials.is_uniform() && emission[materials.uniform.value] == 0) {
                    continue;
                }

                for (int32 lz = 0; lz < voxel_page_size; ++lz) {
                    for (int32 ly = 0; ly < voxel_page_size; ++ly) {
                        for (int32 lx = 0; lx < voxel_page_size; ++lx) {
                            const uint32 local = voxel_page_local_index(lx, ly, lz);
                            const material_id held =
                                materials.is_uniform() ? materials.uniform : materials.dense[local];
                            const uint8 level = emission[held.value];
                            if (level == 0) {
                                continue;
                            }

                            const color_id color = page.colors.is_uniform() ?
                                page.colors.uniform :
                                page.colors.dense[local];
                            if (color.is_empty()) {
                                continue;
                            }

                            const vec3i cell{
                                (px * voxel_page_size) + lx,
                                (py * voxel_page_size) + ly,
                                (pz * voxel_page_size) + lz,
                            };
                            put(cell, color, level, open_faces_at(view, cell, beside));
                        }
                    }
                }
            }
        }
    }
}

auto emitter_surface::put(
    vec3i cell, color_id color, uint8 level, uint8 open_faces
) -> void {
    if (level == 0 || open_faces == 0) {
        return;
    }

    const uint32 index = index_of(cell.x, cell.y, cell.z);
    if (keys_[index] == 0) {
        cells_.push_back(index);
    }
    keys_[index] = key_of(color, level);
    open_[index] = open_faces;
}

auto emitter_surface::clear() -> void {
    for (const uint32 index : cells_) {
        keys_[index] = 0;
        open_[index] = 0;
    }
    cells_.clear();
}

auto merge_area_lights(
    emitter_surface& surface, uint32 limit, std::vector<area_light>& out
) -> area_light_overflow {
    out.clear();

    std::vector<uint32> order{surface.cells().begin(), surface.cells().end()};
    std::ranges::sort(order);

    const auto key_at = [&](int32 x, int32 y, int32 z) -> uint16 {
        return surface.key_at(emitter_surface::index_of(x, y, z));
    };

    for (const uint32 start : order) {
        const uint16 key = surface.key_at(start);
        if (key == 0) {
            continue;
        }

        const vec3i low = cell_of(start);

        int32 wide = 1;
        while (low.x + wide < side && key_at(low.x + wide, low.y, low.z) == key) {
            ++wide;
        }

        const auto row_matches = [&](int32 y, int32 z) -> bool {
            for (int32 x = low.x; x < low.x + wide; ++x) {
                if (key_at(x, y, z) != key) {
                    return false;
                }
            }
            return true;
        };

        int32 high = 1;
        while (low.y + high < side && row_matches(low.y + high, low.z)) {
            ++high;
        }

        const auto slab_matches = [&](int32 z) -> bool {
            for (int32 y = low.y; y < low.y + high; ++y) {
                if (!row_matches(y, z)) {
                    return false;
                }
            }
            return true;
        };

        int32 deep = 1;
        while (low.z + deep < side && slab_matches(low.z + deep)) {
            ++deep;
        }

        uint8 open = 0;
        for (int32 z = low.z; z < low.z + deep; ++z) {
            for (int32 y = low.y; y < low.y + high; ++y) {
                for (int32 x = low.x; x < low.x + wide; ++x) {
                    const uint32 index = emitter_surface::index_of(x, y, z);
                    open |= surface.open_at(index);
                    surface.take(index);
                }
            }
        }

        out.push_back({
            .low        = low,
            .size       = {wide, high, deep},
            .color      = color_id{static_cast<uint8>(key >> 4U)},
            .level      = static_cast<uint8>(key & 0x0FU),
            .open_faces = open,
            .voxels     = static_cast<uint32>(wide * high * deep),
        });
    }

    if (out.size() <= limit) {
        return {};
    }

    const auto found  = static_cast<uint32>(out.size());
    const uint32 keep = limit > block_count ? limit - block_count : 0;

    heavier_first(out);

    std::array<area_light, block_count> blocks{};
    std::array<uint64, block_count> heaviest{};
    for (std::size_t i = keep; i < out.size(); ++i) {
        const uint32 block = block_of(out[i]);
        fold_into(blocks[block], out[i], heaviest[block]);
    }

    out.resize(keep);

    std::vector<area_light> coarse;
    for (const area_light& block : blocks) {
        if (block.voxels > 0) {
            coarse.push_back(block);
        }
    }
    heavier_first(coarse);
    coarse.resize(std::min<std::size_t>(coarse.size(), limit - keep));

    out.insert(out.end(), coarse.begin(), coarse.end());

    return {
        .boxes  = found - keep,
        .coarse = static_cast<uint32>(coarse.size()),
    };
}

}  // namespace vw::content
