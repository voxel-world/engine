module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

surface_placement_system::surface_placement_system(
    ecs::world& w
)
    : world_{&w} {}

auto surface_placement_system::place(
    ecs::entity ent, const vec2f& world_xz, float32 clearance_voxels
) -> void {
    surface_placement_component request;
    request.world_xz         = world_xz;
    request.clearance_voxels = clearance_voxels;

    world_->modify(ent).with<surface_placement_component>(std::move(request));
}

auto surface_placement_system::place_fixture(
    ecs::entity ent, const vec2f& world_xz, float32 clearance_voxels
) -> void {
    place(ent, world_xz, clearance_voxels);
    world_->registry().get<surface_placement_component>(ent).seats = true;
    if (world_->has<ecs::spatial_component>(ent)) {
        world_->system<ecs::spatial_system>().modify(ent).set_layer(ecs::spatial_layer::fixture);
    }
}

auto surface_placement_system::is_waiting(
    ecs::entity ent
) const -> bool {
    return world_->has<surface_placement_component>(ent);
}

auto surface_placement_system::update(
    float32
) -> void {
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return;
    }

    const auto units_per_voxel = static_cast<float32>(grid->world_units_per_voxel());
    auto& transforms           = world_->system<ecs::transform_system>();

    placed_.clear();

    world_->for_each<surface_placement_component>(
        [&](ecs::entity ent, const surface_placement_component& request) {
            const vec2f at = request.world_xz;

            const auto surface = grid->get_surface_voxel_y(
                static_cast<int32>(at.x / units_per_voxel),
                static_cast<int32>(at.y / units_per_voxel)
            );
            if (!surface) {
                return;
            }

            const float32 y =
                (static_cast<float32>(*surface) + request.clearance_voxels) * units_per_voxel;

            world_->edit<ecs::transform_component>(ent).set_position({at.x, y, at.y});
            placed_.push_back(ent);
        }
    );

    for (const ecs::entity ent : placed_) {
        const bool seats = world_->get<surface_placement_component>(ent).seats;
        world_->modify(ent).without<surface_placement_component>();
        if (!seats) {
            continue;
        }
        if (ecs::body_box_of(*world_, ent) == nullptr) {
            const vec3f at = world_->get<ecs::transform_component>(ent).get_position();
            log::warn(
                "fixture at ({:.0f}, {:.0f}, {:.0f}) has no solid collider box, it stands without collision", at.x,
                at.y, at.z
            );
            continue;
        }
        world_->modify(ent).with<ecs::fixture_component>();
    }
}

}  // namespace vw::game
