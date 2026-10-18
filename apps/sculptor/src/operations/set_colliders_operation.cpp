module vw.sculptor;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import vw.platform;
import vw.gfx;

namespace vw::sculptor {

set_colliders_operation::set_colliders_operation(
    engine_type& engine, app_state& st, set_colliders_params params
)
    : engine_(&engine), state_(&st), params_(std::move(params)) {}

auto set_colliders_operation::execute() -> void {
    auto& world    = engine_->get_world();
    const auto ent = state_->scene.name_to_entity[params_.entity_name];

    previous_.reset();
    if (const auto* held = world.try_get<ecs::collider_component>(ent)) {
        previous_ = held->get_boxes();
    }
    apply_(params_.boxes);
}

auto set_colliders_operation::undo() -> void {
    apply_(previous_);
}

auto set_colliders_operation::apply_(
    const std::optional<std::vector<ecs::collider_box>>& boxes
) -> void {
    auto& world    = engine_->get_world();
    const auto ent = state_->scene.name_to_entity[params_.entity_name];

    if (world.has<ecs::collider_component>(ent)) {
        world.modify(ent).without<ecs::collider_component>();
    }
    if (boxes) {
        world.modify(ent).with(ecs::collider_component{*boxes});
    }
    state_->file.has_unsaved_changes = true;
}

}  // namespace vw::sculptor
