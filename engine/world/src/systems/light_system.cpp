module vw.world;

import std;
import vw.core;

namespace vw::ecs {

light_system::light_system(
    world& w
)
    : world_(&w) {}

template <typename C>
    requires std::same_as<C, light_component>
auto light_system::on_add(
    entity e
) -> void {
    world_->registry().request_change<light_component>(e);
}

auto light_system::update(
    float32
) -> void {
    auto& reg       = world_->registry();
    auto& requested = reg.requested<light_component>();
    if (requested.empty()) {
        return;
    }

    for (entity ent : requested) {
        reg.notify_changed<light_component>(ent);
    }

    reg.clear_requested<light_component>();
}

template void light_system::on_add<light_component>(entity);

placed_light_system::placed_light_system(
    world& w
)
    : world_(&w) {}

auto placed_light_system::update(
    float32
) -> void {
    auto& grids            = world_->system<world_grid_system>();
    const world_grid* grid = grids.grid();
    placed_lights& placed  = grids.get_placed_lights();
    if (grid == nullptr) {
        return;
    }
    const auto per_voxel = static_cast<float32>(grid->world_units_per_voxel());

    seen_.clear();
    world_->for_each<placed_light_component, transform_component>(
        [&](entity ent, const placed_light_component& light, const transform_component&) {
            const vec3f at    = world_matrix_of(*world_, ent) * light.offset;
            const vec3i voxel = math::floor_to_int(at / per_voxel);
            placed.place(ent, placed_light{.at = voxel, .level = light_level_of(light.range)});
            seen_.push_back(ent);
        }
    );

    std::sort(seen_.begin(), seen_.end());
    for (const entity gone : held_) {
        if (!std::binary_search(seen_.begin(), seen_.end(), gone)) {
            placed.place(gone, std::nullopt);
        }
    }
    std::swap(held_, seen_);
}

}  // namespace vw::ecs