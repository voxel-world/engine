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
    , swing_degrees_most_{args.real("--swing", 3.0f)}
    , swing_frames_{std::max(args.real("--swing-frames", 600.0f), 2.0f)}
    , offset_degrees_{args.real("--swing-offset", 0.0f)}
    , camera_distance_{args.real("--swing-distance", 96.0f)}
    , still_camera_{args.flag("--still-camera")} {}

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

    log::info(
        "turning-model: swing {} degrees over {} frames, offset {}",
        swing_degrees_most_,
        swing_frames_,
        offset_degrees_
    );
}

auto turning_model_scene::edge_degrees_() const -> float32 {
    const vec3f toward = -stand().renderer().get_directional_light_settings().direction;
    const vec3f side   = math::rotation_matrix(math::euler_to_quat({0.0f, math::radians(90.0f), 0.0f})) *
                       vec3f{0.0f, 0.0f, 1.0f};
    const float32 hand = side.x < 0.0f ? -1.0f : 1.0f;
    return math::degrees(std::atan2(hand * toward.x, toward.z)) - 90.0f;
}

auto turning_model_scene::swing_degrees_() const -> float32 {
    const float32 phase = 2.0f * math::pi * static_cast<float32>(frames_) / swing_frames_;
    return swing_degrees_most_ * std::sin(phase);
}

auto turning_model_scene::turn_() -> void {
    const float32 edge   = edge_degrees_() + offset_degrees_;
    const quat facing    = math::euler_to_quat({0.0f, math::radians(edge + swing_degrees_()), 0.0f});
    const mat4f spin     = math::rotation_matrix(facing);
    const mat4f view_at  = still_camera_ ? math::rotation_matrix(math::euler_to_quat({0.0f, math::radians(edge), 0.0f}))
                                         : spin;

    const vec3f centre{16.0f, 20.0f, 16.0f};
    const vec3f eye_at{16.0f, 64.0f, 16.0f + camera_distance_};

    const vec3f centre_world = base_ + (view_at * centre);
    const vec3f eye_world    = base_ + (view_at * eye_at);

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
    ImGui::Text("turning-model: frame %u, swing %.2f degrees", frames_, swing_degrees_());
    ImGui::SliderFloat("Swing", &swing_degrees_most_, 0.0f, 45.0f, "%.1f");
    ImGui::SliderFloat("Swing frames", &swing_frames_, 2.0f, 2400.0f, "%.0f");
    ImGui::SliderFloat("Offset", &offset_degrees_, -90.0f, 90.0f, "%.1f");
    ImGui::Checkbox("Still camera", &still_camera_);
}

}  // namespace vw::testbed
