module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;
import vw.gfx;

namespace vw::testbed {

namespace {

auto unit_of(uint32 counter, uint32 lane) -> float32 {
    uint64 mixed = (static_cast<uint64>(counter) * 0x9E3779B97F4A7C15ULL) ^
                   (static_cast<uint64>(lane) * 0xC2B2AE3D27D4EB4FULL);
    mixed ^= mixed >> 30U;
    mixed *= 0xBF58476D1CE4E5B9ULL;
    mixed ^= mixed >> 27U;
    return static_cast<float32>(mixed & 0xFFFFU) / 65535.0f;
}

}  // namespace

particle_storm_scene::particle_storm_scene(
    testbed_app& stand, const arg_reader& args
)
    : scene{stand}
    , alive_asked_{std::max(args.integer("--particles", 8000), 1)}
    , per_frame_asked_{std::max(args.integer("--particles-per-frame", 100), 1)}
    , meets_bodies_{args.flag("--particles-meet")} {}

auto particle_storm_scene::is_ready() const -> bool {
    const auto alive = stand().world().system<ecs::particle_system>().pool().stats().alive;
    return ground_.has_value() && alive * 20U >= static_cast<uint32>(alive_asked_) * 19U;
}

auto particle_storm_scene::tick(float32) -> void {
    auto& pool = stand().world().system<ecs::particle_system>().pool();

    if (!ground_) {
        const auto surface = stand().grid().get_surface_voxel_y(0, 0);
        if (!surface) {
            return;
        }
        ground_ = static_cast<float32>(*surface + 1) * static_cast<float32>(stand().world_units_per_voxel());

        pool.resize(std::max(static_cast<uint32>(alive_asked_) * 2U, ecs::particle_pool::default_capacity));
        const float32 seconds =
            static_cast<float32>(alive_asked_) / (static_cast<float32>(per_frame_asked_) * frames_a_second);
        debris_ = pool.add_recipe({
            .seconds      = seconds,
            .fade_seconds = 0.5f,
            .size         = 2.0f,
            .meets        = meets_bodies_ ? ecs::spatial_layer::fixture : ecs::spatial_layer::none,
        });
        if (meets_bodies_) {
            auto& physics      = stand().world().system<ecs::physics_system>();
            const vec3f corner = vec3f{crate_side, crate_side, crate_side} * 0.5f;
            for (int32 index = 0; index < crates; ++index) {
                const float32 angle = static_cast<float32>(index) * 2.0f * math::pi / static_cast<float32>(crates);
                const vec3f middle{std::cos(angle) * crate_ring, *ground_ + corner.y, std::sin(angle) * crate_ring};
                static_cast<void>(physics.add_fixed_box(
                    ecs::invalid_entity, physics::upright_box(middle - corner, middle + corner),
                    ecs::spatial_layer::fixture
                ));
            }
        }
        log::info(
            "particle-storm: {} particles alive at {} a frame, each lives {:.1f} s, {}", alive_asked_,
            per_frame_asked_, seconds, meets_bodies_ ? "meeting 16 crates" : "through bodies"
        );
    }

    for (int32 index = 0; index < per_frame_asked_; ++index) {
        const uint32 counter = spawned_++;
        const float32 angle  = unit_of(counter, 0) * 2.0f * math::pi;
        const float32 push   = fountain_spread * unit_of(counter, 1);
        pool.spawn(
            *debris_,
            {
                .position = {0.0f, *ground_ + fountain_rise, 0.0f},
                .velocity = {
                    std::cos(angle) * push, 120.0f + (160.0f * unit_of(counter, 2)), std::sin(angle) * push
                },
                .look = voxel{static_cast<uint8>(1U + (counter % 80U))},
            }
        );
    }
}

auto particle_storm_scene::ui() -> void {
    const auto stats = stand().world().system<ecs::particle_system>().pool().stats();
    ImGui::Text("particles: %u alive, %u asleep, pool %u", stats.alive, stats.asleep, stats.capacity);
}

}  // namespace vw::testbed
