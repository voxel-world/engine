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
    , meets_bodies_{args.flag("--particles-meet")}
    , storms_{std::max(args.integer("--storms", 1), 1)}
    , storm_spacing_{std::max(args.real("--storm-spacing", 1024.0f), 1.0f)} {}

auto particle_storm_scene::is_ready() const -> bool {
    const auto alive = stand().world().system<ecs::particle_system>().pool().stats().alive;
    return ground_ && alive * 20U >= static_cast<uint32>(alive_asked_) * 19U;
}

// см. docs/architecture/render-frame.md#кадр-и-вывод-изображения
auto particle_storm_scene::storm_xz_(
    int32 storm
) const -> vec2f {
    const auto side   = static_cast<int32>(std::ceil(std::sqrt(static_cast<float32>(storms_))));
    const float32 mid = static_cast<float32>(side - 1) * 0.5f;
    return {
        (static_cast<float32>(storm % side) - mid) * storm_spacing_,
        (static_cast<float32>(storm / side) - mid) * storm_spacing_,
    };
}

auto particle_storm_scene::surface_at_(
    const vec2f& at
) const -> std::optional<float32> {
    const float32 units = static_cast<float32>(stand().world_units_per_voxel());
    const auto surface  = stand().grid().get_surface_voxel_y(
        static_cast<int32>(std::floor(at.x / units)), static_cast<int32>(std::floor(at.y / units))
    );
    if (!surface) {
        return std::nullopt;
    }
    return static_cast<float32>(*surface + 1) * units;
}

auto particle_storm_scene::settle_grounds_() -> bool {
    grounds_.clear();
    crate_feet_.clear();
    for (int32 storm = 0; storm < storms_; ++storm) {
        const vec2f at     = storm_xz_(storm);
        const auto surface = surface_at_(at);
        if (!surface) {
            return false;
        }
        grounds_.push_back(*surface);
        for (int32 index = 0; meets_bodies_ && index < crates; ++index) {
            const float32 angle = static_cast<float32>(index) * 2.0f * math::pi / static_cast<float32>(crates);
            const vec2f spot{at.x + (std::cos(angle) * crate_ring), at.y + (std::sin(angle) * crate_ring)};
            const auto under = surface_at_(spot);
            if (!under) {
                return false;
            }
            crate_feet_.push_back({spot.x, *under, spot.y});
        }
    }
    return true;
}

auto particle_storm_scene::seat_crate_(
    const vec3f& foot
) -> void {
    auto& w         = stand().world();
    const auto made = w.create()
        .with<ecs::hierarchy_component>()
        .with<ecs::transform_component>()
        .with<ecs::spatial_component>()
        .get_entity();
    w.modify(made).with(ecs::collider_component{{
        ecs::collider_box{
            .name     = "body",
            .position = {0.0f, crate_side * 0.5f, 0.0f},
            .size     = {crate_side, crate_side, crate_side},
            .layers   = ecs::spatial_layer::solid,
        },
    }});
    w.edit<ecs::spatial_component>(made).layer = ecs::spatial_layer::fixture;
    w.edit<ecs::transform_component>(made).set_position(foot);
    w.modify(made).with<ecs::fixture_component>();
    if (!stand().grid().seat_fixture(made)) {
        log::warn("particle-storm: crate at ({:.0f}, {:.0f}, {:.0f}) took no seat", foot.x, foot.y, foot.z);
    }
}

auto particle_storm_scene::tick(float32) -> void {
    auto& pool = stand().world().system<ecs::particle_system>().pool();

    if (!ground_) {
        if (!settle_grounds_()) {
            return;
        }
        ground_ = true;

        pool.resize(std::max(static_cast<uint32>(alive_asked_) * 2U, ecs::particle_pool::default_capacity));
        const float32 seconds =
            static_cast<float32>(alive_asked_) / (static_cast<float32>(per_frame_asked_) * frames_a_second);
        debris_ = pool.add_recipe({
            .seconds      = seconds,
            .fade_seconds = 0.5f,
            .size         = 2.0f,
        });
        for (const vec3f& foot : crate_feet_) {
            seat_crate_(foot);
        }
        log::info(
            "particle-storm: {} particles alive at {} a frame in {} storms {} apart, each lives {:.1f} s, {}",
            alive_asked_, per_frame_asked_, storms_, storm_spacing_, seconds,
            meets_bodies_ ? "meeting 16 crates a storm" : "through bodies"
        );
    }

    for (int32 index = 0; index < per_frame_asked_; ++index) {
        const uint32 counter = spawned_++;
        const auto storm     = static_cast<int32>(counter % static_cast<uint32>(storms_));
        const vec2f at       = storm_xz_(storm);
        const float32 angle  = unit_of(counter, 0) * 2.0f * math::pi;
        const float32 push   = fountain_spread * unit_of(counter, 1);
        pool.spawn(
            *debris_,
            {
                .position = {at.x, grounds_[static_cast<std::size_t>(storm)] + fountain_rise, at.y},
                .velocity = {
                    std::cos(angle) * push, 120.0f + (160.0f * unit_of(counter, 2)), std::sin(angle) * push
                },
                .look = voxel{static_cast<uint8>(1U + (counter % 80U))},
            }
        );
    }
}

auto particle_storm_scene::collect_report(gfx::report& out) const -> void {
    const auto stats = stand().world().system<ecs::particle_system>().pool().stats();
    out.section(name())
        .value("storms", static_cast<int64>(storms_))
        .value("storm_spacing", static_cast<float64>(storm_spacing_), 0)
        .value("meets_bodies", meets_bodies_ ? std::string_view{"yes"} : std::string_view{"no"})
        .value("alive", static_cast<int64>(stats.alive))
        .value("asleep", static_cast<int64>(stats.asleep));
}

auto particle_storm_scene::ui() -> void {
    const auto stats = stand().world().system<ecs::particle_system>().pool().stats();
    ImGui::Text("particles: %u alive, %u asleep, pool %u", stats.alive, stats.asleep, stats.capacity);
}

}  // namespace vw::testbed
