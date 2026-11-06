module vw.sculptor;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.platform;
import vw.gfx;

namespace vw::sculptor {

remove_model_component_operation::remove_model_component_operation(
    engine_type& engine, app_state& state, const remove_model_component_params& params
)
    : engine_(&engine), state_(&state), params_(params) {}

auto remove_model_component_operation::execute() -> void {
    auto& world = engine_->get_world();

    if (!state_->scene.name_to_entity.contains(params_.name)) {
        return;
    }
    const auto ent         = state_->scene.name_to_entity[params_.name];
    const auto& model_comp = world.get<ecs::model_component>(ent);

    if (model_comp.has_model()) {
        saved_model_  = capture_volume(*engine_, ent);
        saved_source_ = model_comp.source;
    }

    world.system<ecs::model_system>().remove(ent);
    state_->file.has_unsaved_changes = true;
}

auto remove_model_component_operation::undo() -> void {
    auto& world = engine_->get_world();

    if (!state_->scene.name_to_entity.contains(params_.name)) {
        return;
    }
    const auto ent = state_->scene.name_to_entity[params_.name];

    world.modify(ent).with<ecs::model_component>();
    static_cast<void>(world.system<ecs::model_system>().restore(ent, saved_model_, saved_source_));
    state_->file.has_unsaved_changes = true;
}

}  // namespace vw::sculptor
