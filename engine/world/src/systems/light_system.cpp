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

light_seed_system::light_seed_system(
    world& w
)
    : world_(&w) {}

auto light_seed_system::update(
    float32
) -> void {
    auto& grids            = world_->system<world_grid_system>();
    const world_grid* grid = grids.grid();
    light_seeds& seeds     = grids.get_light_seeds();
    if (grid == nullptr) {
        return;
    }
    const auto per_voxel = static_cast<float32>(grid->world_units_per_voxel());

    seen_.clear();
    world_->for_each<light_seed_component, transform_component>(
        [&](entity ent, const light_seed_component& seed, const transform_component&) {
            const vec3f at = world_matrix_of(*world_, ent) * seed.offset;
            const vec3i voxel{
                static_cast<int32>(std::floor(at.x / per_voxel)),
                static_cast<int32>(std::floor(at.y / per_voxel)),
                static_cast<int32>(std::floor(at.z / per_voxel)),
            };
            seeds.place(ent, light_seed{.at = voxel, .level = light_level_of(seed.range)});
            seen_.push_back(ent);
        }
    );

    std::sort(seen_.begin(), seen_.end());
    for (const entity gone : held_) {
        if (!std::binary_search(seen_.begin(), seen_.end(), gone)) {
            seeds.place(gone, std::nullopt);
        }
    }
    std::swap(held_, seen_);
}

}  // namespace vw::ecs