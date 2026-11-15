module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

trim_model_operation::trim_model_operation(
    engine_type& eng, app_state& st, const trim_model_params& params
)
    : engine_(&eng), state_(&st), params_(params) {}

auto trim_model_operation::execute() -> void {
    const auto ent = state_->scene.name_to_entity[params_.name];

    auto& world     = engine_->get_world();
    auto& model_reg = world.resource<vw::content::model_registry>();

    const auto model = world.system<ecs::model_system>().resource(ent);
    if (!model) {
        return;
    }

    auto cut = vw::content::trimmed(model, model_reg);
    if (!cut) {
        return;
    }

    previous_ = capture_volume(*engine_, ent);
    static_cast<void>(replace_volume(*engine_, ent, cut));
    state_->file.has_unsaved_changes = true;
}

auto trim_model_operation::undo() -> void {
    if (!previous_.valid()) {
        return;
    }

    const auto ent = state_->scene.name_to_entity[params_.name];

    static_cast<void>(restore_volume(*engine_, ent, previous_));
    state_->file.has_unsaved_changes = true;
}

}  // namespace vw::sculptor
