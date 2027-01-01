module vw.game;

import std;
import vw.core;
import vw.world;

namespace vw::game {
namespace {

auto root_of(
    const ecs::world& w, ecs::entity ent
) -> ecs::entity {
    ecs::entity top = ent;
    for (const auto* links = w.try_get<ecs::hierarchy_component>(top);
         links != nullptr && links->has_parent();
         links = w.try_get<ecs::hierarchy_component>(top)) {
        top = links->parent;
    }
    return top;
}

}  // namespace

body_push_system::body_push_system(
    ecs::world& w
)
    : world_{&w} {}

auto body_push_system::update(
    float32
) -> void {
    auto& physics = world_->system<ecs::physics_system>();
    world_->for_each<hurtbox_component>([&](ecs::entity part, const hurtbox_component& box) {
        const auto* body = world_->try_get<body_status_component>(box.get_owner());
        if (body != nullptr && body->dead) {
            return;
        }
        boxes_.clear();
        hurtbox_boxes(*world_, part, boxes_);
        for (std::size_t slot = 0; slot < std::min(boxes_.size(), weapon_slot); ++slot) {
            physics.drive_box(
                part, slot, boxes_[slot], world_->resource<game_layers>().limb, box.get_owner()
            );
        }
    });

    const auto& strikes = world_->system<strike_system>();
    world_->for_each<strike_component>([&](ecs::entity weapon, const strike_component&) {
        const auto root  = root_of(*world_, weapon);
        const auto* body = world_->try_get<body_status_component>(root);
        if (body != nullptr && body->dead) {
            return;
        }
        if (const auto box = strikes.box_of(weapon)) {
            physics.drive_box(
                weapon, weapon_slot, *box, world_->resource<game_layers>().limb, root
            );
        }
    });

    for (const projectile_hit& hit : world_->tick_events<projectile_hit>(hit_cursor_)) {
        if (hit.stun_seconds > 0.0f) {
            physics.push_around(hit.point, tuning_.blast_radius, tuning_.blast_speed);
            if (auto* grid = world_->system<ecs::world_grid_system>().grid()) {
                grid->wake_cells(hit.point, tuning_.blast_radius);
            }
        }
    }
}

}  // namespace vw::game
