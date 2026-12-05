module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.world;
import vw.gfx;

namespace vw::testbed {
namespace {

constexpr log::log_category lc_{"corridors"};

constexpr int32 half_span = corridors_scene::span_voxels / 2;

constexpr auto room_middle(
    int32 room
) -> int32 {
    return -half_span + (room * corridors_scene::room_voxels) + (corridors_scene::room_voxels / 2);
}

}  // namespace

corridors_scene::corridors_scene(
    testbed_app& stand, const arg_reader&
)
    : scene{stand} {}

auto corridors_scene::default_camera() const -> camera_hint {
    return framing_.value_or(camera_hint{});
}

auto corridors_scene::is_ready() const -> bool {
    return built_ || failed_;
}

auto corridors_scene::on_world_ready() -> void {
    if (!build_()) {
        failed_ = true;
        log::error(lc_, "the dungeon could not be built under the terrain");
        return;
    }
    built_ = true;

    const auto scale = static_cast<float32>(stand().world_units_per_voxel());
    const vec3f eye{
        (static_cast<float32>(room_middle(0)) + 0.5F) * scale,
        (static_cast<float32>(floor_voxel_ + eye_height_voxels) + 0.5F) * scale,
        (static_cast<float32>(room_middle(sight_room_row)) + 0.5F) * scale,
    };
    framing_ = camera_hint{
        .offset = eye,
        .pitch  = -4.0F,
        .yaw    = 90.0F,
        .target = eye,
    };
}

auto corridors_scene::build_() -> bool {
    auto& grid = stand().grid();

    int32 lowest_surface = std::numeric_limits<int32>::max();
    for (int32 z = -half_span; z <= half_span; z += room_voxels / 3) {
        for (int32 x = -half_span; x <= half_span; x += room_voxels / 3) {
            const auto surface = grid.get_surface_voxel_y(x, z);
            if (!surface) {
                return false;
            }
            lowest_surface = std::min(lowest_surface, *surface);
        }
    }

    const int32 ceiling = lowest_surface - rock_above_voxels;
    floor_voxel_        = ceiling - height_voxels;
    const int32 top     = ceiling - 1;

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

    if (!count(
            edit->carve({-half_span, floor_voxel_, -half_span}, {half_span - 1, top, half_span - 1})
        )) {
        return false;
    }

    const voxel stone{color_ids::gray[8]};
    const int32 door_top = floor_voxel_ + door_height_voxels - 1;

    for (int32 line = 1; line < rooms_per_side; ++line) {
        const int32 at          = -half_span + (line * room_voxels);
        const int32 across_x    = 1 + ((line - 1) % thickest_wall);
        const int32 across_z    = 1 + ((line + 2) % thickest_wall);
        const int32 x_wall_last = at + across_x - 1;
        const int32 z_wall_last = at + across_z - 1;

        if (!count(edit->fill_voxels(
                {at, floor_voxel_, -half_span}, {x_wall_last, top, half_span - 1}, stone
            )) ||
            !count(edit->fill_voxels(
                {-half_span, floor_voxel_, at}, {half_span - 1, top, z_wall_last}, stone
            ))) {
            return false;
        }
        walls_ += 2;

        for (int32 room = 0; room < rooms_per_side; ++room) {
            const int32 door_low  = room_middle(room) - (door_width_voxels / 2);
            const int32 door_high = door_low + door_width_voxels - 1;

            if (!count(
                    edit->carve({at, floor_voxel_, door_low}, {x_wall_last, door_top, door_high})
                )) {
                return false;
            }
            ++doors_;

            if (room % sealed_door_stride != 0) {
                continue;
            }
            if (!count(
                    edit->carve({door_low, floor_voxel_, at}, {door_high, door_top, z_wall_last})
                )) {
                return false;
            }
            ++doors_;
        }
    }

    const voxel lamp{color_ids::amber[8], material_ids::lamp};
    const voxel fire{color_ids::red[6], material_ids::fire};
    for (int32 rz = 0; rz < rooms_per_side; ++rz) {
        for (int32 rx = 0; rx < rooms_per_side; ++rx) {
            const int32 room = (rz * rooms_per_side) + rx;
            const vec3i at{
                -half_span + (rx * room_voxels) + ((room_voxels * 3) / 4),
                top,
                -half_span + (rz * room_voxels) + (room_voxels / 4),
            };
            if (!edit->set_voxel(at, room % fire_lamp_stride == 0 ? fire : lamp)) {
                return false;
            }
            ++lamps_;
        }
    }

    return edit->commit().has_value();
}

auto corridors_scene::collect_report(
    gfx::report& out
) const -> void {
    out.section(name())
        .value("built", built_)
        .value("rooms_per_side", static_cast<int64>(rooms_per_side))
        .value("room_voxels", static_cast<int64>(room_voxels))
        .value("height_voxels", static_cast<int64>(height_voxels))
        .value("thickest_wall", static_cast<int64>(thickest_wall))
        .value("walls", walls_)
        .value("doors", doors_)
        .value("lamps", lamps_)
        .value("voxels_written", voxels_)
        .value("floor_voxel", static_cast<int64>(floor_voxel_));
}

auto corridors_scene::ui() -> void {
    ImGui::Text(
        "corridors: %s, %llu walls, %llu doors, %llu lamps",
        built_ ? "built" : (failed_ ? "failed" : "waiting"),
        static_cast<unsigned long long>(walls_),
        static_cast<unsigned long long>(doors_),
        static_cast<unsigned long long>(lamps_)
    );
}

}  // namespace vw::testbed
