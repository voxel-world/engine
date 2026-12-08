module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.world;
import vw.gfx;

namespace vw::testbed {

standing_lights_scene::standing_lights_scene(
    testbed_app& stand, const arg_reader& args
)
    : scene{stand}
    , static_lights_{args.integer("--emitters", 400)}
    , dynamic_lights_{args.integer("--moving-lights", 64)}
    , hamlets_{std::max(args.integer("--hamlets", 24), 1)}
    , per_frame_{args.integer("--emitters-per-frame", 1)}
    , light_speed_{std::max(args.real("--light-speed", 1.0F), 0.0F)}
    , spread_{std::max(args.integer("--lamp-spread", radius), 1)} {}

auto standing_lights_scene::spiral_point(
    int32 i, int32 count, float32 span
) -> vec2f {
    constexpr float32 golden = 2.39996323f;

    const auto n    = static_cast<float32>(std::max(count, 1));
    const float32 t = static_cast<float32>(i) / n;
    const float32 r = span * std::sqrt(t);
    const float32 a = static_cast<float32>(i) * golden;

    return vec2f{r * std::cos(a), r * std::sin(a)};
}

auto standing_lights_scene::site(
    int32 i
) const -> vec2i {
    const vec2f at = spiral_point(i, std::max(static_lights_, 1), static_cast<float32>(spread_));

    return vec2i{
        static_cast<int32>(std::lround(at.x)),
        static_cast<int32>(std::lround(at.y)),
    };
}

auto standing_lights_scene::orbit_home(
    std::size_t
) const -> vec2f {
    return vec2f{0.0f, 0.0f};
}

auto standing_lights_scene::orbit_radius(
    std::size_t, float32 spread
) const -> float32 {
    return static_cast<float32>(radius) * (0.2f + (0.8f * spread));
}

auto standing_lights_scene::is_ready() const -> bool {
    return standing_;
}

auto standing_lights_scene::spawn_lights_() -> void {
    auto& world = stand().world();

    while (static_cast<int32>(lights_.size()) < dynamic_lights_) {
        lights_.push_back(
            world.create()
                .with<ecs::transform_component>()
                .with<ecs::light_component>()
                .get_entity()
        );
    }
}

auto standing_lights_scene::place_emitters_() -> void {
    if (standing_) {
        return;
    }

    spawn_lights_();

    if (!seeded_) {
        pending_.reserve(static_cast<std::size_t>(std::max(static_lights_, 0)));
        for (int32 i = 0; i < static_lights_; ++i) {
            pending_.push_back(i);
        }
        seeded_ = true;
    }

    const int32 scale = stand().world_units_per_voxel();

    int32 done       = 0;
    std::size_t keep = 0;

    for (std::size_t i = 0; i < pending_.size(); ++i) {
        const int32 at_site = pending_[i];

        if (done < per_frame_) {
            const vec2i at = site(at_site);
            if (const auto surface = stand().grid().get_surface_voxel_y(at.x, at.y)) {
                static constexpr std::array lamp_colours{
                    color_ids::blue[8],
                    color_ids::green[8],
                    color_ids::amber[8],
                    color_ids::red[8],
                    color_ids::purple[8],
                    color_ids::white,
                };

                stand().grid().set_voxel(
                    {at.x * scale, (*surface + 1) * scale, at.y * scale},
                    voxel{
                        lamp_colours[static_cast<std::size_t>(at_site) % lamp_colours.size()],
                        material_ids::lamp
                    }
                );

                ++placed_;
                ++done;
                continue;
            }
        }

        pending_[keep++] = at_site;
    }

    pending_.resize(keep);

    if (!pending_.empty()) {
        return;
    }

    standing_ = true;

    log::info("{}: {} emitters standing, {} moving lights", name(), placed_, lights_.size());
}

auto standing_lights_scene::drive_lights_(
    float32 delta_time
) -> void {
    if (stand().is_bench_ready()) {
        sources_last_ = stand().renderer().get_static_emitter_stats();
        const uint32 sources =
            sources_last_.faces + stand().renderer().get_light_source_stats().dynamic_lights;
        sources_peak_ = std::max(sources_peak_, sources);
        sources_sum_ += sources;
        ++sources_frames_;
    }

    if (lights_.empty()) {
        return;
    }

    auto& world = stand().world();

    const auto& lamp = stand().renderer().get_block_light_settings();
    const auto scale = static_cast<float32>(stand().world_units_per_voxel());
    const auto phase = static_cast<float32>(phase_);

    phase_ += stand().benching() ?
        static_cast<float64>(light_speed_) :
        static_cast<float64>(delta_time * steps_per_second * light_speed_);

    for (std::size_t i = 0; i < lights_.size(); ++i) {
        const auto k      = static_cast<float32>(i);
        const auto spread = k / static_cast<float32>(lights_.size());

        const float32 speed = 0.004f + (0.002f * std::fmod(k, 5.0f));
        const float32 angle = (k * 1.7f) + (phase * speed);

        const vec2f home    = orbit_home(i);
        const float32 orbit = orbit_radius(i, spread);

        const float32 at_x = home.x + (orbit * std::cos(angle));
        const float32 at_z = home.y + (orbit * std::sin(angle));

        const auto vx = static_cast<int32>(std::lround(at_x));
        const auto vz = static_cast<int32>(std::lround(at_z));

        const auto surface = stand().grid().get_surface_voxel_y(vx, vz);
        const float32 y =
            surface ? (static_cast<float32>(*surface + 3) * scale) : stand().altitude();

        world.edit<ecs::transform_component>(lights_[i])
            .set_position({at_x * scale, y, at_z * scale});

        world.edit<ecs::light_component>(lights_[i]) = {
            .color =
                {lamp.color.x * lamp.intensity,
                 lamp.color.y * lamp.intensity,
                 lamp.color.z * lamp.intensity},
            .intensity = 14.0f / 15.0f,
            .range     = 14.0f * round_reach * scale,
        };
    }
}

auto standing_lights_scene::tick(
    float32 delta_time
) -> void {
    place_emitters_();
    drive_lights_(delta_time);
}

auto standing_lights_scene::collect_report(
    gfx::report& out
) const -> void {
    if (sources_frames_ == 0) {
        return;
    }

    auto& section = out.section(name());

    section.value("emitters_placed", placed_)
        .value("emitters_asked", static_cast<int64>(static_lights_))
        .value("moving_lights", static_cast<uint64>(lights_.size()))
        .value("layout", layout_text())
        .value("radius_voxels", static_cast<int64>(radius))
        .value(
            "sources_mean",
            static_cast<float64>(sources_sum_) / static_cast<float64>(sources_frames_),
            1
        )
        .value("sources_peak", static_cast<uint64>(sources_peak_))
        .value("emitter_faces", static_cast<uint64>(sources_last_.faces))
        .value("emitter_nodes", static_cast<uint64>(sources_last_.nodes))
        .value("pages_scanned", sources_last_.pages_scanned)
        .value("frames", sources_frames_);
}

auto standing_lights_scene::ui() -> void {
    ImGui::Text(
        "%s: %llu of %d emitters, %zu moving, %u emitter faces",
        std::string{name()}.c_str(),
        static_cast<unsigned long long>(placed_),
        static_lights_,
        lights_.size(),
        stand().renderer().get_static_emitter_stats().faces
    );
}

auto clustered_lights_scene::centre_(
    int32 group
) const -> vec2f {
    return spiral_point(group, hamlets(), static_cast<float32>(radius));
}

auto clustered_lights_scene::site(
    int32 i
) const -> vec2i {
    const int32 groups = std::max(hamlets(), 1);

    const int32 group  = i % groups;
    const int32 member = i / groups;
    const int32 per    = (std::max(static_lights(), 1) + groups - 1) / groups;

    const vec2f centre = centre_(group);
    const vec2f offset = spiral_point(member, per, static_cast<float32>(hamlet_spread));

    return vec2i{
        static_cast<int32>(std::lround(centre.x + offset.x)),
        static_cast<int32>(std::lround(centre.y + offset.y)),
    };
}

auto clustered_lights_scene::orbit_home(
    std::size_t i
) const -> vec2f {
    return centre_(static_cast<int32>(i) % std::max(hamlets(), 1));
}

auto clustered_lights_scene::orbit_radius(
    std::size_t, float32 spread
) const -> float32 {
    return static_cast<float32>(hamlet_spread) * (0.3f + (0.7f * spread));
}

auto clustered_lights_scene::layout_text() const -> std::string {
    return std::format(
        "{} hamlets {} voxels across, spread over a spiral", hamlets(), hamlet_spread * 2
    );
}

}  // namespace vw::testbed
