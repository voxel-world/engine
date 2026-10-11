module vw.sculptor;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import vw.platform;
import vw.gfx;

namespace vw::sculptor {

set_hitboxes_operation::set_hitboxes_operation(
    engine_type& engine, app_state& st, set_hitboxes_params params
)
    : engine_(&engine), state_(&st), params_(std::move(params)) {}

auto set_hitboxes_operation::execute() -> void {
    auto& world    = engine_->get_world();
    const auto ent = state_->scene.name_to_entity[params_.entity_name];

    previous_.reset();
    if (const auto* held = world.try_get<ecs::hitbox_component>(ent)) {
        previous_ = held->get_boxes();
    }
    apply_(params_.boxes);
}

auto set_hitboxes_operation::undo() -> void {
    apply_(previous_);
}

auto set_hitboxes_operation::apply_(
    const std::optional<std::vector<ecs::hitbox>>& boxes
) -> void {
    auto& world    = engine_->get_world();
    const auto ent = state_->scene.name_to_entity[params_.entity_name];

    if (world.has<ecs::hitbox_component>(ent)) {
        world.modify(ent).without<ecs::hitbox_component>();
    }
    if (boxes) {
        world.modify(ent).with(ecs::hitbox_component{*boxes});
    }
    state_->file.has_unsaved_changes = true;
}

}  // namespace vw::sculptor
