module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

namespace vw::testbed {

blob_shadows_scene::blob_shadows_scene(
    testbed_app& stand, const arg_reader& args
)
    : scene{stand}, bodies_asked_{args.integer("--bodies", 8)} {}

auto blob_shadows_scene::default_camera() const -> camera_hint {
    return framing_.value_or(camera_hint{});
}

auto blob_shadows_scene::spawn_() -> void {
    if (seeded_ && pending_.empty()) {
        return;
    }

    auto& world  = stand().world();
    auto& models = world.system<ecs::model_system>();

    const auto scale = static_cast<float32>(stand().world_units_per_voxel());
    const auto count = std::max(bodies_asked_, 1);

    if (!seeded_) {
        auto content = vw::content::model_draft::create({16, 40, 16}).value();
        content.fill(color_ids::red[8]).value();
        model_ = models.publish_static(std::move(content)).value();

        pending_.reserve(static_cast<std::size_t>(count));
        for (int32 i = 0; i < count; ++i) {
            pending_.push_back(i);
        }

        seeded_ = true;
    }

    std::size_t keep = 0;

    for (std::size_t at = 0; at < pending_.size(); ++at) {
        const int32 i = pending_[at];

        const float32 angle =
            (static_cast<float32>(i) / static_cast<float32>(count)) * 2.0f * math::pi;

        const auto vx =
            static_cast<int32>(std::lround(static_cast<float32>(ring) * std::cos(angle)));
        const auto vz =
            static_cast<int32>(std::lround(static_cast<float32>(ring) * std::sin(angle)));

        std::optional<int32> surface;
        for (int32 dz = 0; dz <= 1; ++dz) {
            for (int32 dx = 0; dx <= 1; ++dx) {
                const auto column = stand().grid().get_surface_voxel_y(vx + dx, vz + dz);
                if (column && (!surface || *column > *surface)) {
                    surface = column;
                }
            }
        }

        if (!surface) {
            pending_[keep++] = i;
            continue;
        }

        const auto ent =
            world.create()
                .with<ecs::transform_component>()
                .with<ecs::spatial_component>()
                .with<ecs::model_component>()
                .with(
                    ecs::blob_shadow_component{
                        .radius   = 20.0F,
                        .fall     = 48.0F,
                        .strength = 0.6F,
                        .anchor   = {8.0F, 0.0F, 8.0F},
                        .height   = 40.0F,
                    }
                )
                .get_entity();

        world.system<ecs::model_system>().assign_static(ent, model_).value();

        const float32 ground = static_cast<float32>(*surface + 1) * scale;

        world.edit<ecs::transform_component>(ent).set_position(
            {static_cast<float32>(vx) * scale, ground, static_cast<float32>(vz) * scale}
        );

        bodies_.push_back(
            bob{
                .ent    = ent,
                .x      = static_cast<float32>(vx) * scale,
                .z      = static_cast<float32>(vz) * scale,
                .ground = ground,

                .amplitude = (static_cast<float32>(i) / static_cast<float32>(count)) * 1.3f * 48.0f,

                .speed = 0.012f + (0.004f * static_cast<float32>(i % 4)),
                .phase = static_cast<float32>(i) * 0.9f,
            }
        );
    }

    pending_.resize(keep);

    if (pending_.empty()) {
        const float32 largest  = std::numeric_limits<float32>::max();
        const float32 smallest = std::numeric_limits<float32>::lowest();
        vec3f low{largest, largest, largest};
        vec3f high{smallest, smallest, smallest};
        for (const auto& body : bodies_) {
            low = {
                std::min(low.x, body.x - 12.0F),
                std::min(low.y, body.ground - 48.0F),
                std::min(low.z, body.z - 12.0F)
            };
            high = {
                std::max(high.x, body.x + 28.0F),
                std::max(high.y, body.ground + body.amplitude + 40.0F),
                std::max(high.z, body.z + 28.0F)
            };
        }
        framing_ = frame_camera(
            (low + high) * 0.5F,
            (high - low) * 0.5F,
            stand().camera().get_fov(),
            stand().camera().get_aspect_ratio(),
            80.0F
        );
        log::info(
            "blob-shadows: {} bodies of {} asked on a ring of {} voxels",
            bodies_.size(),
            bodies_asked_,
            ring
        );
    }
}

auto blob_shadows_scene::tick(
    float32
) -> void {
    spawn_();

    if (bodies_.empty()) {
        return;
    }

    const auto frame = static_cast<float32>(bob_frame_++);

    for (const bob& b : bodies_) {
        const float32 rise = b.amplitude * 0.5f * (1.0f - std::cos((frame * b.speed) + b.phase));

        stand().world().edit<ecs::transform_component>(b.ent).set_position(
            {b.x, b.ground + rise, b.z}
        );
    }
}

auto blob_shadows_scene::ui() -> void {
    ImGui::Text("blob-shadows: %zu bodies of %d asked", bodies_.size(), bodies_asked_);
}

}  // namespace vw::testbed
