export module vw.gfx:meshing;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vulkan;

namespace vw::gfx::detail {
struct face_axis_mapping;
struct layer_rows;
class mesh_pages;
}  // namespace vw::gfx::detail

export namespace vw::gfx {

inline constexpr int32 shown_code_bits = 6;

[[nodiscard]] constexpr auto shown_code(
    voxel_state state
) -> uint8 {
    return static_cast<uint8>(state.bits & ((1U << shown_code_bits) - 1U));
}

struct quad {
    static constexpr spatial::cube::per_face<int32> tangent_u_axis{2, 2, 0, 0, 0, 0};
    static constexpr spatial::cube::per_face<int32> tangent_v_axis{1, 1, 2, 2, 1, 1};

    static constexpr uint32 sway_flag      = 1U << 22U;
    static constexpr uint32 material_shift = 24;
    static constexpr uint32 state_shift    = 26;

    static constexpr int32 sway_lattice = 8;

    uint32 data0 = 0;
    uint32 data1 = 0;

    quad() = default;

    [[nodiscard]] static auto pack(
        vec3i min_pos,
        vec3i max_pos,
        spatial::cube::face face,
        color_id v,
        material_id material,
        uint8 state_code,
        bool sways
    ) -> quad;

    [[nodiscard]] static auto get_binding_descriptions()
        -> std::vector<vk::VertexInputBindingDescription>;

    [[nodiscard]] static auto get_attribute_descriptions()
        -> std::vector<vk::VertexInputAttributeDescription>;
};

static_assert(sizeof(quad) == 8);

using vw::content::lod_level_count;
using vw::content::lod_level_of;
using vw::content::lod_step_of;

struct mesh_version {
    vw::content::model_id id{};
    vw::content::model_revision revision = 0;

    static auto of(
        vw::content::model model, const vw::content::chunk_volume* chunk = nullptr
    ) -> mesh_version {
        if (chunk && chunk->stationary_revision()) {
            return {model.id(), chunk->stationary_revision()};
        }
        const auto view = model.read();
        return {model.id(), view ? view->revision() : 0};
    }
    static auto of(
        const ecs::world& world, ecs::entity ent, vw::content::model model
    ) -> mesh_version {
        const auto* grid = world.try_get<ecs::world_grid_component>(ent);
        return of(model, grid ? grid->volume.get() : nullptr);
    }
    auto operator==(const mesh_version&) const -> bool = default;
};

struct mesh_key {
    vw::content::model_id id{};
    uint32 level = 0;

    [[nodiscard]] auto operator==(const mesh_key&) const -> bool = default;
};

[[nodiscard]] constexpr auto mesh_key_of(
    vw::content::model_id id, int32 lod_step
) -> mesh_key {
    return mesh_key{id, static_cast<uint32>(lod_level_of(lod_step))};
}

[[nodiscard]] auto effective_lod_step(vw::content::model_view voxels, int32 requested) -> int32;

[[nodiscard]] auto entity_lod_step(
    const vw::ecs::world& w, vw::ecs::entity ent, vw::content::model_view voxels
) -> int32;

struct mesh {
    std::vector<quad> quads;

    std::array<uint32, 6> face_counts{};

    vw::content::chunk_links links;

    int32 lod_step = 1;

    vec3i reach_min{};
    vec3i reach_max{};
    bool sways               = false;
    uint64 boundary_revision = 0;
    std::shared_ptr<const vw::content::voxel_occupancy> simulated{};
};

[[nodiscard]] auto measured(mesh held) -> mesh;

struct mesh_options {
    bool build_links = false;

    int32 lod_step = 1;
};

struct mesh_source {
    vw::content::model_view voxels;
    const vw::content::model_boundary* boundary = nullptr;
    const material_catalog* materials           = &default_voxel_catalog().materials;

    int32 lod_step                                = 1;
    const vw::content::voxel_occupancy* lod_cells = nullptr;
    const color_id* lod_indices                   = nullptr;
    const material_id* lod_materials              = nullptr;
    const uint8* lod_state_codes                  = nullptr;

    const vw::content::voxel_occupancy* leaves    = nullptr;
    const vw::content::voxel_occupancy* simulated = nullptr;
    bool terrain                                  = false;

    [[nodiscard]] auto has_boundary_slice(
        spatial::cube::face face
    ) const -> bool {
        return boundary != nullptr && (boundary->valid & spatial::cube::face_mask(face)) != 0;
    }

    [[nodiscard]] auto covers_boundary_cell(
        spatial::cube::face face, int32 x, int32 y, int32 z
    ) const -> bool {
        const vec2i on_plane = spatial::cube::project_onto_face_plane(face, vec3i{x, y, z});
        return boundary->faces[face].test(on_plane.x, on_plane.y);
    }

    [[nodiscard]] auto boundary_face(
        spatial::cube::face face
    ) const -> const vw::content::face_occupancy& {
        return boundary->faces[face];
    }

    [[nodiscard]] auto cells_x() const -> int32 {
        return voxels.size().x / lod_step;
    }

    [[nodiscard]] auto cells_y() const -> int32 {
        return voxels.size().y / lod_step;
    }

    [[nodiscard]] auto cells_z() const -> int32 {
        return voxels.size().z / lod_step;
    }

    [[nodiscard]] auto cell_empty(
        int32 x, int32 y, int32 z
    ) const -> bool {
        if (lod_step == 1) {
            return voxels.voxel_at({x, y, z}).color.is_empty();
        }
        return !lod_cells->test(x, y, z);
    }

    [[nodiscard]] auto cell_offset(
        int32 x, int32 y, int32 z
    ) const -> int32 {
        return (((z * cells_y()) + y) * cells_x()) + x;
    }

    [[nodiscard]] auto cell_inside(
        vec3i cell
    ) const -> bool {
        return cell.x >= 0 && cell.y >= 0 && cell.z >= 0 && cell.x < cells_x() &&
            cell.y < cells_y() && cell.z < cells_z();
    }

    [[nodiscard]] auto cell_index(
        int32 x, int32 y, int32 z
    ) const -> color_id {
        if (lod_step == 1) {
            return voxels.voxel_at({x, y, z}).color;
        }
        return lod_indices[cell_offset(x, y, z)];
    }

    [[nodiscard]] auto cell_material(
        int32 x, int32 y, int32 z
    ) const -> material_id {
        if (lod_step == 1) {
            return voxels.voxel_at({x, y, z}).material;
        }
        return lod_materials[cell_offset(x, y, z)];
    }

    [[nodiscard]] auto cell_state_code(
        int32 x, int32 y, int32 z
    ) const -> uint8 {
        if (lod_step == 1) {
            return shown_code(voxels.state_at({x, y, z}));
        }
        return lod_state_codes[cell_offset(x, y, z)];
    }
};

class simple_mesh_generator {
public:
    [[nodiscard]]
    static auto generate_mesh_data(mesh_source src, mesh_options opts = {}) -> mesh;

private:
    static auto add_cube_face(
        std::vector<quad>& quads,
        mesh_source src,
        int32 x,
        int32 y,
        int32 z,
        spatial::cube::face face,
        color_id voxel_id,
        mesh_options opts
    ) -> void;

    [[nodiscard]]
    static auto is_face_visible(
        mesh_source src, int32 x, int32 y, int32 z, spatial::cube::face face
    ) -> bool;
};

struct face_mask_cell {
    color_id index;
    material_id material;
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

    std::unique_ptr<vw::content::voxel_occupancy> occupancy;
    bool occupancy_valid = false;

    std::unique_ptr<vw::content::voxel_occupancy> lod_cells;
    std::unique_ptr<vw::content::voxel_occupancy> leaves;
    std::vector<color_id> lod_indices;
    std::vector<material_id> lod_materials;
    std::vector<uint8> lod_state_codes;
    std::vector<uint64> lod_known;
    vw::content::model_boundary lod_boundary;

    vw::content::chunk_link_scratch link_scratch;

    auto clear() -> void {
        quads.clear();
    }
};

class strip_mesh_generator {
public:
    [[nodiscard]]
    static auto generate_mesh_data(
        mesh_generation_storage& storage, mesh_source src, mesh_options opts = {}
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
        mesh_generation_storage& storage, mesh_source src, mesh_options opts = {}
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
        mesh_options opts,
        const detail::mesh_pages& pages
    ) -> void;
};
}  // namespace vw::gfx

export template <>
struct std::hash<vw::gfx::mesh_key> {
    auto operator()(
        const vw::gfx::mesh_key& key
    ) const noexcept -> std::size_t {
        const auto hash = std::hash<vw::content::model_id>{}(key.id);
        return hash ^ (key.level + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2));
    }
};
