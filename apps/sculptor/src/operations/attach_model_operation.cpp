module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

attach_model_operation::attach_model_operation(
    engine_type& engine,
    app_state& state,
    vw::content::model_library& library,
    attach_model_params params
)
    : engine_(&engine), state_(&state), library_(&library), params_(std::move(params)) {}

auto attach_model_operation::execute() -> void {
    const auto it = state_->scene.name_to_entity.find(params_.name);
    if (it == state_->scene.name_to_entity.end()) {
        return;
    }

    auto loaded = library_->load_resource(params_.source);
    if (!loaded.has_value()) {
        return;
    }

    auto& world = engine_->get_world();
    world.modify(it->second).with<ecs::model_component>();
    static_cast<void>(
        world.system<ecs::model_system>().assign_copy(it->second, *loaded, params_.source)
    );

    state_->file.has_unsaved_changes = true;
}

auto attach_model_operation::undo() -> void {
    const auto it = state_->scene.name_to_entity.find(params_.name);
    if (it == state_->scene.name_to_entity.end()) {
        return;
    }

    engine_->get_world().system<ecs::model_system>().remove(it->second);
    state_->file.has_unsaved_changes = true;
}

}  // namespace vw::sculptor
