module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

arrow_recovery_system::arrow_recovery_system(
    ecs::world& w
)
    : world_{&w} {}

auto arrow_recovery_system::update(float32) -> void {
    keep_landed_();
    loosen_pinned_();
    gather_();
}

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
auto arrow_recovery_system::keep_landed_() -> void {
    const item_catalog& items = world_->resource<item_catalog>();
    auto& ground              = world_->system<ground_item_system>();
    for (const projectile_kept& one : world_->tick_events<projectile_kept>(kept_cursor_)) {
        if (one.kind >= items.kinds().size()) {
            continue;
        }
        if (one.pinned) {
            pin_(one.projectile, items.plain(one.kind), one.cell);
        } else {
            static_cast<void>(ground.drop(one.at, items.plain(one.kind)));
        }
    }
}

auto arrow_recovery_system::pin_(
    ecs::entity stuck, const item& thing, const vec3i& cell
) -> void {
    if (!world_->registry().alive(stuck) || !world_->has<projectile_component>(stuck)) {
        return;
    }
    world_->modify(stuck).without<projectile_component>();
    world_->modify(stuck).with<dropped_component>(dropped_component{thing});

    if (const auto* shape = world_->try_get<ecs::model_component>(stuck); shape != nullptr && shape->has_model()) {
        const vec3i size = shape->resource.read().size();
        const vec3f full{static_cast<float32>(size.x), static_cast<float32>(size.y), static_cast<float32>(size.z)};
        if (!world_->has<ecs::collider_component>(stuck)) {
            world_->modify(stuck).with<ecs::collider_component>();
        }
        world_->edit<ecs::collider_component>(stuck).set_body(full, (full * 0.5f) - shape->get_pivot());
    }
    world_->edit<ecs::spatial_component>(stuck).layer = ecs::spatial_layer::prop;
    pinned_.push_back({.arrow = stuck, .cell = cell});
    world_->system<interaction_system>().offer(stuck);
}

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
auto arrow_recovery_system::loosen_pinned_() -> void {
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    if (grid == nullptr || pinned_.empty() || pinned_serial_ == grid->occupancy_serial()) {
        return;
    }
    pinned_serial_ = grid->occupancy_serial();
    std::erase_if(pinned_, [&](const pinned_arrow& one) {
        const auto* lying =
            world_->registry().alive(one.arrow) ? world_->try_get<dropped_component>(one.arrow) : nullptr;
        if (lying == nullptr) {
            return true;
        }
        const auto held = grid->cell_at(one.cell);
        if (!held || ecs::traits_of(held->kind).solid) {
            return false;
        }
        const vec3f at   = world_->get<ecs::transform_component>(one.arrow).get_position();
        const item thing = lying->thing;
        auto& ground     = world_->system<ground_item_system>();
        ground.remove(one.arrow);
        static_cast<void>(ground.drop(at, thing));
        return true;
    });
}

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
auto arrow_recovery_system::gather_() -> void {
    const item_catalog& items          = world_->resource<item_catalog>();
    const class_catalog& classes       = world_->system<fighter_system>().classes();
    const std::optional<uint32> arrow = items.arrow_kind();
    gatherers_.clear();
    world_->for_each<inventory_component, outfit_component, class_component, ecs::transform_component>(
        [&](ecs::entity fighter, const inventory_component&, const outfit_component&, const class_component& cls,
            const ecs::transform_component& placed) {
            const auto* body = world_->try_get<body_status_component>(fighter);
            if (world_->has<brain_component>(fighter) || (body != nullptr && body->dead)) {
                return;
            }
            if (classes.get(cls.kind).gear.gathers_arrows) {
                gatherers_.emplace_back(fighter, placed.get_position());
            }
        }
    );
    const float32 reach = tuning_.reach;
    gathered_.clear();
    world_->for_each<dropped_component, ecs::transform_component>(
        [&](ecs::entity lying, const dropped_component& one, const ecs::transform_component& placed) {
            if (one.is_tossed() || !arrow || one.thing.kind != *arrow) {
                return;
            }
            const vec3f at = placed.get_position();
            for (const auto& [fighter, feet] : gatherers_) {
                const float32 dx    = at.x - feet.x;
                const float32 dz    = at.z - feet.z;
                const float32 above = at.y - feet.y;
                const bool beside   = (dx * dx) + (dz * dz) <= reach * reach;
                if (beside && above >= -tuning_.reach_down && above <= tuning_.reach_up) {
                    gathered_.emplace_back(lying, fighter);
                    return;
                }
            }
        }
    );
    auto& ground = world_->system<ground_item_system>();
    for (const auto& [lying, fighter] : gathered_) {
        static_cast<void>(ground.pick_up(fighter, lying));
    }
}

}  // namespace vw::game
