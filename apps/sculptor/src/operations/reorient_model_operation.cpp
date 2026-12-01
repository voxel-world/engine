module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

reorient_model_operation::reorient_model_operation(
    engine_type& eng, app_state& st, const reorient_model_params& params
)
    : engine_(&eng), state_(&st), params_(params) {}

auto reorient_model_operation::execute() -> void {
    const auto ent = state_->scene.name_to_entity[params_.name];

    auto& world = engine_->get_world();

    const auto model = world.system<ecs::model_system>().read(ent);
    if (!model.valid()) {
        return;
    }

    auto turned = vw::content::reoriented(model, params_.how);

    if (!turned)
        return;
    previous_ = capture_volume(*engine_, ent);
    if (!replace_volume(*engine_, ent, std::move(*turned)))
        return;
    state_->volume.selection.reset();
    state_->file.has_unsaved_changes = true;
}

auto reorient_model_operation::undo() -> void {
    if (!previous_.valid()) {
        return;
    }

    const auto ent = state_->scene.name_to_entity[params_.name];

    static_cast<void>(restore_volume(*engine_, ent, previous_));
    state_->volume.selection.reset();
    state_->file.has_unsaved_changes = true;
}

}  // namespace vw::sculptor
