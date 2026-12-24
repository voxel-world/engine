module vw.testbed;

import std;
import vw.core;
import vw.world;
import vw.gfx;

namespace vw::testbed {
namespace {

constexpr log::log_category lc_{"cameras"};

auto eye(
    const testbed_app& stand, const camera_hint& hint
) -> vec3f {
    return hint.target ?
        hint.offset :
        vec3f{hint.offset.x, stand.altitude() + hint.offset.y, hint.offset.z};
}

struct fly_pose {
    vec2f offset{};
    vec2f heading{1.0f, 0.0f};
    float32 yaw = 90.0f;
};

constexpr float64 sweep_row_step = 30000.0;

auto fly_pose_at(
    float64 travelled, float64 span
) -> fly_pose {
    if (span <= 0.0) {
        return {.offset = {static_cast<float32>(travelled), 0.0f}};
    }
    const float64 along  = travelled + span;
    const float64 period = (2.0 * span) + sweep_row_step;
    const float64 row    = std::floor(along / period);
    const float64 rest   = along - (row * period);
    const bool forward   = std::fmod(row, 2.0) == 0.0;
    const float64 side   = forward ? 1.0 : -1.0;
    const float64 z      = row * sweep_row_step;
    if (rest < 2.0 * span) {
        return {
            .offset  = {static_cast<float32>(side * (rest - span)), static_cast<float32>(z)},
            .heading = {static_cast<float32>(side), 0.0f},
            .yaw     = forward ? 90.0f : -90.0f
        };
    }
    return {
        .offset =
            {static_cast<float32>(side * span), static_cast<float32>(z + rest - (2.0 * span))},
        .heading = {0.0f, 1.0f},
        .yaw     = 0.0f
    };
}

constexpr float32 rise_height           = 3000.0f;
constexpr float32 rise_units_per_second = 1500.0f;

auto back_and_forth(
    float32 travelled, float32 span
) -> float32 {
    const float32 along = std::fmod(travelled, 2.0f * span);
    return along < span ? along : (2.0f * span) - along;
}

auto risen_eye(
    const testbed_app& stand, const camera_hint& hint, float32 seconds
) -> vec3f {
    const auto from = eye(stand, hint);
    return {from.x, from.y + back_and_forth(seconds * rise_units_per_second, rise_height), from.z};
}

struct camera_entry {
    std::string_view name;
    auto (*build)(testbed_app&) -> std::unique_ptr<camera_rig>;
};

template <typename Rig>
constexpr auto entry_for(
    std::string_view name
) -> camera_entry {
    return {name, [](testbed_app& stand) -> std::unique_ptr<camera_rig> {
                return std::make_unique<Rig>(stand);
            }};
}

const std::array<camera_entry, 11> camera_table{{
    entry_for<parked_rig>("parked"),
    entry_for<spin_rig>("spin"),
    entry_for<walk_rig>("walk"),
    entry_for<fly_rig>("fly"),
    entry_for<ring_rig>("ring"),
    entry_for<orbit_rig>("orbit"),
    entry_for<cave_rig>("cave"),
    entry_for<rise_rig>("rise"),
    entry_for<nod_rig>("nod"),
    entry_for<sway_rig>("sway"),
    entry_for<free_rig>("free"),
}};

}  // namespace

auto frame_camera(
    vec3f center, vec3f half_extents, float32 vertical_fov, float32 aspect, float32 elevation
) -> camera_hint {
    const float32 vertical   = math::radians(vertical_fov * 0.5F);
    const float32 horizontal = std::atan(std::tan(vertical) * aspect);
    const float32 distance =
        math::length(half_extents) * 1.1F / std::sin(std::min(vertical, horizontal));
    const float32 angle = math::radians(elevation);
    return {
        .offset = center + vec3f{0.0F, std::sin(angle) * distance, std::cos(angle) * distance},
        .pitch  = -elevation,
        .yaw    = 180.0F,
        .target = center,
        .half_extents = half_extents,
    };
}

auto parked_rig::drive(
    const camera_hint& hint, float32
) -> void {
    auto& camera = stand().camera();
    camera.set_position(eye(stand(), hint));
    camera.set_rotation(hint.pitch, hint.yaw);
}

auto spin_rig::drive(
    const camera_hint& hint, float32
) -> void {
    auto& camera = stand().camera();
    camera.set_position(eye(stand(), hint));
    camera.set_rotation(
        hint.pitch, hint.yaw + static_cast<float32>(frame_) * hint.degrees_per_frame
    );
    if (stand().is_bench_ready()) {
        ++frame_;
    }
}

auto walk_rig::drive(
    const camera_hint& hint, float32
) -> void {
    if (!stand().is_bench_ready()) {
        return;
    }

    const auto from = eye(stand(), hint);

    auto& camera = stand().camera();
    camera.set_position({
        from.x + (static_cast<float32>(frame_++) * per_frame),
        from.y + path_clearance,
        from.z,
    });
    camera.set_rotation(hint.pitch, 90.0f);
}

auto fly_rig::drive(
    const camera_hint& hint, float32
) -> void {
    const auto now     = std::chrono::steady_clock::now();
    const float32 real = last_ ? std::chrono::duration<float32>(now - *last_).count() : 0.0f;
    last_              = now;

    if (stand().is_bench_ready() && !stand().world_waiting()) {
        travelled_ += float64{stand().fly_speed()} * float64{real};
    }

    const auto from = eye(stand(), hint);
    const auto pose = fly_pose_at(travelled_, stand().fly_sweep());
    const vec2f at{from.x + pose.offset.x, from.z + pose.offset.y};

    const auto cleared = [](float32 ground) -> float32 { return ground + clearance; };
    const float32 wanted =
        ground_ahead_(at, pose.heading)
            .transform(cleared)
            .value_or(height_.value_or(from.y + clearance));
    height_ = height_ ?
        *height_ + ((wanted - *height_) * std::min(1.0f, real * climbs_per_second)) :
        wanted;

    auto& camera = stand().camera();
    camera.set_position({at.x, *height_, at.y});
    camera.set_rotation(hint.pitch, pose.yaw);
}

auto ring_rig::drive(
    const camera_hint& hint, float32
) -> void {
    const auto unit         = static_cast<float32>(stand().world_units_per_voxel());
    const float32 radius    = stand().ring_radius_chunks() * static_cast<float32>(ecs::chunk::size);
    const float32 travelled = static_cast<float32>(frame_) * stand().ring_voxels_per_frame();
    const float32 angle     = radius > 0.0f ? travelled / radius : 0.0f;
    const vec3f centre      = eye(stand(), hint);

    auto& camera = stand().camera();
    camera.set_position(
        centre + (vec3f{std::cos(angle) * radius, lift_voxels, std::sin(angle) * radius} * unit)
    );
    camera.set_rotation(pitch, math::degrees(std::atan2(-std::sin(angle), std::cos(angle))));
    if (stand().is_bench_ready()) {
        ++frame_;
    }
}

auto fly_rig::ground_ahead_(
    vec2f at, vec2f heading
) const -> std::optional<float32> {
    const auto scale   = static_cast<float32>(stand().world_units_per_voxel());
    const auto voxel_x = static_cast<int32>(std::floor(at.x / scale));
    const auto voxel_z = static_cast<int32>(std::floor(at.y / scale));

    std::optional<int32> highest;
    for (int32 ahead = 0; ahead <= columns_ahead; ++ahead) {
        const auto surface = stand().terrain().relief().surface_height_at(
            voxel_x + (ahead * ecs::chunk::size * static_cast<int32>(heading.x)),
            voxel_z + (ahead * ecs::chunk::size * static_cast<int32>(heading.y))
        );
        if (surface) {
            highest = highest ? std::max(*highest, *surface) : *surface;
        }
    }
    return highest.transform([scale](int32 voxels) -> float32 {
        return static_cast<float32>(voxels) * scale;
    });
}

auto cave_rig::find_pocket_() const -> std::optional<vec3f> {
    const auto& grid  = stand().grid();
    const auto scale  = stand().world_units_per_voxel();
    const auto scalef = static_cast<float32>(scale);

    enum class cell : uint8 { unknown, air, solid };

    const auto cell_at = [&grid, scale](vec3i at) -> cell {
        const vec3i world{at.x * scale, at.y * scale, at.z * scale};
        const vec3i chunk = grid.world_to_chunk_coord(world);
        if (!grid.has_chunk(chunk) && grid.chunk_kind(chunk) != ecs::world_chunk_kind::stone) {
            return cell::unknown;
        }
        return grid.get_color(world).is_empty() ? cell::air : cell::solid;
    };

    const auto air_around = [&cell_at](vec3i at) -> bool {
        for (int32 dy = -clearance; dy <= clearance; ++dy) {
            for (int32 dz = -clearance; dz <= clearance; ++dz) {
                for (int32 dx = -clearance; dx <= clearance; ++dx) {
                    if (cell_at({at.x + dx, at.y + dy, at.z + dz}) != cell::air) {
                        return false;
                    }
                }
            }
        }
        return true;
    };

    static constexpr std::array<vec3i, 6> ways{{
        {1, 0, 0},
        {-1, 0, 0},
        {0, 1, 0},
        {0, -1, 0},
        {0, 0, 1},
        {0, 0, -1},
    }};

    const auto walled_in = [&cell_at](vec3i at) -> bool {
        return std::ranges::all_of(ways, [&](vec3i way) {
            for (int32 step = clearance + 1; step <= wall_reach; ++step) {
                const cell found = cell_at({
                    at.x + (way.x * step),
                    at.y + (way.y * step),
                    at.z + (way.z * step),
                });
                if (found != cell::air) {
                    return found == cell::solid;
                }
            }
            return false;
        });
    };

    for (int32 ring = 0; ring <= search_rings; ++ring) {
        for (int32 cz = -ring; cz <= ring; ++cz) {
            for (int32 cx = -ring; cx <= ring; ++cx) {
                if (std::max(std::abs(cx), std::abs(cz)) != ring) {
                    continue;
                }

                const vec3i column{cx * column_step, 0, cz * column_step};

                const auto surface = grid.get_surface_voxel_y(column.x, column.z);
                if (!surface) {
                    continue;
                }

                for (int32 y = *surface - min_depth; y > probe_bottom; y -= probe_step) {
                    const vec3i at{column.x, y, column.z};
                    if (cell_at(at) != cell::air || !air_around(at) || !walled_in(at)) {
                        continue;
                    }

                    return vec3f{
                        static_cast<float32>(at.x) * scalef,
                        static_cast<float32>(at.y) * scalef,
                        static_cast<float32>(at.z) * scalef,
                    };
                }
            }
        }
    }

    return std::nullopt;
}

auto cave_rig::drive(
    const camera_hint& hint, float32
) -> void {
    if (!pocket_ && stand().is_bench_ready()) {
        pocket_ = find_pocket_();
        if (pocket_) {
            log::info(
                lc_, "cave: standing in a pocket at {}, {}, {}", pocket_->x, pocket_->y, pocket_->z
            );
        } else if (!warned_) {
            log::warn(lc_, "cave: no walled pocket in reach, the camera stays above ground");
            warned_ = true;
        }
    }

    auto& camera = stand().camera();
    if (!pocket_) {
        camera.set_position(eye(stand(), hint));
        camera.set_rotation(hint.pitch, hint.yaw);
        return;
    }

    camera.set_position(*pocket_);
    camera.set_rotation(0.0f, static_cast<float32>(frame_++) * hint.degrees_per_frame);
}

auto orbit_rig::drive(
    const camera_hint& hint, float32
) -> void {
    if (!stand().is_bench_ready()) {
        return;
    }

    const float32 angle = static_cast<float32>(frame_++) * hint.degrees_per_frame;
    const float32 rad   = math::radians(angle);

    const vec3f center = hint.target.value_or(eye(stand(), hint));
    const vec3f offset =
        hint.target ? hint.offset - *hint.target : vec3f{0.0F, path_clearance, radius};
    const float32 radial_x   = offset.x * std::cos(rad) + offset.z * std::sin(rad);
    const float32 radial_z   = offset.z * std::cos(rad) - offset.x * std::sin(rad);
    const float32 horizontal = std::sqrt(radial_x * radial_x + radial_z * radial_z);

    auto& camera = stand().camera();
    camera.set_position(center + vec3f{radial_x, offset.y, radial_z});
    camera.set_rotation(
        math::degrees(std::atan2(-offset.y, horizontal)),
        math::degrees(std::atan2(-radial_x, -radial_z))
    );
}

auto rise_rig::drive(
    const camera_hint& hint, float32 delta_time
) -> void {
    seconds_ += delta_time;

    auto& camera = stand().camera();
    camera.set_position(risen_eye(stand(), hint, seconds_));
    camera.set_rotation(hint.pitch, hint.yaw);
}

auto nod_rig::drive(
    const camera_hint& hint, float32 delta_time
) -> void {
    seconds_ += delta_time;

    const float32 pitch =
        back_and_forth(seconds_ * degrees_per_second, 2.0f * swing_degrees) - swing_degrees;

    auto& camera = stand().camera();
    camera.set_position(risen_eye(stand(), hint, seconds_));
    camera.set_rotation(pitch, hint.yaw);
}

auto sway_rig::drive(
    const camera_hint& hint, float32
) -> void {
    auto& camera = stand().camera();
    camera.set_rotation(hint.pitch, hint.yaw);
    const float32 along =
        back_and_forth(static_cast<float32>(frame_) * voxels_per_frame, 2.0f * span_voxels) -
        span_voxels;
    const auto unit = static_cast<float32>(stand().world_units_per_voxel());
    camera.set_position(
        eye(stand(), hint) + (camera.get_right() * (along * unit)) -
        (camera.get_forward() * (back_voxels * unit))
    );
    if (stand().is_bench_ready()) {
        ++frame_;
    }
}

auto free_rig::drive(
    const camera_hint& hint, float32 delta_time
) -> void {
    if (!initialized_ && stand().world_ready() && stand().is_bench_ready()) {
        stand().camera().set_position(eye(stand(), hint));
        stand().camera().set_rotation(hint.pitch, hint.yaw);
        initialized_ = true;
    }
    if (!stand().world_waiting()) {
        stand().camera_controller().update(delta_time);
    }
}

auto find_camera(
    std::string_view name
) -> std::optional<camera_factory> {
    const auto found = std::ranges::find(camera_table, name, &camera_entry::name);
    if (found == camera_table.end()) {
        return std::nullopt;
    }

    return camera_factory{found->build};
}

auto camera_names() -> std::vector<std::string_view> {
    std::vector<std::string_view> names;
    names.reserve(camera_table.size());
    for (const auto& entry : camera_table) {
        names.push_back(entry.name);
    }
    return names;
}

}  // namespace vw::testbed
