export module vw.gfx:meshing;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vulkan;

namespace vw::gfx::detail {
struct face_axis_mapping;
struct layer_rows;
}  // namespace vw::gfx::detail

export namespace vw::gfx {

inline constexpr int32 shown_code_bits = 6;

[[nodiscard]] constexpr auto shown_code(voxel_state state) -> uint8 {
    return static_cast<uint8>(state.bits & ((1U << shown_code_bits) - 1U));
}

struct quad {
    static constexpr spatial::cube::per_face<int32> tangent_u_axis{2, 2, 0, 0, 0, 0};
    static constexpr spatial::cube::per_face<int32> tangent_v_axis{1, 1, 2, 2, 1, 1};

    static constexpr uint32 sway_flag      = 1U << 22U;
    static constexpr uint32 material_shift = 24;
    static constexpr uint32 state_shift    = 26;

    // см. docs/architecture/render-geometry.md#геометрия-и-мешинг
    static constexpr int32 sway_lattice = 8;

    uint32 data0 = 0;
    uint32 data1 = 0;

    quad() = default;

    // см. docs/architecture/render-geometry.md#геометрия-и-мешинг
    [[nodiscard]] static auto pack(
        vec3i min_pos, vec3i max_pos, spatial::cube::face face, voxel v, material made_of,
        uint8 state_code, bool sways
    ) -> quad;

    [[nodiscard]] static auto get_binding_descriptions()
        -> std::vector<vk::VertexInputBindingDescription>;

    [[nodiscard]] static auto get_attribute_descriptions()
        -> std::vector<vk::VertexInputAttributeDescription>;
};

static_assert(sizeof(quad) == 8);

// см. docs/architecture/lod.md#lod
using vw::asset::lod_level_count;
using vw::asset::lod_level_of;
using vw::asset::lod_step_of;

struct mesh_key {
    uint32 model_index = 0;
    uint32 level       = 0;

    [[nodiscard]] auto operator==(const mesh_key&) const -> bool = default;
};

[[nodiscard]] constexpr auto mesh_key_of(vw::asset::model_identity id, int32 lod_step)
    -> mesh_key {
    return mesh_key{id.index, static_cast<uint32>(lod_level_of(lod_step))};
}

[[nodiscard]] auto effective_lod_step(vw::asset::content_read_view voxels, int32 requested) -> int32;

[[nodiscard]] auto entity_lod_step(const vw::ecs::world& w, vw::ecs::entity ent) -> int32;

struct mesh {
    std::vector<quad> quads;

    std::array<uint32, 6> face_counts{};

    vw::asset::chunk_links links;

    int32 lod_step = 1;

    // см. docs/architecture/render-geometry.md#геометрия-и-мешинг
    vec3i reach_min{};
    vec3i reach_max{};
    bool sways = false;
};

[[nodiscard]] auto measured(mesh held) -> mesh;

struct mesh_options {
    bool build_links = false;

    int32 lod_step = 1;
};

// см. docs/architecture/lod.md#lod
struct mesh_source {
    vw::asset::content_read_view voxels;
    const vw::asset::model_boundary* boundary = nullptr;

    int32 lod_step                                 = 1;
    const vw::asset::chunk_occupancy* lod_cells    = nullptr;
    const voxel* lod_indices                 = nullptr;
    const material* lod_materials            = nullptr;
    const uint8* lod_state_codes             = nullptr;

    const vw::asset::chunk_occupancy* leaves = nullptr;

    [[nodiscard]] auto has_boundary_slice(spatial::cube::face face) const -> bool {
        return boundary != nullptr && (boundary->valid & spatial::cube::face_mask(face)) != 0;
    }

    [[nodiscard]] auto covers_boundary_cell(spatial::cube::face face, int32 x, int32 y, int32 z) const
        -> bool {
        const vec2i on_plane = spatial::cube::project_onto_face_plane(face, vec3i{x, y, z});
        return boundary->faces[face].test(on_plane.x, on_plane.y);
    }

    [[nodiscard]] auto boundary_face(spatial::cube::face face) const
        -> const vw::asset::face_occupancy& {
        return boundary->faces[face];
    }

    [[nodiscard]] auto cells_x() const -> int32 {
        return voxels.width() / lod_step;
    }

    [[nodiscard]] auto cells_y() const -> int32 {
        return voxels.height() / lod_step;
    }

    [[nodiscard]] auto cells_z() const -> int32 {
        return voxels.depth() / lod_step;
    }

    [[nodiscard]] auto cell_empty(int32 x, int32 y, int32 z) const -> bool {
        if (lod_step == 1) {
            return voxels.is_empty(x, y, z);
        }
        return !lod_cells->test(x, y, z);
    }

    [[nodiscard]] auto cell_offset(int32 x, int32 y, int32 z) const -> int32 {
        return (((z * cells_y()) + y) * cells_x()) + x;
    }

    [[nodiscard]] auto cell_inside(vec3i cell) const -> bool {
        return cell.x >= 0 && cell.y >= 0 && cell.z >= 0 && cell.x < cells_x() &&
               cell.y < cells_y() && cell.z < cells_z();
    }

    [[nodiscard]] auto cell_index(int32 x, int32 y, int32 z) const -> voxel {
        if (lod_step == 1) {
            return voxels.get_voxel(x, y, z);
        }
        return lod_indices[cell_offset(x, y, z)];
    }

    [[nodiscard]] auto cell_material(int32 x, int32 y, int32 z) const -> material {
        if (lod_step == 1) {
            return voxels.get_material(x, y, z);
        }
        return lod_materials[cell_offset(x, y, z)];
    }

    [[nodiscard]] auto cell_state_code(int32 x, int32 y, int32 z) const -> uint8 {
        if (lod_step == 1) {
            return shown_code(voxels.get_state(x, y, z));
        }
        return lod_state_codes[cell_offset(x, y, z)];
    }
};

class simple_mesh_generator {
public:
    [[nodiscard]]
    static auto generate_mesh_data(
        mesh_source src,
        mesh_options opts = {}
    ) -> mesh;

private:
    static auto add_cube_face(
        std::vector<quad>& quads,
        mesh_source src,
        int32 x,
        int32 y,
        int32 z,
        spatial::cube::face face,
        voxel voxel_id,
        mesh_options opts
    ) -> void;

    [[nodiscard]]
    static auto is_face_visible(
        mesh_source src, int32 x, int32 y, int32 z,
        spatial::cube::face face
    ) -> bool;
};

struct face_mask_cell {
    voxel index;
    material made_of;
    uint8 state_code = 0;

    [[nodiscard]]
    auto operator==(const face_mask_cell&) const -> bool = default;

    [[nodiscard]]
    auto is_empty() const -> bool {
        return index.is_empty();
    }
};

struct mesh_generation_storage {
    std::vector<quad> quads;
    std::vector<face_mask_cell> mask;
    std::vector<bool> depth_has_pages;

    std::unique_ptr<vw::asset::chunk_occupancy> occupancy;
    bool occupancy_valid = false;

    std::unique_ptr<vw::asset::chunk_occupancy> lod_cells;
    std::unique_ptr<vw::asset::chunk_occupancy> leaves;
    std::vector<voxel> lod_indices;
    std::vector<material> lod_materials;
    std::vector<uint8> lod_state_codes;
    std::vector<uint64> lod_known;
    vw::asset::model_boundary lod_boundary;

    vw::asset::chunk_link_scratch link_scratch;

    auto clear() -> void {
        quads.clear();
    }
};

class strip_mesh_generator {
public:
    [[nodiscard]]
    static auto generate_mesh_data(
        mesh_generation_storage& storage,
        mesh_source src,
        mesh_options opts = {}
    ) -> mesh;

private:
    static auto merge_and_emit_strips(
        mesh_generation_storage& storage,
        const detail::face_axis_mapping& axes,
        spatial::cube::face face,
        int32 layer,
        mesh_options opts
    ) -> void;

    static auto generate_face_quads(
        mesh_generation_storage& storage,
        mesh_source src,
        spatial::cube::face face,
        mesh_options opts
    ) -> void;
};

class greedy_mesh_generator {
public:
    [[nodiscard]]
    static auto generate_mesh_data(
        mesh_generation_storage& storage,
        mesh_source src,
        mesh_options opts = {}
    ) -> mesh;

private:
    static auto merge_and_emit_rects_bits(
        mesh_generation_storage& storage,
        const detail::face_axis_mapping& axes,
        spatial::cube::face face,
        int32 layer,
        detail::layer_rows& rows
    ) -> void;

    static auto merge_and_emit_rects(
        mesh_generation_storage& storage,
        const detail::face_axis_mapping& axes,
        spatial::cube::face face,
        int32 layer,
        mesh_options opts
    ) -> void;

    static auto generate_face_quads(
        mesh_generation_storage& storage,
        mesh_source src,
        spatial::cube::face face,
        mesh_options opts
    ) -> void;
};
}  // namespace vw::gfx

export template <>
struct std::hash<vw::gfx::mesh_key> {
    auto operator()(const vw::gfx::mesh_key& key) const noexcept -> std::size_t {
        std::size_t x = (std::size_t{key.level} << 32) | std::size_t{key.model_index};

        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        x = x ^ (x >> 31);

        return x;
    }
};
