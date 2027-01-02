module;

#include <cstddef>

module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import :vk;

namespace vw::gfx {

auto quad::pack(
    vec3i min_pos,
    vec3i max_pos,
    spatial::cube::face face,
    color_id v,
    material_id material,
    uint8 state_code,
    bool sways
) -> quad {
    const int32 u_axis = tangent_u_axis[face];
    const int32 v_axis = tangent_v_axis[face];

    const auto span_u = static_cast<uint32>(max_pos[u_axis] - min_pos[u_axis] - 1);
    const auto span_v = static_cast<uint32>(max_pos[v_axis] - min_pos[v_axis] - 1);

    quad q;
    q.data0 =                                               //
        (static_cast<uint32>(min_pos.x) & 0x7Fu) |          //
        ((static_cast<uint32>(min_pos.y) & 0x7Fu) << 7) |   //
        ((static_cast<uint32>(min_pos.z) & 0x7Fu) << 14) |  //
        ((static_cast<uint32>(face) & 0x7u) << 21) |        //
        (static_cast<uint32>(material.value) << material_shift);

    q.data1 =                                   //
        (span_u & 0x7Fu) |                      //
        ((span_v & 0x7Fu) << 7) |               //
        (static_cast<uint32>(v.value) << 14) |  //
        (sways ? sway_flag : 0U) |              //
        (static_cast<uint32>(state_code) << state_shift);

    return q;
}

auto measured(
    mesh held
) -> mesh {
    if (held.quads.empty()) {
        return held;
    }

    constexpr int32 far = std::numeric_limits<int32>::max();

    vec3i lo{far, far, far};
    vec3i hi{-far, -far, -far};
    bool sways = false;

    for (const quad& q : held.quads) {
        const auto face = static_cast<spatial::cube::face>((q.data0 >> 21U) & 0x7U);

        const vec3i from{
            static_cast<int32>(q.data0 & 0x7FU),
            static_cast<int32>((q.data0 >> 7U) & 0x7FU),
            static_cast<int32>((q.data0 >> 14U) & 0x7FU)
        };
        vec3i to = from;
        to[spatial::cube::axis_index(spatial::cube::normal_axis(face))] += 1;
        to[quad::tangent_u_axis[face]] += static_cast<int32>(q.data1 & 0x7FU) + 1;
        to[quad::tangent_v_axis[face]] += static_cast<int32>((q.data1 >> 7U) & 0x7FU) + 1;

        lo    = vec3i{std::min(lo.x, from.x), std::min(lo.y, from.y), std::min(lo.z, from.z)};
        hi    = vec3i{std::max(hi.x, to.x), std::max(hi.y, to.y), std::max(hi.z, to.z)};
        sways = sways || (q.data1 & quad::sway_flag) != 0;
    }

    held.reach_min = lo;
    held.reach_max = hi;
    held.sways     = sways;
    return held;
}

auto effective_lod_step(
    vw::content::model_view voxels, int32 requested
) -> int32 {
    constexpr int32 side = vw::content::voxel_occupancy::side;

    const auto step = static_cast<int32>(std::bit_floor(
        static_cast<uint32>(std::clamp(requested, 1, lod_step_of(lod_level_count - 1)))
    ));

    if (step == 1) {
        return 1;
    }
    if (voxels.size().x != side || voxels.size().y != side || voxels.size().z != side) {
        return 1;
    }
    return step;
}

auto entity_lod_step(
    const vw::ecs::world& w, vw::ecs::entity ent, vw::content::model_view voxels
) -> int32 {
    const auto* level = w.try_get<vw::gfx::lod_level_component>(ent);
    return effective_lod_step(
        voxels, lod_step_of(static_cast<int32>(level != nullptr ? level->level : 0))
    );
}

auto quad::get_binding_descriptions() -> std::vector<vk::VertexInputBindingDescription> {
    std::vector binding_descriptions = {
        vk::VertexInputBindingDescription{
            .binding   = 0,
            .stride    = sizeof(uint32),
            .inputRate = vk::VertexInputRate::eInstance,
        },
    };
    return binding_descriptions;
}

auto quad::get_attribute_descriptions() -> std::vector<vk::VertexInputAttributeDescription> {
    std::vector attribute_descriptions = {
        vk::VertexInputAttributeDescription{
            .location = 2,
            .binding  = 0,
            .format   = vk::Format::eR32Uint,
            .offset   = 0,
        },
    };
    return attribute_descriptions;
}

namespace detail {

class mesh_pages {
    static constexpr int32 page_size      = vw::content::voxel_page_size;
    static constexpr int32 pages_per_axis = vw::content::voxel_occupancy::side / page_size;
    struct channels {
        const color_id* colors;
        const material_id* materials;
        const voxel_state* states;
        face_mask_cell uniform;
    };

public:
    explicit mesh_pages(
        vw::content::model_view voxels
    ) {
        const auto size         = voxels.size();
        std::size_t coded_count = 0;
        for (int32 z = 0; z * page_size < size.z; ++z) {
            for (int32 y = 0; y * page_size < size.y; ++y) {
                for (int32 x = 0; x * page_size < size.x; ++x) {
                    const auto page = voxels.page_at({x, y, z});
                    coded_count += static_cast<std::size_t>(page.colors.coded != nullptr) +
                        static_cast<std::size_t>(page.materials.coded != nullptr) +
                        static_cast<std::size_t>(page.states.coded != nullptr);
                }
            }
        }
        decoded_.resize(coded_count);
        std::size_t next = 0;
        const auto cells_of =
            [&]<typename T>(vw::content::voxel_channel_view<T> channel) -> const T* {
            if (channel.coded == nullptr) {
                return channel.dense.data();
            }
            auto& bytes = decoded_[next++];
            channel.coded->expand(
                std::span<T, vw::content::voxel_page_volume>{
                    reinterpret_cast<T*>(bytes.data()), vw::content::voxel_page_volume
                }
            );
            return reinterpret_cast<const T*>(bytes.data());
        };
        for (int32 z = 0; z * page_size < size.z; ++z) {
            for (int32 y = 0; y * page_size < size.y; ++y) {
                for (int32 x = 0; x * page_size < size.x; ++x) {
                    const auto page        = voxels.page_at({x, y, z});
                    pages_[index(x, y, z)] = {
                        cells_of(page.colors),
                        cells_of(page.materials),
                        cells_of(page.states),
                        {page.colors.uniform,
                         page.materials.uniform,
                         shown_code(page.states.uniform)}
                    };
                }
            }
        }
    }

    [[nodiscard]] auto filled(
        int32 x, int32 y, int32 z
    ) const -> bool {
        const auto& page = pages_[index(x, y, z)];
        return page.colors || !page.uniform.index.is_empty();
    }

    [[nodiscard]] auto cell(
        int32 x, int32 y, int32 z
    ) const -> face_mask_cell {
        const auto& page = pages_[index(x / page_size, y / page_size, z / page_size)];
        const auto offset =
            vw::content::voxel_page_local_index(x % page_size, y % page_size, z % page_size);
        return {
            page.colors ? page.colors[offset] : page.uniform.index,
            page.materials ? page.materials[offset] : page.uniform.material,
            page.states ? shown_code(page.states[offset]) : page.uniform.state_code
        };
    }

private:
    static auto index(
        int32 x, int32 y, int32 z
    ) -> std::size_t {
        return static_cast<std::size_t>((z * pages_per_axis + y) * pages_per_axis + x);
    }
    std::array<channels, pages_per_axis * pages_per_axis * pages_per_axis> pages_;
    std::vector<std::array<uint8, vw::content::voxel_page_volume>> decoded_;
};

struct face_axis_mapping {
    int32 width, height, depth;
    spatial::cube::face face;
    int32 world_units_per_voxel;
    int32 step;
    const material_catalog* materials;

    face_axis_mapping(mesh_source src, spatial::cube::face direction);

    [[nodiscard]] auto model_depth(
        int32 layer
    ) const -> int32 {
        return spatial::cube::is_positive(face) ? layer : depth - 1 - layer;
    }

    [[nodiscard]] auto to_model_axes(int32 u, int32 v, int32 d) const
        -> std::tuple<int32, int32, int32>;

    [[nodiscard]] auto last_layer_in_page(
        int32 layer, int32 d, int32 page_size
    ) const -> int32 {
        const auto offset = d % page_size;
        return layer + (spatial::cube::is_positive(face) ? page_size - 1 - offset : offset);
    }

    [[nodiscard]] auto to_model_coords(int32 u, int32 v, int32 layer) const
        -> std::tuple<int32, int32, int32>;

    [[nodiscard]] auto to_local_min_max(int32 u, int32 v, int32 w, int32 h, int32 layer) const
        -> std::pair<vec3i, vec3i>;
};

[[nodiscard]] auto sways_at(mesh_source src, int32 x, int32 y, int32 z) -> bool;

[[nodiscard]] auto is_face_visible(
    mesh_source src, int32 x, int32 y, int32 z, spatial::cube::face face
) -> bool;

auto build_face_mask(
    mesh_generation_storage& storage,
    mesh_source src,
    const face_axis_mapping& axes,
    spatial::cube::face face,
    int32 layer,
    mesh_options opts
) -> void;

auto add_quad(
    std::vector<quad>& quads,
    spatial::cube::face face,
    vec3i min_pos,
    vec3i max_pos,
    const face_mask_cell& cell,
    bool at_full_detail,
    const material_catalog& materials
) -> void;

struct layer_rows {
    std::array<uint64, 64> visible{};
};

[[nodiscard]] auto build_layer_rows(
    mesh_source src,
    const vw::content::voxel_occupancy& occupancy,
    const face_axis_mapping& axes,
    spatial::cube::face face,
    int32 layer,
    layer_rows& out
) -> bool;

auto emit_rect(
    mesh_generation_storage& storage,
    const face_axis_mapping& axes,
    spatial::cube::face face,
    int32 layer,
    int32 u_start,
    int32 v_start,
    int32 w,
    int32 h,
    const face_mask_cell& cell
) -> void;

face_axis_mapping::face_axis_mapping(
    mesh_source src, spatial::cube::face direction
)
    : face(direction)
    , world_units_per_voxel(src.voxels.world_units_per_voxel())
    , step(src.lod_step)
    , materials(src.materials) {
    switch (spatial::cube::normal_axis(direction)) {
        case spatial::cube::axis::x:
            width  = src.cells_z();
            height = src.cells_y();
            depth  = src.cells_x();
            break;
        case spatial::cube::axis::y:
            width  = src.cells_x();
            height = src.cells_z();
            depth  = src.cells_y();
            break;
        default:
            width  = src.cells_x();
            height = src.cells_y();
            depth  = src.cells_z();
            break;
    }
}

[[nodiscard]] auto face_axis_mapping::to_model_coords(
    int u, int v, int layer
) const -> std::tuple<int, int, int> {
    return to_model_axes(u, v, model_depth(layer));
}

auto face_axis_mapping::to_model_axes(
    int32 u, int32 v, int32 d
) const -> std::tuple<int32, int32, int32> {
    switch (spatial::cube::normal_axis(face)) {
        case spatial::cube::axis::x:
            return {d, v, u};
        case spatial::cube::axis::y:
            return {u, d, v};
        default:
            return {u, v, d};
    }
}

[[nodiscard]] auto face_axis_mapping::to_local_min_max(
    int32 u, int32 v, int32 w, int32 h, int32 layer
) const -> std::pair<vec3i, vec3i> {
    const int32 d_cell = model_depth(layer);

    const int32 d_lo = spatial::cube::is_positive(face) ? ((d_cell + 1) * step) - 1 : d_cell * step;
    const int32 d_hi = d_lo + 1;

    const int32 u_lo = u * step;
    const int32 v_lo = v * step;
    const int32 u_hi = (u + w) * step;
    const int32 v_hi = (v + h) * step;

    switch (spatial::cube::normal_axis(face)) {
        case spatial::cube::axis::x:
            return {{d_lo, v_lo, u_lo}, {d_hi, v_hi, u_hi}};
        case spatial::cube::axis::y:
            return {{u_lo, d_lo, v_lo}, {u_hi, d_hi, v_hi}};
        default:
            return {{u_lo, v_lo, d_lo}, {u_hi, v_hi, d_hi}};
    }
}

auto sways_at(
    mesh_source src, int32 x, int32 y, int32 z
) -> bool {
    return src.materials->get(src.voxels.voxel_at({x, y, z}).material).sways;
}

auto is_face_visible(
    mesh_source src, int32 x, int32 y, int32 z, spatial::cube::face face
) -> bool {
    const vec3i towards = spatial::cube::normal_offset(face);

    const int32 nx = x + towards.x;
    const int32 ny = y + towards.y;
    const int32 nz = z + towards.z;

    if (nx < 0 || nx >= src.cells_x() || ny < 0 || ny >= src.cells_y() || nz < 0 ||
        nz >= src.cells_z()) {
        if (!src.has_boundary_slice(face) || !src.covers_boundary_cell(face, x, y, z)) {
            return true;
        }
        if (src.lod_step != 1) {
            return false;
        }
        const vec2i on_plane = spatial::cube::project_onto_face_plane(face, vec3i{x, y, z});
        if (src.terrain) {
            const auto& beyond  = src.boundary->simulated_faces[face];
            const auto material = src.voxels.voxel_at({x, y, z}).material;
            if (src.materials->simulated()[material.value] !=
                (beyond && beyond->test(on_plane.x, on_plane.y))) {
                return true;
            }
        }
        return src.boundary->leaf_faces[face].test(on_plane.x, on_plane.y) !=
            sways_at(src, x, y, z);
    }

    if (src.cell_empty(nx, ny, nz)) {
        return true;
    }

    if (src.lod_step != 1) {
        return false;
    }
    if (src.terrain) {
        const auto& simulated = src.materials->simulated();
        if (simulated[src.voxels.voxel_at({x, y, z}).material.value] !=
            simulated[src.voxels.voxel_at({nx, ny, nz}).material.value]) {
            return true;
        }
    }
    return sways_at(src, nx, ny, nz) != sways_at(src, x, y, z);
}

auto build_face_mask(
    mesh_generation_storage& storage,
    mesh_source src,
    const face_axis_mapping& axes,
    spatial::cube::face face,
    int layer,
    [[maybe_unused]] mesh_options opts
) -> void {
    constexpr int ps = vw::content::voxel_page_size;

    auto idx = [&](int u, int v) -> std::size_t {
        return (static_cast<std::size_t>(u) * static_cast<std::size_t>(axes.height)) +
            static_cast<std::size_t>(v);
    };

    constexpr face_mask_cell empty_cell{};

    for (int u_block = 0; u_block < axes.width; u_block += ps) {
        int u_end = std::min(u_block + ps, axes.width);
        for (int v_block = 0; v_block < axes.height; v_block += ps) {
            int v_end = std::min(v_block + ps, axes.height);

            auto [pmx, pmy, pmz] = axes.to_model_coords(u_block, v_block, layer);
            const auto colors    = src.voxels.page_at({pmx / ps, pmy / ps, pmz / ps}).colors;

            if (colors.is_uniform() && colors.uniform.is_empty()) {
                for (int u = u_block; u < u_end; u++) {
                    for (int v = v_block; v < v_end; v++) {
                        storage.mask[idx(u, v)] = empty_cell;
                    }
                }
                continue;
            }

            if (colors.is_uniform()) {
                const auto fid = colors.uniform;
                for (int u = u_block; u < u_end; u++) {
                    for (int v = v_block; v < v_end; v++) {
                        auto [mx, my, mz] = axes.to_model_coords(u, v, layer);
                        if (is_face_visible(src, mx, my, mz, face)) {
                            storage.mask[idx(u, v)] = {
                                fid, src.cell_material(mx, my, mz), src.cell_state_code(mx, my, mz)
                            };
                        } else {
                            storage.mask[idx(u, v)] = empty_cell;
                        }
                    }
                }
                continue;
            }

            for (int u = u_block; u < u_end; u++) {
                for (int v = v_block; v < v_end; v++) {
                    auto [mx, my, mz] = axes.to_model_coords(u, v, layer);
                    const auto vx     = colors.at(
                        static_cast<std::size_t>(
                            vw::content::voxel_page_local_index(mx % ps, my % ps, mz % ps)
                        )
                    );
                    if (!vx.is_empty() && is_face_visible(src, mx, my, mz, face)) {
                        storage.mask[idx(u, v)] = {
                            vx, src.cell_material(mx, my, mz), src.cell_state_code(mx, my, mz)
                        };
                    } else {
                        storage.mask[idx(u, v)] = empty_cell;
                    }
                }
            }
        }
    }
}

auto add_quad(
    std::vector<quad>& quads,
    spatial::cube::face face,
    vec3i min_pos,
    vec3i max_pos,
    const face_mask_cell& cell,
    bool at_full_detail,
    const material_catalog& materials
) -> void {
    quads.push_back(
        quad::pack(
            min_pos,
            max_pos,
            face,
            cell.index,
            cell.material,
            cell.state_code,
            at_full_detail && materials.get(cell.material).sways
        )
    );
}

auto boundary_row(
    const vw::content::face_occupancy& plane, spatial::cube::face face, int32 v, int32 width
) -> uint64 {
    if (spatial::cube::normal_axis(face) == spatial::cube::axis::x) {
        uint64 bits = 0;
        for (int32 z = 0; z < width; ++z) {
            if (plane.test(v, z)) {
                bits |= uint64{1} << z;
            }
        }
        return bits;
    }

    return plane.rows[v];
}

auto build_layer_rows(
    mesh_source src,
    const vw::content::voxel_occupancy& occupancy,
    const face_axis_mapping& axes,
    spatial::cube::face face,
    int32 layer,
    layer_rows& out
) -> bool {
    const int32 d     = spatial::cube::is_positive(face) ? layer : axes.depth - 1 - layer;
    const int32 step  = spatial::cube::is_positive(face) ? 1 : -1;
    const int32 nd    = d + step;
    const bool inside = nd >= 0 && nd < axes.depth;

    const bool seam = !inside && src.has_boundary_slice(face);

    const auto across =
        [&](const vw::content::voxel_occupancy& cells,
            const vw::content::face_occupancy& plane,
            int32 v) -> std::pair<uint64, uint64> {
        const uint64 beyond = seam ? boundary_row(plane, face, v, axes.width) : 0;
        switch (spatial::cube::normal_axis(face)) {
            case spatial::cube::axis::x:
                return {cells.zrow(v, d), inside ? cells.zrow(v, nd) : beyond};
            case spatial::cube::axis::y:
                return {cells.row(d, v), inside ? cells.row(nd, v) : beyond};
            default:
                return {cells.row(v, d), inside ? cells.row(v, nd) : beyond};
        }
    };

    static const vw::content::face_occupancy no_plane{};
    const auto* beyond_grains = seam && src.terrain && src.lod_step == 1 ?
        src.boundary->simulated_faces[face].get() :
        nullptr;

    uint64 any = 0;

    for (int32 v = 0; v < axes.height; ++v) {
        const auto [own, front] = across(occupancy, seam ? src.boundary_face(face) : no_plane, v);

        uint64 parted = 0;
        if (src.leaves != nullptr) {
            const auto [own_leaf, front_leaf] =
                across(*src.leaves, seam ? src.boundary->leaf_faces[face] : no_plane, v);
            parted = own_leaf ^ front_leaf;
        }
        if (src.simulated) {
            const auto [own_grains, front_grains] =
                across(*src.simulated, beyond_grains ? *beyond_grains : no_plane, v);
            parted |= own_grains ^ front_grains;
        } else if (beyond_grains) {
            parted |= boundary_row(*beyond_grains, face, v, axes.width);
        }

        out.visible[v] = own & (~front | parted);
        any |= out.visible[v];
    }

    return any != 0;
}

[[nodiscard]] auto sways(
    const face_mask_cell& cell, const face_axis_mapping& axes
) -> bool {
    return axes.step == 1 && axes.materials->get(cell.material).sways;
}

[[nodiscard]] auto merge_reach(
    const face_mask_cell& cell, const face_axis_mapping& axes, int32 from, int32 extent
) -> int32 {
    if (!sways(cell, axes)) {
        return extent;
    }
    return std::min(extent, ((from / quad::sway_lattice) + 1) * quad::sway_lattice);
}

auto emit_rect(
    mesh_generation_storage& storage,
    const face_axis_mapping& axes,
    spatial::cube::face face,
    int layer,
    int u_start,
    int v_start,
    int w,
    int h,
    const face_mask_cell& cell
) -> void {
    auto [min_pos, max_pos] = axes.to_local_min_max(u_start, v_start, w, h, layer);

    add_quad(storage.quads, face, min_pos, max_pos, cell, axes.step == 1, *axes.materials);
}

[[nodiscard]] auto cell_span_mask(
    int32 step
) -> uint64 {
    return (uint64{1} << step) - 1;
}

[[nodiscard]] auto compress_row(
    uint64 bits, int32 step, int32 cells
) -> uint64 {
    const uint64 span = cell_span_mask(step);

    uint64 out = 0;
    for (int32 c = 0; c < cells; ++c) {
        if (((bits >> (c * step)) & span) != 0) {
            out |= uint64{1} << c;
        }
    }
    return out;
}

[[nodiscard]] auto compress_row_full(
    uint64 bits, int32 step, int32 cells
) -> uint64 {
    const uint64 span = cell_span_mask(step);

    uint64 out = 0;
    for (int32 c = 0; c < cells; ++c) {
        if (((bits >> (c * step)) & span) == span) {
            out |= uint64{1} << c;
        }
    }
    return out;
}

auto build_cell_occupancy(
    const vw::content::voxel_occupancy& fine, int32 step, vw::content::voxel_occupancy& out
) -> void {
    const int32 cells = vw::content::voxel_occupancy::side / step;

    out.clear();

    for (int32 cy = 0; cy < cells; ++cy) {
        for (int32 cz = 0; cz < cells; ++cz) {
            uint64 merged = 0;
            for (int32 dy = 0; dy < step; ++dy) {
                for (int32 dz = 0; dz < step; ++dz) {
                    merged |= fine.row((cy * step) + dy, (cz * step) + dz);
                }
            }
            out.set_row(cy, cz, compress_row(merged, step, cells));
        }

        for (int32 cx = 0; cx < cells; ++cx) {
            uint64 merged = 0;
            for (int32 dy = 0; dy < step; ++dy) {
                for (int32 dx = 0; dx < step; ++dx) {
                    merged |= fine.zrow((cy * step) + dy, (cx * step) + dx);
                }
            }
            out.set_zrow(cy, cx, compress_row(merged, step, cells));
        }
    }
}

auto forget_cell_indices(
    int32 step,
    std::vector<color_id>& out,
    std::vector<material_id>& material,
    std::vector<uint8>& state_codes,
    std::vector<uint64>& known
) -> void {
    const auto cells        = static_cast<std::size_t>(vw::content::voxel_occupancy::side / step);
    const std::size_t count = cells * cells * cells;
    out.resize(count);
    material.resize(count);
    state_codes.resize(count);
    known.assign((count + 63) / 64, 0);
}

auto pick_cell_index(
    mesh_generation_storage& storage,
    const mesh_pages& pages,
    int32 step,
    int32 cx,
    int32 cy,
    int32 cz
) -> std::size_t {
    const int32 cells = vw::content::voxel_occupancy::side / step;
    const auto at     = (((static_cast<std::size_t>(cz) * cells) + cy) * cells) + cx;
    uint64& known     = storage.lod_known[at / 64];
    const uint64 bit  = uint64{1} << (at % 64);
    if ((known & bit) != 0) {
        return at;
    }
    known |= bit;

    const auto& fine  = *storage.occupancy;
    const uint64 span = cell_span_mask(step);
    color_id pick{};
    material_id picked_material{};
    uint8 pick_state_code = 0;

    for (int32 dy = step - 1; dy >= 0 && pick.is_empty(); --dy) {
        for (int32 dz = 0; dz < step && pick.is_empty(); ++dz) {
            const int32 fy    = (cy * step) + dy;
            const int32 fz    = (cz * step) + dz;
            const uint64 bits = (fine.row(fy, fz) >> (cx * step)) & span;
            if (bits == 0) {
                continue;
            }
            const int32 fx   = (cx * step) + static_cast<int32>(std::countr_zero(bits));
            const auto value = pages.cell(fx, fy, fz);
            pick             = value.index;
            picked_material  = value.material;
            pick_state_code  = value.state_code;
        }
    }

    storage.lod_indices[at]     = pick;
    storage.lod_materials[at]   = picked_material;
    storage.lod_state_codes[at] = pick_state_code;
    return at;
}

auto build_cell_boundary(
    const vw::content::model_boundary& fine, int32 step, vw::content::model_boundary& covered
) -> void {
    const int32 cells = vw::content::face_occupancy::side / step;

    covered.valid = fine.valid;

    for (const spatial::cube::face face : spatial::cube::faces) {
        auto& covered_plane = covered.faces[face];

        covered_plane.clear();

        if ((fine.valid & spatial::cube::face_mask(face)) == 0) {
            continue;
        }

        const auto& source = fine.faces[face];
        for (int32 b = 0; b < cells; ++b) {
            uint64 whole = ~uint64{0};
            for (int32 db = 0; db < step; ++db) {
                whole &= source.rows[(b * step) + db];
            }
            covered_plane.rows[b] = compress_row_full(whole, step, cells);
        }
    }
}

}  // namespace detail

auto simple_mesh_generator::generate_mesh_data(
    mesh_source src, mesh_options opts
) -> mesh {
    std::vector<quad> quads;
    std::array<uint32, 6> face_counts{};

    for (const spatial::cube::face face : spatial::cube::faces) {
        const auto before = quads.size();

        for (int x = 0; x < src.voxels.size().x; x++) {
            for (int y = 0; y < src.voxels.size().y; y++) {
                for (int z = 0; z < src.voxels.size().z; z++) {
                    if (const color_id id = src.voxels.voxel_at({x, y, z}).color; !id.is_empty()) {
                        if (is_face_visible(src, x, y, z, face)) {
                            add_cube_face(quads, src, x, y, z, face, id, opts);
                        }
                    }
                }
            }
        }

        face_counts[std::to_underlying(face)] = static_cast<uint32>(quads.size() - before);
    }

    return measured(mesh{.quads = std::move(quads), .face_counts = face_counts});
}

auto simple_mesh_generator::add_cube_face(
    std::vector<quad>& quads,
    mesh_source src,
    int x,
    int y,
    int z,
    spatial::cube::face face,
    color_id voxel_id,
    [[maybe_unused]] mesh_options opts
) -> void {
    detail::add_quad(
        quads,
        face,
        {x, y, z},
        {x + 1, y + 1, z + 1},
        face_mask_cell{
            voxel_id,
            src.voxels.voxel_at({x, y, z}).material,
            shown_code(src.voxels.state_at({x, y, z}))
        },
        true,
        *src.materials
    );
}

auto simple_mesh_generator::is_face_visible(
    mesh_source src, int x, int y, int z, spatial::cube::face face
) -> bool {
    if (src.terrain) {
        return detail::is_face_visible(src, x, y, z, face);
    }
    const vec3i step = spatial::cube::normal_offset(face);

    int nx = x + step.x;
    int ny = y + step.y;
    int nz = z + step.z;

    if (nx < 0 || nx >= src.voxels.size().x || ny < 0 || ny >= src.voxels.size().y || nz < 0 ||
        nz >= src.voxels.size().z) {
        return true;
    }

    return src.voxels.voxel_at({nx, ny, nz}).color.is_empty() ||
        detail::sways_at(src, nx, ny, nz) != detail::sways_at(src, x, y, z);
}

auto strip_mesh_generator::generate_mesh_data(
    mesh_generation_storage& storage, mesh_source src, mesh_options opts
) -> mesh {
    storage.clear();

    auto total    = src.voxels.size().x * src.voxels.size().y * src.voxels.size().z;
    auto estimate = static_cast<std::size_t>(total / 4);

    if (storage.quads.capacity() < estimate) {
        storage.quads.reserve(estimate);
    }

    std::array<uint32, 6> face_counts{};

    for (const spatial::cube::face face : spatial::cube::faces) {
        const auto before = storage.quads.size();
        generate_face_quads(storage, src, face, opts);
        face_counts[std::to_underlying(face)] = static_cast<uint32>(storage.quads.size() - before);
    }

    return measured(mesh{std::vector<quad>{storage.quads}, face_counts, {}});
}

auto strip_mesh_generator::merge_and_emit_strips(
    mesh_generation_storage& storage,
    const detail::face_axis_mapping& axes,
    spatial::cube::face face,
    int layer,
    [[maybe_unused]] mesh_options opts
) -> void {
    auto idx = [&](int u, int v) -> std::size_t {
        return static_cast<std::size_t>(u) * static_cast<std::size_t>(axes.height) +
            static_cast<std::size_t>(v);
    };

    for (int v = 0; v < axes.height; v++) {
        int u = 0;
        while (u < axes.width) {
            face_mask_cell cell = storage.mask[idx(u, v)];
            if (cell.is_empty()) {
                u++;
                continue;
            }

            int strip_start = u;
            u++;
            const int reach = detail::merge_reach(cell, axes, strip_start, axes.width);
            while (u < reach && storage.mask[idx(u, v)] == cell) {
                u++;
            }
            int w = u - strip_start;

            detail::emit_rect(storage, axes, face, layer, strip_start, v, w, 1, cell);
        }
    }
}

auto strip_mesh_generator::generate_face_quads(
    mesh_generation_storage& storage, mesh_source src, spatial::cube::face face, mesh_options opts
) -> void {
    detail::face_axis_mapping axes(src, face);
    constexpr int ps = vw::content::voxel_page_size;

    auto mask_size = static_cast<std::size_t>(axes.width) * static_cast<std::size_t>(axes.height);
    storage.mask.resize(mask_size);

    const int depth_pages = (axes.depth + ps - 1) / ps;
    const int u_pages     = (axes.width + ps - 1) / ps;
    const int v_pages     = (axes.height + ps - 1) / ps;

    storage.depth_has_pages.resize(depth_pages);
    std::ranges::fill(storage.depth_has_pages, false);
    for (int pd = 0; pd < depth_pages; pd++) {
        for (int pu = 0; pu < u_pages && !storage.depth_has_pages[pd]; pu++) {
            for (int pv = 0; pv < v_pages && !storage.depth_has_pages[pd]; pv++) {
                auto [px, py, pz] = axes.to_model_axes(pu, pv, pd);
                const auto colors = src.voxels.page_at({px, py, pz}).colors;
                if (!colors.is_uniform() || !colors.uniform.is_empty()) {
                    storage.depth_has_pages[pd] = true;
                }
            }
        }
    }

    for (int layer = 0; layer < axes.depth; layer++) {
        const auto d = axes.model_depth(layer);
        if (!storage.depth_has_pages[d / ps]) {
            layer = axes.last_layer_in_page(layer, d, ps);
            continue;
        }

        detail::build_face_mask(storage, src, axes, face, layer, opts);

        bool has_faces = false;
        for (std::size_t i = 0; i < mask_size && !has_faces; i++) {
            has_faces = !storage.mask[i].is_empty();
        }
        if (!has_faces)
            continue;

        merge_and_emit_strips(storage, axes, face, layer, opts);
    }
}

auto greedy_mesh_generator::generate_mesh_data(
    mesh_generation_storage& storage, mesh_source src, mesh_options opts
) -> mesh {
    storage.clear();

    constexpr std::size_t estimate = 4096;

    if (storage.quads.capacity() < estimate) {
        storage.quads.reserve(estimate);
    }

    if (!storage.occupancy) {
        storage.occupancy = std::make_unique<vw::content::voxel_occupancy>();
    }
    storage.occupancy_valid = vw::content::build_occupancy(src.voxels, *storage.occupancy);

    const int32 step = effective_lod_step(src.voxels, opts.lod_step);

    if (step > 1 && storage.occupancy_valid) {
        if (!storage.lod_cells) {
            storage.lod_cells = std::make_unique<vw::content::voxel_occupancy>();
        }

        detail::build_cell_occupancy(*storage.occupancy, step, *storage.lod_cells);
        detail::forget_cell_indices(
            step,
            storage.lod_indices,
            storage.lod_materials,
            storage.lod_state_codes,
            storage.lod_known
        );

        if (src.boundary != nullptr) {
            detail::build_cell_boundary(*src.boundary, step, storage.lod_boundary);
            src.boundary = &storage.lod_boundary;
        }

        src.lod_step        = step;
        src.lod_cells       = storage.lod_cells.get();
        src.lod_indices     = storage.lod_indices.data();
        src.lod_materials   = storage.lod_materials.data();
        src.lod_state_codes = storage.lod_state_codes.data();
    }

    std::shared_ptr<vw::content::voxel_occupancy> simulated;
    if (step == 1 && storage.occupancy_valid) {
        const material_set& leaf_set = src.materials->swaying();
        if (!storage.leaves) {
            storage.leaves = std::make_unique<vw::content::voxel_occupancy>();
        }
        const bool sways_inside = vw::content::build_rows_of(
            src.voxels,
            *storage.leaves,
            leaf_set,
            src.materials->simulated(),
            src.terrain ? &simulated : nullptr
        );
        src.simulated = simulated.get();
        const bool sways_beyond =
            src.boundary != nullptr &&
            std::ranges::any_of(spatial::cube::faces, [&](spatial::cube::face face) {
                return src.has_boundary_slice(face) &&
                    std::ranges::any_of(src.boundary->leaf_faces[face].rows, [](uint64 row) {
                           return row != 0;
                       });
            });
        if (sways_inside || sways_beyond) {
            src.leaves = storage.leaves.get();
        }
    }

    const detail::mesh_pages pages{src.voxels};
    std::array<uint32, 6> face_counts{};

    for (const spatial::cube::face face : spatial::cube::faces) {
        const auto before = storage.quads.size();
        generate_face_quads(storage, src, face, opts, pages);
        face_counts[std::to_underlying(face)] = static_cast<uint32>(storage.quads.size() - before);
    }

    vw::content::chunk_links links;
    if (opts.build_links && storage.occupancy_valid) {
        links = vw::content::build_chunk_links(*storage.occupancy, storage.link_scratch);
    } else {
        for (auto& cell : links.cells) {
            cell.pockets.assign(1, vw::content::chunk_pocket::wide_open());
        }
    }

    mesh result{std::vector<quad>{storage.quads}, face_counts, std::move(links), src.lod_step};
    result.simulated = std::move(simulated);
    return measured(std::move(result));
}

auto greedy_mesh_generator::merge_and_emit_rects_bits(
    mesh_generation_storage& storage,
    const detail::face_axis_mapping& axes,
    spatial::cube::face face,
    int layer,
    detail::layer_rows& rows
) -> void {
    auto idx = [&](int u, int v) -> std::size_t {
        return (static_cast<std::size_t>(v) * static_cast<std::size_t>(axes.width)) +
            static_cast<std::size_t>(u);
    };

    const auto keys_match = [&](int v, int u, int w, const face_mask_cell& key) -> bool {
        for (int du = 0; du < w; ++du) {
            if (storage.mask[idx(u + du, v)] != key) {
                return false;
            }
        }
        return true;
    };

    for (int v = 0; v < axes.height; ++v) {
        uint64 row = rows.visible[v];

        while (row != 0) {
            const int u              = std::countr_zero(row);
            const face_mask_cell key = storage.mask[idx(u, v)];
            const int reach_u        = detail::merge_reach(key, axes, u, axes.width);
            const int reach_v        = detail::merge_reach(key, axes, v, axes.height);

            int w = 1;
            while (u + w < reach_u && ((row >> (u + w)) & 1U) != 0 &&
                   storage.mask[idx(u + w, v)] == key) {
                ++w;
            }

            const uint64 span = (w == 64) ? ~uint64{0} : (((uint64{1} << w) - 1) << u);

            int h = 1;
            while (v + h < reach_v && (rows.visible[v + h] & span) == span &&
                   keys_match(v + h, u, w, key)) {
                rows.visible[v + h] &= ~span;
                ++h;
            }

            row &= ~span;
            detail::emit_rect(storage, axes, face, layer, u, v, w, h, key);
        }

        rows.visible[v] = 0;
    }
}

auto greedy_mesh_generator::merge_and_emit_rects(
    mesh_generation_storage& storage,
    const detail::face_axis_mapping& axes,
    spatial::cube::face face,
    int layer,
    [[maybe_unused]] mesh_options opts
) -> void {
    auto idx = [&](int u, int v) -> std::size_t {
        return static_cast<std::size_t>(u) * static_cast<std::size_t>(axes.height) +
            static_cast<std::size_t>(v);
    };

    face_mask_cell empty_cell{};

    for (int v = 0; v < axes.height; v++) {
        for (int u = 0; u < axes.width; u++) {
            face_mask_cell cell = storage.mask[idx(u, v)];
            if (cell.is_empty())
                continue;

            const int reach_u = detail::merge_reach(cell, axes, u, axes.width);
            const int reach_v = detail::merge_reach(cell, axes, v, axes.height);

            int w = 1;
            while (u + w < reach_u && storage.mask[idx(u + w, v)] == cell) {
                w++;
            }

            int h = 1;
            while (v + h < reach_v) {
                bool row_ok = true;
                for (int du = 0; du < w; du++) {
                    if (storage.mask[idx(u + du, v + h)] != cell) {
                        row_ok = false;
                        break;
                    }
                }
                if (!row_ok)
                    break;
                h++;
            }

            for (int dv = 0; dv < h; dv++) {
                for (int du = 0; du < w; du++) {
                    storage.mask[idx(u + du, v + dv)] = empty_cell;
                }
            }

            detail::emit_rect(storage, axes, face, layer, u, v, w, h, cell);
        }
    }
}

auto greedy_mesh_generator::generate_face_quads(
    mesh_generation_storage& storage,
    mesh_source src,
    spatial::cube::face face,
    mesh_options opts,
    const detail::mesh_pages& pages
) -> void {
    detail::face_axis_mapping axes(src, face);
    constexpr int32 ps = vw::content::voxel_page_size;

    const int32 cells_per_page = ps / axes.step;

    auto mask_size = static_cast<std::size_t>(axes.width) * static_cast<std::size_t>(axes.height);
    storage.mask.resize(mask_size);

    const int32 depth_pages = (axes.depth + cells_per_page - 1) / cells_per_page;
    const int32 u_pages     = (axes.width + cells_per_page - 1) / cells_per_page;
    const int32 v_pages     = (axes.height + cells_per_page - 1) / cells_per_page;

    storage.depth_has_pages.resize(depth_pages);
    std::ranges::fill(storage.depth_has_pages, false);
    for (int32 pd = 0; pd < depth_pages; pd++) {
        for (int32 pu = 0; pu < u_pages && !storage.depth_has_pages[pd]; pu++) {
            for (int32 pv = 0; pv < v_pages && !storage.depth_has_pages[pd]; pv++) {
                auto [px, py, pz] = axes.to_model_axes(pu, pv, pd);
                if (pages.filled(px, py, pz)) {
                    storage.depth_has_pages[pd] = true;
                }
            }
        }
    }

    auto idx = [&](int32 u, int32 v) -> std::size_t {
        return (static_cast<std::size_t>(v) * static_cast<std::size_t>(axes.width)) +
            static_cast<std::size_t>(u);
    };

    const auto& cells = axes.step > 1 ? *src.lod_cells : *storage.occupancy;

    detail::layer_rows rows;

    for (int32 layer = 0; layer < axes.depth; layer++) {
        const auto d = axes.model_depth(layer);
        if (!storage.depth_has_pages[d / cells_per_page]) {
            layer = axes.last_layer_in_page(layer, d, cells_per_page);
            continue;
        }

        if (storage.occupancy_valid) {
            if (!detail::build_layer_rows(src, cells, axes, face, layer, rows)) {
                continue;
            }

            for (int v = 0; v < axes.height; v++) {
                uint64 bits = rows.visible[v];
                if (bits == 0) {
                    continue;
                }

                while (bits != 0) {
                    const int u = std::countr_zero(bits);
                    bits &= bits - 1;

                    auto [mx, my, mz] = axes.to_model_coords(u, v, layer);

                    if (src.lod_step > 1) {
                        const auto at =
                            detail::pick_cell_index(storage, pages, src.lod_step, mx, my, mz);
                        storage.mask[idx(u, v)] = {
                            storage.lod_indices[at],
                            storage.lod_materials[at],
                            storage.lod_state_codes[at]
                        };
                        continue;
                    }

                    storage.mask[idx(u, v)] = pages.cell(mx, my, mz);
                }
            }

            merge_and_emit_rects_bits(storage, axes, face, layer, rows);
            continue;
        }

        detail::build_face_mask(storage, src, axes, face, layer, opts);

        bool has_faces = false;
        for (std::size_t i = 0; i < mask_size && !has_faces; i++) {
            has_faces = !storage.mask[i].is_empty();
        }
        if (!has_faces)
            continue;

        merge_and_emit_rects(storage, axes, face, layer, opts);
    }
}

}  // namespace vw::gfx
