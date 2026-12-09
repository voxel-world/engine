module vw.testbed;

import std;
import vw.core;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::testbed {

auto testbed_app::tick_day_night_(
    float delta_time
) -> void {
    if (sun_pinned_ || (benching_ && !sun_in_bench_)) {
        return;
    }

    day_night_.tick(delta_time, get_engine().get_renderer());
}

auto testbed_app::set_torch_(
    bool on
) -> void {
    auto& world = get_engine().get_world();

    if (!on) {
        if (torch_.is_valid()) {
            world.destroy(torch_);
            torch_ = ecs::invalid_entity;
        }
        return;
    }

    if (torch_.is_valid()) {
        return;
    }

    torch_ =
        world.create().with<ecs::transform_component>().with<ecs::light_component>().get_entity();
}

auto testbed_app::place_torch_(
    vec3i cell
) -> void {
    auto& world      = get_engine().get_world();
    const auto scale = static_cast<float32>(generator_params_.world_units_per_voxel);
    const auto torch =
        world.create().with<ecs::transform_component>().with<ecs::light_component>().get_entity();
    world.edit<ecs::transform_component>(torch).set_position(
        vec3f{
            static_cast<float32>(cell.x) + 0.5F,
            static_cast<float32>(cell.y) + 0.5F,
            static_cast<float32>(cell.z) + 0.5F,
        } *
        scale
    );
    world.edit<ecs::light_component>(torch) = {.range = placed_range_};
    placed_torches_.push_back(torch);
}

auto testbed_app::clear_placed_torches_() -> void {
    auto& world = get_engine().get_world();
    for (const ecs::entity torch : placed_torches_) {
        world.destroy(torch);
    }
    placed_torches_.clear();
}

auto testbed_app::tick_torch_(
    const vec3f& at
) -> void {
    if (!torch_.is_valid()) {
        return;
    }

    auto& world = get_engine().get_world();
    world.edit<ecs::transform_component>(torch_).set_position(at);

    world.edit<ecs::light_component>(torch_) = {
        .range = static_cast<float32>(light_range_max),
    };
}

}  // namespace vw::testbed
