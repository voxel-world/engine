module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

namespace vw::testbed {

turning_model_scene::turning_model_scene(
    testbed_app& stand, const arg_reader& args
)
    : scene{stand}
    , degrees_per_frame_{args.real("--turn", 2.0f)}
    , start_degrees_{args.real("--turn-from", 0.0f)}
    , camera_distance_{args.real("--turn-distance", 96.0f)} {}

auto turning_model_scene::default_camera() const -> camera_hint {
    return camera_hint{.rig = "free"};
}

auto turning_model_scene::place_() -> void {
    if (placed_ || !stand().world_ready()) {
        return;
    }

    const auto surface = stand().grid().get_surface_voxel_y(0, 0);
    if (!surface) {
        return;
    }

    auto& world  = stand().world();
    auto& models = world.system<ecs::model_system>();

    auto content = vw::content::model_draft::create(size).value();
    for (int32 y = 0; y < size.y; ++y) {
        for (int32 z = 4; z < 28; ++z) {
            for (int32 x = 4; x < 28; ++x) {
                content.set_voxel({x, y, z}, color_ids::red[8]).value();
            }
        }
    }
    for (int32 y = 26; y < 30; ++y) {
        for (int32 z = 28; z < size.z; ++z) {
            for (int32 x = 4; x < 28; ++x) {
                content.set_voxel({x, y, z}, color_ids::blue[12]).value();
            }
        }
    }
    for (int32 y = 10; y < 18; ++y) {
        for (int32 z = 28; z < size.z; ++z) {
            for (int32 x = 12; x < 20; ++x) {
                content.set_voxel({x, y, z}, color_ids::blue[12]).value();
            }
        }
    }
    model_ = models.publish_static(std::move(content)).value();

    body_ =
        world.create()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .with<ecs::model_component>()
            .get_entity();
    models.assign_static(body_, model_).value();

    const auto scale = static_cast<float32>(stand().world_units_per_voxel());
    base_            = {0.0f, static_cast<float32>(*surface + 1) * scale, 0.0f};
    placed_          = true;
    turn_();

    log::info("turning-model: {} degrees per frame from {}", degrees_per_frame_, start_degrees_);
}

auto turning_model_scene::turn_() -> void {
    const float32 turn =
        math::radians(start_degrees_ + (degrees_per_frame_ * static_cast<float32>(frames_)));
    const quat facing = math::euler_to_quat({0.0f, turn, 0.0f});
    const mat4f spin  = math::rotation_matrix(facing);

    const vec3f centre{16.0f, 20.0f, 16.0f};
    const vec3f eye_at{16.0f, 64.0f, 16.0f + camera_distance_};

    const vec3f centre_world = base_ + (spin * centre);
    const vec3f eye_world    = base_ + (spin * eye_at);

    stand().world().edit<ecs::transform_component>(body_).set_position(base_);
    stand().world().edit<ecs::transform_component>(body_).set_rotation(facing);

    const vec3f look    = math::normalize(centre_world - eye_world);
    const float32 pitch = math::degrees(std::asin(std::clamp(look.y, -1.0f, 1.0f)));
    const float32 yaw   = math::degrees(std::atan2(look.x, look.z));
    auto& camera        = stand().camera();
    camera.set_position(eye_world);
    camera.set_rotation(pitch, yaw);
}

auto turning_model_scene::tick(
    float32
) -> void {
    place_();
    if (!placed_) {
        return;
    }

    if (stand().is_bench_ready()) {
        ++frames_;
    }
    turn_();
}

auto turning_model_scene::ui() -> void {
    ImGui::Text("turning-model: frame %u, %.1f degrees per frame", frames_, degrees_per_frame_);
    ImGui::SliderFloat("Turn", &degrees_per_frame_, -10.0f, 10.0f, "%.1f");
}

}  // namespace vw::testbed
