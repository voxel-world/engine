module vw.world.content;

import std;
import vw.core;

namespace vw::content {

namespace {

auto build_cell_links(
    const voxel_occupancy& occupancy, vec3i origin, int32 size, chunk_link_scratch& scratch
) -> cell_links {
    const int32 rows          = size * size;
    constexpr int32 face_span = chunk_pocket::face_span;
    const int32 face_block    = std::max(1, size / face_span);

    auto& masks     = scratch.masks;
    auto& row_begin = scratch.row_begin;
    auto& seen      = scratch.seen;
    auto& stack     = scratch.stack;

    masks.clear();
    row_begin.assign(rows + 1, 0);

    const uint64 span_mask = (size == 64) ? ~uint64{0} : ((uint64{1} << size) - 1);

    for (int32 y = 0; y < size; ++y) {
        for (int32 z = 0; z < size; ++z) {
            const int32 row = (y * size) + z;
            row_begin[row]  = static_cast<int32>(masks.size());

            uint64 free_bits = (~occupancy.row(origin.y + y, origin.z + z) >> origin.x) & span_mask;

            while (free_bits != 0) {
                const int32 start = std::countr_zero(free_bits);
                const uint64 tail = free_bits >> start;
                const int32 len   = std::countr_one(tail);

                const uint64 run = (len == 64) ? ~uint64{0} : (((uint64{1} << len) - 1) << start);

                masks.push_back(run);
                free_bits &= ~run;
            }
        }
    }
    row_begin[rows] = static_cast<int32>(masks.size());

    seen.assign(masks.size(), 0);
    stack.clear();

    cell_links links;

    const int32 volume_block = std::max(1, size / chunk_pocket::volume_span);

    const auto add_volume = [&](chunk_pocket& pocket, int32 y, int32 z, uint64 run) {
        uint64 bits = run;
        while (bits != 0) {
            const int32 x = std::countr_zero(bits);
            pocket.volume |= chunk_pocket::volume_bit(x, y, z, volume_block);

            const int32 next = ((x / volume_block) + 1) * volume_block;
            if (next >= 64) {
                break;
            }
            bits &= ~((uint64{1} << next) - 1);
        }
    };

    const auto add_faces = [&](chunk_pocket& pocket, int32 y, int32 z, uint64 run) {
        const auto block_bit = [face_block](int32 a, int32 b) -> uint64 {
            return uint64{1} << (((b / face_block) * face_span) + (a / face_block));
        };

        if ((run & 1U) != 0) {
            pocket.faces[spatial::cube::face::neg_x] |= block_bit(y, z);
        }
        if (((run >> (size - 1)) & 1U) != 0) {
            pocket.faces[spatial::cube::face::pos_x] |= block_bit(y, z);
        }

        const bool on_y = (y == 0) || (y == size - 1);
        const bool on_z = (z == 0) || (z == size - 1);
        if (!on_y && !on_z) {
            return;
        }

        for (int32 i = 0; i < face_span; ++i) {
            const uint64 chunk_of_run = (run >> (i * face_block)) & ((uint64{1} << face_block) - 1);
            if (chunk_of_run == 0) {
                continue;
            }
            if (y == 0) {
                pocket.faces[spatial::cube::face::neg_y] |=
                    uint64{1} << (((z / face_block) * face_span) + i);
            }
            if (y == size - 1) {
                pocket.faces[spatial::cube::face::pos_y] |=
                    uint64{1} << (((z / face_block) * face_span) + i);
            }
            if (z == 0) {
                pocket.faces[spatial::cube::face::neg_z] |=
                    uint64{1} << (((y / face_block) * face_span) + i);
            }
            if (z == size - 1) {
                pocket.faces[spatial::cube::face::pos_z] |=
                    uint64{1} << (((y / face_block) * face_span) + i);
            }
        }
    };

    for (int32 row = 0; row < rows; ++row) {
        for (int32 r = row_begin[row]; r < row_begin[row + 1]; ++r) {
            if (seen[r] != 0) {
                continue;
            }

            chunk_pocket pocket;
            seen[r] = 1;
            stack.push_back(r);
            stack.push_back(row);

            while (!stack.empty()) {
                const int32 at_row = stack.back();
                stack.pop_back();
                const int32 at = stack.back();
                stack.pop_back();

                const int32 ay   = at_row / size;
                const int32 az   = at_row % size;
                const uint64 run = masks[at];

                add_faces(pocket, ay, az, run);
                add_volume(pocket, ay, az, run);

                const auto visit = [&](int32 ny, int32 nz) {
                    if (ny < 0 || nz < 0 || ny >= size || nz >= size) {
                        return;
                    }
                    const int32 neighbour_row = (ny * size) + nz;
                    for (int32 n = row_begin[neighbour_row]; n < row_begin[neighbour_row + 1];
                         ++n) {
                        if (seen[n] != 0 || (masks[n] & run) == 0) {
                            continue;
                        }
                        seen[n] = 1;
                        stack.push_back(n);
                        stack.push_back(neighbour_row);
                    }
                };

                visit(ay - 1, az);
                visit(ay + 1, az);
                visit(ay, az - 1);
                visit(ay, az + 1);
            }

            const bool reaches_a_face = std::ranges::any_of(
                pocket.faces, [](uint64 blocks) -> bool { return blocks != 0; }
            );
            if (reaches_a_face) {
                links.pockets.push_back(pocket);
            }
        }
    }

    if (links.pockets.size() > cell_links::max_pockets) {
        links.merged = true;
        chunk_pocket merged;
        for (const auto& pocket : links.pockets) {
            merged.volume |= pocket.volume;
            for (const spatial::cube::face face : spatial::cube::faces) {
                merged.faces[face] |= pocket.faces[face];
            }
        }
        links.pockets.assign(1, merged);
    }

    return links;
}

}  // namespace

auto build_chunk_links(
    const voxel_occupancy& occupancy, chunk_link_scratch& scratch
) -> chunk_links {
    constexpr int32 size = chunk_links::cell_size;
    constexpr int32 per  = chunk_links::cells_per_side;

    chunk_links links;

    for (int32 x = 0; x < per; ++x) {
        for (int32 y = 0; y < per; ++y) {
            for (int32 z = 0; z < per; ++z) {
                links.cells[chunk_links::cell_index(x, y, z)] =
                    build_cell_links(occupancy, vec3i{x * size, y * size, z * size}, size, scratch);
            }
        }
    }

    return links;
}

auto build_chunk_links(
    const voxel_occupancy& occupancy
) -> chunk_links {
    chunk_link_scratch scratch;
    return build_chunk_links(occupancy, scratch);
}

}  // namespace vw::content
