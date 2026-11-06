module vw.sculptor;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.platform;
import vw.gfx;

namespace vw::sculptor {

add_model_component_operation::add_model_component_operation(
    engine_type& engine, app_state& state, const add_model_component_params& params
)
    : engine_(&engine), state_(&state), params_(params) {}

auto add_model_component_operation::execute() -> void {
    auto& world = engine_->get_world();

    if (!state_->scene.name_to_entity.contains(params_.name)) {
        return;
    }
    const auto ent = state_->scene.name_to_entity[params_.name];

    if (params_.size.x < 1 || params_.size.y < 1 || params_.size.z < 1 || params_.size.x > 64 ||
        params_.size.y > 64 || params_.size.z > 64) {
        return;
    }
    world.modify(ent).with<ecs::model_component>();

    const voxel fill = params_.fill.value_or(state_->tool.selected_voxel);

    auto& models = world.system<ecs::model_system>();
    auto content = models.store().create_builder(params_.size);
    if (!content || !content->fill(fill) ||
        !content->set_pivot(
            vec3f{params_.size.x / 2.f, params_.size.y / 2.f, params_.size.z / 2.f}
        )) {
        return;
    }
    auto owner = models.store().create_dynamic(std::move(*content));
    if (!owner || !models.adopt(ent, models.store(), std::move(*owner))) {
        return;
    }
    state_->file.has_unsaved_changes = true;
}

auto add_model_component_operation::undo() -> void {
    auto& world = engine_->get_world();

    if (!state_->scene.name_to_entity.contains(params_.name)) {
        return;
    }
    const auto ent = state_->scene.name_to_entity[params_.name];

    world.system<ecs::model_system>().remove(ent);
    state_->file.has_unsaved_changes = true;
}

}  // namespace vw::sculptor
