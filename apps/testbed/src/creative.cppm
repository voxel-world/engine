export module vw.testbed.creative;

import std;
import vw.core;
import vw.world;

export namespace vw::testbed {

struct voxel_choice {
    const char* name;
    voxel id;
};

inline constexpr voxel falling_voxel{color_ids::amber[9], material_ids::debug_fall};

inline constexpr std::array<voxel_choice, 16> voxel_menu{{
    {"Stone", color_ids::gray[10]},
    {"Dark stone", color_ids::gray[4]},
    {"Grass", color_ids::green[10]},
    {"Dirt", color_ids::brown[4]},
    {"Sand", color_ids::brown[8]},
    {"White", color_ids::white},
    {"Leaves", voxel{color_ids::green[4], material_ids::leaves}},
    {"Amber lamp", voxel{color_ids::amber[8], material_ids::lamp}},
    {"Lava", voxel{color_ids::red[8], material_ids::lava}},
    {"Blue lamp", voxel{color_ids::blue[8], material_ids::lamp}},
    {"Green lamp", voxel{color_ids::green[8], material_ids::lamp}},
    {"Purple lamp", voxel{color_ids::purple[8], material_ids::lamp}},
    {"White lamp", voxel{color_ids::white, material_ids::lamp}},
    {"Fire", voxel{color_ids::amber[9], material_ids::fire}},
    {"Crystal", voxel{color_ids::blue[8], material_ids::glow}},
    {"Debug fall", falling_voxel},
}};

inline constexpr std::array<int32, 4> brush_sizes{1, 3, 5, 7};

class creative_selection {
public:
    [[nodiscard]] auto selected() const -> std::optional<voxel>;
    [[nodiscard]] auto slot() const -> int32 {
        return slot_;
    }

    [[nodiscard]] auto brush_size() const -> int32 {
        return brush_size_;
    }

    auto select(int32 slot) -> void;
    auto sample(voxel id) -> void;
    auto scroll(float64 offset) -> void;
    auto set_brush_size(int32 side) -> void;

private:
    [[nodiscard]] auto slot_count_() const -> int32;

    int32 slot_       = 0;
    int32 brush_size_ = 1;
    voxel custom_;
    float64 wheel_remainder_ = 0.0;
};

enum class edit_action : uint8 { remove, place, sample, state, torch };

struct voxel_pick {
    vec3i solid_voxel_pos;
    vec3i empty_voxel_pos;
};

using brush_bounds = physics::cell_box;

enum class falling_shape : uint8 { mountain, arch };

[[nodiscard]] constexpr auto falling_layer_size(
    uint32 cells
) -> std::optional<vec2i> {
    switch (cells) {
        case 1000:
            return vec2i{40, 25};
        case 10000:
            return vec2i{100, 100};
        case 25000:
            return vec2i{200, 125};
        case 50000:
            return vec2i{250, 200};
        case 100000:
            return vec2i{400, 250};
        default:
            return std::nullopt;
    }
}

struct formation_cell {
    vec3i offset;
    voxel value;
    int32 resting_y;

    [[nodiscard]] auto resting_offset() const -> vec3i {
        return {offset.x, resting_y, offset.z};
    }
};

struct falling_formation {
    brush_bounds bounds;
    std::vector<formation_cell> cells;

    [[nodiscard]] auto moves_for(uint32 gap) const -> uint64;
    [[nodiscard]] auto stage(ecs::world_edit_transaction& edit, vec3i origin) const
        -> std::expected<void, ecs::world_edit_error>;
};

[[nodiscard]] auto make_falling_formation(falling_shape shape, bool along_x = true)
    -> falling_formation;

[[nodiscard]] auto commit_sleeping(ecs::world& world, ecs::world_edit_transaction& edit)
    -> std::expected<ecs::world_edit_result, ecs::world_edit_error>;

[[nodiscard]] auto pick_voxel(
    const ecs::world_grid& grid, vec3f eye, vec3f direction, int32 reach_voxels
) -> std::optional<voxel_pick>;

[[nodiscard]] auto brush_bounds_for(voxel_pick hit, edit_action action, int32 side)
    -> std::optional<brush_bounds>;

[[nodiscard]] auto apply_brush(
    ecs::world_grid& grid,
    voxel_pick hit,
    edit_action action,
    const creative_selection& selection,
    vec3i camera_cell
) -> std::expected<ecs::world_edit_result, ecs::world_edit_error>;

[[nodiscard]] auto place_sleeping_bridge(ecs::world& world, vec3i center, bool along_x)
    -> std::expected<ecs::world_edit_result, ecs::world_edit_error>;

}  // namespace vw::testbed
