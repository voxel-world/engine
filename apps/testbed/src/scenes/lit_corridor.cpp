module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.world;
import vw.gfx;

namespace vw::testbed {
namespace {

constexpr log::log_category lc_{"lit-corridor"};

using scene_type = lit_corridor_scene;

constexpr int32 hall_end   = scene_type::hall_length - 1;
constexpr int32 turn_low   = scene_type::hall_length - 1 - (2 * scene_type::hall_half_width);
constexpr int32 lava_high  = scene_type::lava_room_low + scene_type::lava_room_side - 1;
constexpr int32 room_near  = -scene_type::hall_half_width - 1;
constexpr int32 room_far   = room_near - scene_type::lava_room_side + 1;
constexpr int32 rune_wall  = scene_type::hall_half_width + 1;
constexpr int32 pillar_low = scene_type::lava_room_low + (scene_type::lava_room_side / 2) - 1;

struct view_pose {
    std::string_view name;
    vec3f eye;
    float32 yaw;
};

constexpr std::array view_poses{
    view_pose{"hall", {2.0F, 0.0F, 0.0F}, 90.0F},
    view_pose{
        "turn", {static_cast<float32>(turn_low + scene_type::hall_half_width), 0.0F, 6.0F}, 0.0F
    },
    view_pose{"lava", {static_cast<float32>(pillar_low + 1), 0.0F, 1.0F}, 180.0F},
    view_pose{
        "rune",
        {static_cast<float32>(scene_type::rune_from + (scene_type::rune_side / 2)), 0.0F, -2.0F},
        0.0F
    },
};

}  // namespace

lit_corridor_scene::lit_corridor_scene(
    testbed_app& stand, const arg_reader& args
)
    : scene{stand}, view_{args.text("--lit-view").value_or("hall")} {
    if (std::ranges::none_of(view_poses, [&](const view_pose& pose) {
            return pose.name == view_;
        })) {
        throw std::runtime_error(
            std::format("unknown --lit-view '{}'; known ones are: hall, turn, lava, rune", view_)
        );
    }
}

auto lit_corridor_scene::default_camera() const -> camera_hint {
    return framing_.value_or(camera_hint{});
}

auto lit_corridor_scene::is_ready() const -> bool {
    return built_ || failed_;
}

auto lit_corridor_scene::on_world_ready() -> void {
    if (!build_()) {
        failed_ = true;
        log::error(lc_, "the corridor could not be built under the terrain");
        return;
    }
    built_ = true;

    const auto pose  = *std::ranges::find(view_poses, view_, &view_pose::name);
    const auto scale = static_cast<float32>(stand().world_units_per_voxel());
    const vec3f eye{
        (pose.eye.x + 0.5F) * scale,
        (static_cast<float32>(floor_voxel_ + eye_height_voxels) + 0.5F) * scale,
        (pose.eye.z + 0.5F) * scale,
    };
    framing_ = camera_hint{
        .offset = eye,
        .pitch  = -6.0F,
        .yaw    = pose.yaw,
        .target = eye,
    };
}

auto lit_corridor_scene::build_() -> bool {
    auto& grid = stand().grid();

    int32 lowest_surface = std::numeric_limits<int32>::max();
    for (int32 z = room_far; z <= turn_length; z += 4) {
        for (int32 x = -hall_half_width; x <= hall_end; x += 4) {
            const auto surface = grid.get_surface_voxel_y(x, z);
            if (!surface) {
                return false;
            }
            lowest_surface = std::min(lowest_surface, *surface);
        }
    }

    const int32 ceiling = lowest_surface - rock_above_voxels;
    floor_voxel_        = ceiling - height_voxels;
    const int32 floor   = floor_voxel_;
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

    const voxel stone{color_ids::gray[8]};
    const voxel fire{color_ids::red[6], material_ids::fire};
    const voxel lava{color_ids::red[8], material_ids::lava};
    const voxel rune{color_ids::blue[7], material_ids::glow};

    if (!count(edit->fill_voxels(
            {room_far - 2, floor - 2, -hall_half_width - lava_room_side - 2},
            {hall_end + 2, top + 2, turn_length + 2},
            stone
        )) ||
        !count(edit->carve({0, floor, -hall_half_width}, {hall_end, top, hall_half_width})) ||
        !count(edit->carve({turn_low, floor, -hall_half_width}, {hall_end, top, turn_length})) ||
        !count(edit->carve({lava_room_low, floor, room_far}, {lava_high, top, room_near}))) {
        return false;
    }

    if (!count(edit->fill_voxels(
            {lava_room_low, floor, room_far}, {lava_high, floor, room_far + lava_width - 1}, lava
        )) ||
        !count(edit->fill_voxels(
            {pillar_low, floor, room_far + lava_width + 2},
            {pillar_low + 1, top, room_far + lava_width + 3},
            stone
        ))) {
        return false;
    }
    emitters_ += static_cast<uint64>(lava_room_side * lava_width);

    if (!edit->set_voxel({hall_end, floor + torch_height, torch_along_turn}, fire)) {
        return false;
    }
    ++emitters_;

    if (!count(edit->fill_voxels(
            {turn_low + 1, floor, torch_along_turn - 4},
            {turn_low + 2, floor + 5, torch_along_turn - 3},
            stone
        ))) {
        return false;
    }

    for (int32 a = 0; a < rune_side; ++a) {
        const int32 middle = rune_side / 2;
        for (const vec3i at : {
                 vec3i{rune_from + a, floor + 2 + middle, rune_wall},
                 vec3i{rune_from + middle, floor + 2 + a, rune_wall},
             }) {
            if (!edit->set_voxel(at, rune)) {
                return false;
            }
            ++rune_;
        }
    }

    return edit->commit().has_value();
}

auto lit_corridor_scene::collect_report(
    gfx::report& out
) const -> void {
    out.section(name())
        .value("built", built_)
        .value("view", view_)
        .value("emitters", emitters_)
        .value("rune_voxels", rune_)
        .value("voxels_written", voxels_)
        .value("floor_voxel", static_cast<int64>(floor_voxel_));
}

auto lit_corridor_scene::ui() -> void {
    ImGui::Text(
        "lit-corridor: %s, view %s, %llu emitting voxels",
        built_ ? "built" : (failed_ ? "failed" : "waiting"),
        view_.c_str(),
        static_cast<unsigned long long>(emitters_)
    );
}

}  // namespace vw::testbed
