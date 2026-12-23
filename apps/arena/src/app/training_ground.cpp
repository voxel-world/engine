module vw.arena;

import std;

import vw.core;
import vw.world;

namespace vw::arena {
namespace {

constexpr int32 half_size        = 64;
constexpr int32 clear_height     = 64;
constexpr int32 wall_height      = 3;
constexpr int32 piece_side       = 32;
constexpr int32 frames_per_piece = 3;

constexpr color_id floor_stone  = color_ids::gray[8];
constexpr color_id wall_stone   = color_ids::gray[4];
constexpr color_id step_stone   = color_ids::gray[11];
constexpr color_id pillar_wood  = color_ids::brown[4];
constexpr color_id trench_floor = color_ids::gray[6];

}  // namespace

training_ground::training_ground(
    ecs::world& world, vec2i centre
)
    : world_{&world}, centre_{centre} {
    const auto post = [&](int32 x, int32 z) { skeleton_posts_.push_back(post_of_(x, z)); };
    post(0, 22);
    post(0, 34);
    post(31, 0);
    post(0, -29);
    post(4, -31);
    post(-35, 0);
    post(-31, 29);
    post(31, -26);
    post(-26, -28);
    post(-31, -24);
    post(-22, -33);
    post(39, 33);
    post(54, 31);
    post(-40, -49);
    ally_posts_.push_back(post_of_(-4, -3));
    ally_posts_.push_back(post_of_(4, -3));
    for (const vec2i at : torch_offsets()) {
        torch_posts_.push_back(post_of_(at.x, at.y));
    }
}

auto training_ground::torch_offsets() -> std::span<const vec2i> {
    static constexpr std::array<vec2i, 10> offsets{{
        {-8, 12},
        {8, 12},
        {-6, 6},
        {19, -10},
        {19, 10},
        {18, -26},
        {-4, -30},
        {-22, 1},
        {-35, 25},
        {53, 32},
    }};
    return offsets;
}

auto training_ground::post_of_(
    int32 x, int32 z
) const -> vec2f {
    const auto* grid   = world_->system<ecs::world_grid_system>().grid();
    const float32 unit = grid != nullptr ?
        static_cast<float32>(grid->world_units_per_voxel()) :
        static_cast<float32>(ecs::default_world_units_per_voxel);
    return {
        (static_cast<float32>(centre_.x + x) + 0.5f) * unit,
        (static_cast<float32>(centre_.y + z) + 0.5f) * unit,
    };
}

auto training_ground::player_post() const -> vec2f {
    return post_of_(0, 0);
}

auto training_ground::skeleton_posts() const -> std::span<const vec2f> {
    return skeleton_posts_;
}

auto training_ground::ally_posts() const -> std::span<const vec2f> {
    return ally_posts_;
}

auto training_ground::torch_posts() const -> std::span<const vec2f> {
    return torch_posts_;
}

auto training_ground::is_archer_post(
    std::size_t index
) const -> bool {
    constexpr std::array<std::size_t, 3> archers{4, 12, 13};
    return std::ranges::find(archers, index) != archers.end();
}

auto training_ground::is_built() const -> bool {
    return planned_ && next_fill_ >= fills_.size();
}

auto training_ground::built_share() const -> float32 {
    if (!planned_ || fills_.empty()) {
        return 0.0f;
    }
    return static_cast<float32>(next_fill_) / static_cast<float32>(fills_.size());
}

auto training_ground::columns_loaded_(
    const ecs::world_grid& grid
) const -> bool {
    const int32 unit = grid.world_units_per_voxel();
    const vec3i low  = grid.world_to_chunk_coord(
        vec3i{(centre_.x - half_size) * unit, 0, (centre_.y - half_size) * unit}
    );
    const vec3i high = grid.world_to_chunk_coord(
        vec3i{(centre_.x + half_size) * unit, 0, (centre_.y + half_size) * unit}
    );
    for (int32 x = low.x; x <= high.x; ++x) {
        for (int32 z = low.z; z <= high.z; ++z) {
            if (!grid.has_column({x, z})) {
                return false;
            }
        }
    }
    return true;
}

auto training_ground::plan_(
    int32 floor_y
) -> void {
    const int32 top = floor_y + 1;
    const auto put  = [&](vec3i low, vec3i high, voxel with, bool only_empty = false) {
        for (int32 z = low.z; z <= high.z; z += piece_side) {
            for (int32 x = low.x; x <= high.x; x += piece_side) {
                fills_.push_back({
                    {centre_.x + x, low.y, centre_.y + z},
                    {
                        centre_.x + std::min(x + piece_side - 1, high.x),
                        high.y,
                        centre_.y + std::min(z + piece_side - 1, high.z),
                    },
                    with,
                    only_empty,
                });
            }
        }
    };
    const auto raise = [&](int32 x0, int32 z0, int32 x1, int32 z1, int32 height, color_id with) {
        put({x0, top, z0}, {x1, top + height - 1, z1}, with);
    };
    const auto wall = [&](int32 x0, int32 z0, int32 x1, int32 z1) {
        raise(x0, z0, x1, z1, wall_height, wall_stone);
    };

    put({-half_size, top, -half_size},
        {half_size, top + clear_height - 1, half_size},
        color_ids::air);
    put({-half_size, floor_y, -half_size}, {half_size, floor_y, half_size}, floor_stone);
    put({-half_size, floor_y - 3, -half_size},
        {half_size, floor_y - 1, half_size},
        floor_stone,
        true);

    wall(-12, 14, 12, 14);

    wall(-6, 30, 6, 30);
    wall(-6, 31, -6, 38);
    wall(6, 31, 6, 38);

    wall(14, -14, 14, -1);
    wall(14, 1, 14, 14);
    wall(24, -14, 24, 7);
    wall(24, 10, 24, 14);

    raise(-3, -18, 3, -17, 1, step_stone);
    raise(-3, -20, 3, -19, 2, step_stone);
    raise(-3, -22, 3, -21, 3, step_stone);
    raise(-6, -35, 6, -23, 4, step_stone);

    for (int32 x = -30; x <= -15; x += 3) {
        for (int32 z = -9; z <= 9; z += 3) {
            raise(x, z, x, z, wall_height, pillar_wood);
        }
    }

    wall(-38, 22, -24, 22);
    wall(-38, 23, -38, 36);
    wall(-24, 23, -24, 36);
    wall(-38, 36, -33, 36);
    wall(-30, 36, -24, 36);

    put({20, floor_y - 1, -40}, {22, floor_y, -28}, color_ids::air);
    put({20, floor_y - 1, -25}, {22, floor_y, -12}, color_ids::air);
    put({20, floor_y - 2, -40}, {22, floor_y - 2, -12}, trench_floor);

    raise(37, 22, 41, 23, 1, step_stone);
    raise(37, 24, 41, 25, 2, step_stone);
    raise(34, 26, 44, 38, 3, step_stone);
    raise(45, 30, 46, 34, 4, step_stone);
    raise(47, 30, 48, 34, 5, step_stone);
    raise(49, 26, 58, 38, 6, step_stone);
    for (int32 step = 1; step <= 5; ++step) {
        raise(52, 38 + step, 55, 38 + step, 6 - step, step_stone);
    }

    raise(-46, -44, -45, -42, 1, step_stone);
    raise(-48, -44, -47, -42, 2, step_stone);
    raise(-53, -50, -49, -42, 2, step_stone);
    raise(-48, -50, -47, -48, 3, step_stone);
    raise(-46, -50, -45, -48, 4, step_stone);
    raise(-44, -52, -36, -46, 4, step_stone);

    plan_light_corner_(floor_y);
    plan_static_lights_(floor_y);

    planned_ = true;
}

auto training_ground::plan_light_corner_(
    int32 floor_y
) -> void {
    const int32 top = floor_y + 1;
    const auto put  = [&](vec3i low, vec3i high, voxel with) {
        fills_.push_back({
            {centre_.x + low.x, low.y, centre_.y + low.z},
            {centre_.x + high.x, high.y, centre_.y + high.z},
            with,
        });
    };
    const voxel stone{wall_stone};
    const voxel air{color_ids::air};

    put({4, top, 2}, {12, top + 5, 12}, stone);
    put({5, top, 3}, {11, top + 4, 11}, air);
    put({4, top, 5}, {4, top + 3, 8}, air);
    put({8, top, 3}, {8, top + 4, 8}, stone);
    put({11, top + 2, 3}, {11, top + 2, 3}, voxel{color_ids::red[6], material_ids::fire});

    const voxel rune{color_ids::blue[7], material_ids::glow};
    put({4, top + 2, 10}, {4, top + 2, 12}, rune);
    put({4, top + 1, 11}, {4, top + 3, 11}, rune);

    put({5, floor_y, 0}, {11, floor_y, 1}, voxel{color_ids::red[8], material_ids::lava});
    put({8, top, -1}, {8, top + 2, -1}, stone);
}

auto training_ground::plan_static_lights_(
    int32 floor_y
) -> void {
    const int32 top = floor_y + 1;
    const auto put  = [&](vec3i low, vec3i high, voxel with) {
        fills_.push_back({
            {centre_.x + low.x, low.y, centre_.y + low.z},
            {centre_.x + high.x, high.y, centre_.y + high.z},
            with,
        });
    };
    const voxel stone{wall_stone};
    const voxel fire{color_ids::amber[8], material_ids::fire};
    const voxel lamp{color_ids::amber[10], material_ids::lamp};

    const auto brazier = [&](int32 x, int32 z) {
        put({x, top, z}, {x, top + 1, z}, stone);
        put({x, top + 2, z}, {x, top + 2, z}, fire);
    };
    brazier(-12, -12);
    brazier(30, 18);
    brazier(-18, 16);
    brazier(-6, -38);

    put({-18, top + wall_height - 1, 3}, {-18, top + wall_height - 1, 3}, lamp);
    put({-27, top + wall_height - 1, -6}, {-27, top + wall_height - 1, -6}, lamp);

    put({24, top + 1, -6}, {24, top + 1, -6}, lamp);
    put({24, top + 1, 0}, {24, top + 1, 0}, lamp);
    put({14, top + 1, -10}, {14, top + 1, -8}, voxel{color_ids::blue[7], material_ids::glow});
}

auto training_ground::build_some() -> void {
    auto* grid = world_->system<ecs::world_grid_system>().grid();
    if (grid == nullptr || is_built()) {
        return;
    }
    if (!planned_) {
        if (!columns_loaded_(*grid)) {
            return;
        }
        const auto surface = grid->get_surface_voxel_y(centre_.x, centre_.y);
        if (!surface) {
            return;
        }
        plan_(*surface);
    }

    if (++frames_waited_ < frames_per_piece) {
        return;
    }
    frames_waited_ = 0;

    constexpr std::chrono::microseconds idle_scan_budget{1000};
    const auto began = std::chrono::steady_clock::now();

    while (next_fill_ < fills_.size()) {
        const fill& now = fills_[next_fill_++];
        if (grid->fill_voxels(now.low, now.high, now.with, now.only_empty) > 0) {
            return;
        }
        if (std::chrono::steady_clock::now() - began > idle_scan_budget) {
            frames_waited_ = frames_per_piece;
            return;
        }
    }
}

}  // namespace vw::arena
