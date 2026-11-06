module vw.world;

import std;
import vw.core;
import vw.physics;

namespace vw::ecs {
namespace {

constexpr log::log_category lc_{"world"};

struct update_scope final {
    bool& active;
    explicit update_scope(
        bool& value
    )
        : active{value} {
        active = true;
    }
    ~update_scope() {
        active = false;
    }
};

}  // namespace

world::world(
    const voxel_registry& voxel_types
)
    : world{voxel_types, collision_catalog::minimal()} {}

world::world(
    const voxel_registry& voxel_types, collision_catalog collisions
)
    : voxel_types_{&voxel_types}
    , collisions_{std::move(collisions)}
    , scheduler_{registry_} {
    resources_.add<asset::model_registry>();
    resources_.add<asset::animation_clip_registry>();
    resources_.add<frame_budget>();
    resources_.add<layer_table>();
    add_engine_systems_();
    core_systems_ = installed_systems_;

    const uint32 transform_id = component_id_of<transform_component>();
    const uint32 model_id     = component_id_of<model_component>();

    registry_.add_change_dep(transform_id, component_id_of<spatial_component>());
    registry_.add_change_dep(transform_id, component_id_of<world_view_component>());
    registry_.add_change_dep(transform_id, component_id_of<light_component>());
    registry_.add_change_dep(model_id, component_id_of<spatial_component>());

    registry_.watch(transform_id);
    registry_.watch(model_id);
    registry_.watch(component_id_of<spatial_component>());
    registry_.watch(component_id_of<light_component>());
    registry_.watch(component_id_of<world_view_component>());
}

auto world::add_engine_systems_() -> void {
    add_system<hierarchy_system>(tick_stage::simulate);
    add_system<animation_fsm_system>(tick_stage::simulate);
    add_system<physics_system>(tick_stage::simulate);
    add_system<transform_system>(tick_stage::pose);
    add_system<model_system>(tick_stage::pose);
    add_system<spatial_system>(tick_stage::pose);
    add_system<socket_system>(tick_stage::pose);
    add_system<animation_system>(tick_stage::pose);
    add_system<variant_system>(tick_stage::pose);
    add_system<structure_system>(tick_stage::pose);
    add_system<lod_system>(tick_stage::stream);
    add_system<light_system>(tick_stage::stream);
    add_system<world_grid_system>(tick_stage::stream);
    add_system<particle_system>(tick_stage::stream);
}

world::~world() {
    scheduler_.shutdown_all();
    while (!dormant_units_.empty()) {
        destroy_dormant_unit_(dormant_units_.size() - 1);
    }
    for (auto ent : registry_.alive_entities()) {
        destroy(ent);
    }
    scheduler_.destroy_all();
}

auto world::update(float32 frame_seconds) -> void {
    const update_scope processing{updating_};
    scheduler_.open_frame();
    clock_.advance(frame_seconds);
    elapsed_seconds_ += static_cast<float64>(std::max(frame_seconds, 0.0f));
    while (clock_.owes_step()) {
        static_cast<void>(clock_.take_step());
        tick_();
    }
    show_(frame_seconds);
}

auto world::step() -> void {
    const update_scope processing{updating_};
    scheduler_.open_frame();
    clock_.advance(physics::step_clock::step_seconds);
    elapsed_seconds_ += static_cast<float64>(physics::step_clock::step_seconds);
    static_cast<void>(clock_.take_step());
    tick_();
    show_(physics::step_clock::step_seconds);
}

auto world::tick_() -> void {
    registry_.open_change_tick();
    if (tick_count() >= tick_event_kept_ticks) {
        tick_events_.forget_before(tick_count() - tick_event_kept_ticks + 1);
    }
    ticking_ = true;
    for (const tick_stage stage : tick_stages) {
        scheduler_.run(stage, tick_seconds);
    }
    ticking_ = false;
}

auto world::show_(float32 frame_seconds) -> void {
    registry_.open_change_tick();
    for (const tick_stage stage : frame_stages) {
        scheduler_.run(stage, frame_seconds);
    }
    registry_.set_change_actor(no_change_actor);
    report_late_changes_();
}

auto world::report_late_changes_() -> void {
    const auto late = registry_.late_changes();
    for (; reported_late_changes_ < late.size(); ++reported_late_changes_) {
        const auto& change = late[reported_late_changes_];
        log::warn(
            lc_,
            "system '{}' reads the changed set of component {} before system '{}' writes it",
            scheduler_.actor_name(change.reader), change.component_id,
            scheduler_.actor_name(change.writer)
        );
    }
}

auto world::add_hook_(
    detail::component_hook_table& hooks, uint32 component_id, detail::component_hook hook
) -> void {
    const auto* pool = registry_.try_pool(component_id);
    if (pool != nullptr && pool->size() > 0) {
        throw std::logic_error(
            "a system observing a component must be added before the component is in use"
        );
    }

    if (component_id >= hooks.size()) {
        hooks.resize(static_cast<std::size_t>(component_id) + 1);
    }
    hooks[component_id].push_back(hook);
}

auto world::clear_changed() -> void {
    registry_.clear_changed();
    lifecycle_sealed_ = false;
}

auto world::create() -> modifier {
    return modifier(*this, registry_.create());
}

auto world::modify(entity ent) -> modifier {
    return modifier(*this, ent);
}

auto world::destroy(entity ent) noexcept -> void {
    if (ent.index < dormant_members_.size() && dormant_members_[ent.index].member == ent) {
        const auto slot = dormant_unit_slot_(dormant_members_[ent.index].root);
        if (slot != dormant_units_.size()) {
            destroy_dormant_unit_(slot);
            return;
        }
    }
    detach_components_(ent);
    registry_.destroy(ent);
}

auto world::batch_create(uint32 count) -> batch_modifier {
    return batch_modifier(*this, registry_.batch_create(count));
}

auto world::batch_modify(std::vector<entity> entities) -> batch_modifier {
    return batch_modifier(*this, std::move(entities));
}

auto world::batch_destroy(const std::vector<entity>& entities) noexcept -> void {
    for (const entity ent : entities) {
        if (registry_.exists(ent)) {
            destroy(ent);
        }
    }
}

auto world::registry() -> ecs::registry& {
    return registry_;
}

auto world::destroyed() const -> const std::vector<entity>& {
    return registry_.destroyed();
}

auto world::get_system_timings() const -> std::span<const system_timing> {
    return scheduler_.timings();
}

auto world::detach_components_(entity ent) noexcept -> void {
    for (uint32 id = 0; id < registry_.pool_count(); ++id) {
        const auto* pool = registry_.try_pool(id);
        if (pool == nullptr || !pool->has(ent)) {
            continue;
        }
        if (id < remove_hooks_.size() && remove_hooks_[id] != nullptr) {
            remove_hooks_[id](*this, ent);
        }
    }
}

}  // namespace vw::ecs
