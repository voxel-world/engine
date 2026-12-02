module vw.world;

import std;
import vw.core;

namespace vw::ecs {

transform_system::transform_system(
    world& w
)
    : world_(&w)
    , locals_(&w.registry().pool_of<transform_component>())
    , worlds_(&w.registry().pool_of<world_transform_component>())
    , movings_(&w.registry().pool_of<moving_transform_component>())
    , links_(&w.registry().pool_of<hierarchy_component>()) {
    w.watch_edits<transform_component>({
        .owner  = this,
        .invoke = +[](void* self, entity ent) {
            static_cast<transform_system*>(self)->edited_(ent);
        },
    });
}

auto transform_system::suspend_(
    std::span<const entity> members
) -> void {
    std::vector<entity> sorted{members.begin(), members.end()};
    std::ranges::sort(sorted, [](entity left, entity right) { return left < right; });
    const auto included = [&](entity ent) {
        return std::binary_search(sorted.begin(), sorted.end(), ent);
    };
    std::erase_if(touched_, included);
    std::erase_if(snapped_, included);
    std::erase_if(blending_, included);
    std::erase_if(shown_queue_, included);
}

auto transform_system::resume_(
    std::span<const entity> members
) -> void {
    auto& reg = world_->registry();
    for (const entity ent : members) {
        if (auto* placed = worlds_->get(ent); placed != nullptr && locals_->has(ent)) {
            placed->local_dirty   = true;
            placed->world_dirty   = true;
            placed->model_present = reg.has<model_component>(ent);
            reg.request_change<transform_component>(ent);
        }
    }
    settle_requested_();
    for (const entity ent : members) {
        const auto* local  = locals_->get(ent);
        const auto* placed = worlds_->get(ent);
        if (local == nullptr || placed == nullptr) {
            continue;
        }
        if (auto* moving = movings_->get(ent)) {
            moving->prior         = *local;
            moving->prior_tick    = 0;
            moving->snap_tick     = world_->tick_count();
            moving->shown         = placed->world;
            moving->shown_stamp   = 0;
            moving->model_present = placed->model_present;
        }
        reg.notify_changed<shown_transform>(ent);
    }
}

template <typename C>
    requires(
        std::same_as<C, transform_component> || std::same_as<C, spatial_component> ||
        std::same_as<C, model_component>
    )
auto transform_system::on_add(
    entity e
) -> void {
    if constexpr (std::same_as<C, model_component>) {
        if (auto* placed = worlds_->get(e)) {
            placed->model_present = true;
        }
        if (auto* moving = movings_->get(e)) {
            moving->model_present = true;
        }
    } else {
        auto& reg = world_->registry();
        reg.request_change<transform_component>(e);
        if constexpr (std::same_as<C, transform_component>) {
            if (!reg.has<world_transform_component>(e)) {
                reg.add(e, world_transform_component{});
            }
            auto& placed         = *worlds_->get(e);
            placed.model_present = reg.has<model_component>(e);
            if (auto* moving = reg.try_get<moving_transform_component>(e)) {
                moving->model_present = placed.model_present;
                moving->prior_tick    = 0;
                snapped_.push_back(e);
            }
        }
    }
}

template <typename C>
    requires(std::same_as<C, transform_component> || std::same_as<C, model_component>)
auto transform_system::on_remove(
    entity e
) -> void {
    auto& reg = world_->registry();
    if constexpr (std::same_as<C, model_component>) {
        if (auto* placed = worlds_->get(e)) {
            placed->model_present = false;
        }
        if (auto* moving = movings_->get(e)) {
            moving->model_present = false;
        }
    } else {
        reg.remove<world_transform_component>(e);
        reg.remove<moving_transform_component>(e);
        reg.request_change<spatial_component>(e);
    }
}

auto transform_system::edited_(
    entity ent
) -> void {
    const auto* local = locals_->get(ent);
    auto* placed      = worlds_->get(ent);
    if (local == nullptr || placed == nullptr) {
        return;
    }
    moved_(ent, true, *placed, remember_(ent, *local, *placed));
}

auto transform_system::remember_(
    entity ent, const transform& was, world_transform_component& placed
) -> moving_transform_component* {
    auto* moving = movings_->get(ent);
    if (!world_->is_ticking()) {
        return moving;
    }
    const uint64 tick = world_->tick_count();
    if (moving == nullptr) {
        moving = &movings_->emplace(
            ent,
            moving_transform_component{
                .prior         = was,
                .prior_tick    = tick,
                .shown         = placed.world,
                .model_present = placed.model_present,
            }
        );
        touched_.push_back(ent);
        return moving;
    }
    if (moving->prior_tick != tick && moving->snap_tick != tick) {
        moving->prior      = was;
        moving->prior_tick = tick;
        touched_.push_back(ent);
    }
    return moving;
}

auto transform_system::moved_(
    entity ent, bool local, world_transform_component& placed, moving_transform_component* moving
) -> void {
    if (moving != nullptr && (!world_->is_ticking() || !local)) {
        moving->prior_tick = 0;
        moving->snap_tick  = world_->is_ticking() ? world_->tick_count() : 0;
        snapped_.push_back(ent);
    }
    placed.local_dirty = placed.local_dirty || local;
    placed.world_dirty = true;
    world_->registry().request_change<transform_component>(ent);
    mark_children_world_dirty(ent);
}

auto transform_system::mark_world_dirty(
    entity ent
) -> void {
    if (auto* placed = worlds_->get(ent)) {
        moved_(ent, false, *placed, movings_->get(ent));
    }
}

auto transform_system::set_with_matrix(
    entity ent, const transform& placed, const mat4f& local_matrix
) -> void {
    auto* comp  = locals_->get(ent);
    auto* world = worlds_->get(ent);
    if (comp == nullptr || world == nullptr) {
        return;
    }
    auto* moving                   = remember_(ent, *comp, *world);
    static_cast<transform&>(*comp) = placed;
    world->local                   = local_matrix;
    world->local_dirty             = false;
    moved_(ent, false, *world, moving);
}

auto transform_system::update(
    float32
) -> void {
    settle_requested_();
}

auto transform_system::settle_requested_() -> void {
    auto& reg       = world_->registry();
    auto& requested = reg.requested<transform_component>();
    if (requested.empty()) {
        return;
    }

    for (entity ent : requested) {
        if (locals_->has(ent)) {
            settle_(ent, 0);
        }
    }

    reg.clear_requested<transform_component>();
    ++subtree_stamp_;
}

auto transform_system::settle_(
    entity ent, uint32 depth
) -> void {
    auto& reg   = world_->registry();
    auto& world = *worlds_->get(ent);
    if (world.local_dirty) {
        world.local       = locals_->get(ent)->calc_matrix();
        world.local_dirty = false;
    }

    if (world.world_dirty) {
        const world_transform_component* above = nullptr;
        if (const auto* hierarchy_comp = links_->get(ent)) {
            if (hierarchy_comp->has_parent()) {
                const entity parent = hierarchy_comp->parent;
                above               = worlds_->get(parent);
                if (above != nullptr && (above->local_dirty || above->world_dirty) &&
                    depth < most_settle_depth) {
                    settle_(parent, depth + 1);
                }
            }
        }
        world.world       = above != nullptr ? above->world * world.local : world.local;
        world.world_dirty = false;
    }

    reg.notify_changed<transform_component>(ent);
    if (world.model_present) {
        reg.request_change<model_bounds_component>(ent);
    }
    if (!movings_->has(ent)) {
        reg.notify_changed<shown_transform>(ent);
    }
}

auto transform_system::show(
    float32
) -> void {
    settle_requested_();

    const float32 between = world_->into_tick();
    const uint64 tick     = world_->tick_count();

    shown_queue_.clear();
    shown_queue_.insert(shown_queue_.end(), blending_.begin(), blending_.end());
    shown_queue_.insert(shown_queue_.end(), touched_.begin(), touched_.end());
    shown_queue_.insert(shown_queue_.end(), snapped_.begin(), snapped_.end());
    touched_.clear();
    snapped_.clear();
    blending_.clear();
    std::sort(shown_queue_.begin(), shown_queue_.end());
    shown_queue_.erase(std::unique(shown_queue_.begin(), shown_queue_.end()), shown_queue_.end());

    ++shown_stamp_;
    shown_jump_ = longest_shown_jump_();
    for (const entity ent : shown_queue_) {
        const auto* moving = movings_->get(ent);
        if (moving == nullptr || moving->shown_stamp == shown_stamp_ || !locals_->has(ent)) {
            continue;
        }
        mat4f parent_shown;
        const mat4f* above = nullptr;
        if (const auto* hierarchy = links_->get(ent);
            hierarchy != nullptr && hierarchy->has_parent()) {
            if (const auto* parent_moving = movings_->get(hierarchy->parent)) {
                parent_shown = parent_moving->shown;
                above        = &parent_shown;
            } else if (const auto* parent_world = worlds_->get(hierarchy->parent)) {
                parent_shown = parent_world->world;
                above        = &parent_shown;
            }
        }
        show_subtree_(ent, above, tick, between);
    }
}

auto transform_system::show_subtree_(
    entity ent, const mat4f* above, uint64 tick, float32 between
) -> void {
    auto& reg        = world_->registry();
    const auto& comp = *locals_->get(ent);
    auto* moving     = movings_->get(ent);
    if (moving == nullptr) {
        moving = &movings_->emplace(
            ent,
            moving_transform_component{
                .prior         = comp,
                .model_present = worlds_->get(ent)->model_present,
            }
        );
    }

    bool blends = moving->prior_tick == tick && tick != 0;
    if (blends) {
        const vec3f jump = comp.get_position() - moving->prior.get_position();
        blends           = math::dot(jump, jump) <= shown_jump_ * shown_jump_;
    }

    const mat4f local   = blends ?
          math::transform_matrix(
            math::lerp(moving->prior.get_position(), comp.get_position(), between),
            math::slerp(moving->prior.get_rotation(), comp.get_rotation(), between),
            math::lerp(moving->prior.get_scale(), comp.get_scale(), between)
        ) :
          local_of_(ent, comp);
    moving->shown       = above != nullptr ? *above * local : local;
    moving->shown_stamp = shown_stamp_;
    reg.notify_changed<shown_transform>(ent);
    if (moving->model_present) {
        reg.request_change<model_bounds_component>(ent);
    }
    if (blends) {
        blending_.push_back(ent);
    }

    const auto* hierarchy = links_->get(ent);
    if (hierarchy == nullptr) {
        return;
    }
    const mat4f shown = moving->shown;
    for (const entity child : hierarchy->children) {
        if (locals_->has(child)) {
            show_subtree_(child, &shown, tick, between);
        }
    }
}

auto transform_system::local_of_(
    entity ent, const transform_component& comp
) const -> mat4f {
    const auto& world = *worlds_->get(ent);
    return world.local_dirty ? comp.calc_matrix() : world.local;
}

auto transform_system::longest_shown_jump_() const -> float32 {
    const auto* grid = world_->system<world_grid_system>().grid();
    const int32 unit =
        grid != nullptr ? grid->world_units_per_voxel() : default_world_units_per_voxel;
    return longest_shown_step * static_cast<float32>(unit);
}

auto transform_system::mark_children_world_dirty(
    entity ent
) -> void {
    auto& reg             = world_->registry();
    const auto* hierarchy = links_->get(ent);
    if (hierarchy == nullptr) {
        return;
    }

    for (entity child : hierarchy->children) {
        if (auto* below = worlds_->get(child)) {
            if (below->subtree_stamp == subtree_stamp_) {
                continue;
            }

            below->subtree_stamp = subtree_stamp_;
            below->world_dirty   = true;
            reg.request_change<transform_component>(child);
        }
        mark_children_world_dirty(child);
    }
}

auto shown_matrix_of(
    const world& w, entity ent
) -> const mat4f& {
    if (const auto* moving = w.try_get<moving_transform_component>(ent)) {
        return moving->shown;
    }
    return w.get<world_transform_component>(ent).world;
}

auto shown_position_of(
    const world& w, entity ent
) -> vec3f {
    return shown_matrix_of(w, ent) * vec3f{0.0F, 0.0F, 0.0F};
}

auto world_matrix_of(
    const world& w, entity ent
) -> const mat4f& {
    return w.get<world_transform_component>(ent).world;
}

template void transform_system::on_add<transform_component>(entity);
template void transform_system::on_add<spatial_component>(entity);
template void transform_system::on_add<model_component>(entity);
template void transform_system::on_remove<transform_component>(entity);
template void transform_system::on_remove<model_component>(entity);

}  // namespace vw::ecs
