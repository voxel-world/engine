module vw.testbed;

import std;
import vw.core;
import vw.world;
import vw.world.content;
import vw.gfx;

namespace vw::testbed {
namespace {

constexpr int32 sides_half         = 54;
constexpr int32 sides_height       = 24;
constexpr int32 sides_rock         = 4;
constexpr int32 sides_spacing      = 36;
constexpr int32 sides_columns      = 3;
constexpr int32 sides_stations     = 9;
constexpr int32 sides_hero_station = 8;
constexpr float32 sides_flame_lift = 2.5F;
constexpr int32 sides_pillar_tall  = 4;
constexpr float32 sides_turn       = 40.0F;
constexpr float32 sides_sway       = 0.6F;

struct side_torch {
    int32 x = 0;
    int32 z = 0;
};

auto station_torches(
    int32 station
) -> std::vector<side_torch> {
    const std::vector<side_torch> west{{-3, 0}};
    const std::vector<side_torch> east{{3, 0}};
    const std::vector<side_torch> west_group{{-3, -1}, {-3, 0}, {-3, 1}};
    const std::vector<side_torch> east_group{{3, -1}, {3, 0}, {3, 1}};
    const auto joined =
        [](std::initializer_list<std::vector<side_torch>> parts) -> std::vector<side_torch> {
        std::vector<side_torch> all;
        for (const auto& part : parts) {
            all.insert(all.end(), part.begin(), part.end());
        }
        return all;
    };
    switch (station) {
        case 0:
            return west;
        case 1:
            return west_group;
        case 2:
            return joined({west, east});
        case 3:
            return joined({west, east_group});
        case 4:
            return joined({west_group, east_group});
        case 5:
            return joined({west, east, {{0, 3}}});
        case 6:
            return joined({west, east, {{0, 3}, {0, -3}}});
        case 7:
            return {{-3, 0}, {3, 0}, {0, 3}, {0, -3}, {-2, -2}, {-2, 2}, {2, -2}, {2, 2}};
        default:
            return {{3, 0}};
    }
}

auto station_centre(
    int32 station
) -> vec3i {
    return {
        ((station % sides_columns) - 1) * sides_spacing,
        0,
        ((station / sides_columns) - 1) * sides_spacing,
    };
}

}  // namespace

auto torch_scene::build_sides_() -> bool {
    auto& grid   = stand().grid();
    int32 lowest = std::numeric_limits<int32>::max();
    for (int32 z = -sides_half - 2; z <= sides_half + 2; z += 4) {
        for (int32 x = -sides_half - 2; x <= sides_half + 2; x += 4) {
            const auto surface = grid.get_surface_voxel_y(x, z);
            if (!surface) {
                return false;
            }
            lowest = std::min(lowest, *surface);
        }
    }
    const int32 ceiling = lowest - sides_rock;
    floor_              = ceiling - sides_height;
    {
        auto edit = grid.begin_edit();
        if (!edit) {
            return false;
        }
        const auto count = [this](std::expected<uint32, ecs::world_edit_error> written) -> bool {
            if (!written) {
                return false;
            }
            voxels_ += *written;
            return true;
        };
        const voxel stone{color_ids::gray[8]};
        if (!count(edit->fill_voxels(
                {-sides_half - 2, floor_ - 2, -sides_half - 2},
                {sides_half + 2, ceiling + 1, sides_half + 2},
                stone
            ))) {
            return false;
        }
        if (!count(edit->carve(
                {-sides_half, floor_, -sides_half}, {sides_half, ceiling - 1, sides_half}
            ))) {
            return false;
        }
        if (pillars_) {
            for (int32 station = 0; station < sides_stations; ++station) {
                const vec3i centre = station_centre(station);
                if (station != sides_hero_station &&
                    !count(edit->fill_voxels(
                        {centre.x - 1, floor_, centre.z - 1},
                        {centre.x, floor_ + sides_pillar_tall - 1, centre.z},
                        stone
                    ))) {
                    return false;
                }
            }
        }
        if (!edit->commit()) {
            return false;
        }
    }

    auto& world  = stand().world();
    auto& models = world.system<ecs::model_system>();
    for (int32 station = 0; station < sides_stations; ++station) {
        const vec3i centre = station_centre(station);
        if (station == sides_hero_station) {
            static_cast<void>(place_hero_({centre.x, floor_, centre.z}));
        } else if (!pillars_) {
            const auto body =
                world.create()
                    .with<ecs::transform_component>()
                    .with<ecs::spatial_component>()
                    .with<ecs::model_component>()
                    .get_entity();
            models.assign_static(body, body_model_).value();
            const vec3f home{
                static_cast<float32>(centre.x),
                static_cast<float32>(floor_),
                static_cast<float32>(centre.z)
            };
            world.edit<ecs::transform_component>(body).set_position(world_at_(home));
            standers_.push_back({
                .body  = body,
                .home  = home,
                .phase = static_cast<float32>(station),
            });
        }
        for (const side_torch& at : station_torches(station)) {
            const auto torch =
                world.create()
                    .with<ecs::transform_component>()
                    .with<ecs::light_component>()
                    .get_entity();
            world.edit<ecs::transform_component>(torch).set_position(world_at_({
                static_cast<float32>(centre.x + at.x) + 0.5F,
                static_cast<float32>(floor_) + sides_flame_lift,
                static_cast<float32>(centre.z + at.z) + 0.5F,
            }));
            world.edit<ecs::light_component>(torch) = torch_light_(false);
            ++torches_;
        }
    }
    return true;
}

auto torch_scene::drift_sides_() -> void {
    if (drift_ <= 0.0F || standers_.empty() || !stand().is_bench_ready()) {
        return;
    }
    auto& world         = stand().world();
    const float32 phase = static_cast<float32>(drift_frames_++) * drift_;
    for (const stander& one : standers_) {
        const float32 turn = phase + one.phase;
        vec3f at           = one.home;
        at.x += std::sin(turn) * sides_sway;
        world.edit<ecs::transform_component>(one.body).set_position(world_at_(at));
        world.edit<ecs::transform_component>(one.body).set_rotation(
            math::euler_to_quat({0.0F, math::radians(sides_turn * std::sin(turn * 0.7F)), 0.0F})
        );
    }
}

auto torch_scene::sides_pose_() const -> camera_hint {
    vec3f eye{0.5F, static_cast<float32>(floor_ + 22), static_cast<float32>(-sides_half + 1)};
    float32 pitch = -52.0F;
    if (station_ >= 0 && station_ < sides_stations) {
        const vec3i centre = station_centre(station_);
        eye                = {
            static_cast<float32>(centre.x) + 0.5F,
            static_cast<float32>(floor_ + 8),
            static_cast<float32>(centre.z - 6),
        };
        pitch = -48.0F;
    }
    const vec3f at = world_at_(eye);
    return camera_hint{.offset = at, .pitch = pitch, .yaw = 0.0F, .target = at};
}

}  // namespace vw::testbed
