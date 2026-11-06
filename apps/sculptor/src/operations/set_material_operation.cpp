module vw.sculptor;

import std;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.gfx;

namespace vw::sculptor {

set_material_operation::set_material_operation(
    engine_type& engine, app_state& state, const set_material_params& params
)
    : engine_(&engine), state_(&state), params_(params) {}

auto set_material_operation::execute() -> void {
    const auto found = state_->scene.name_to_entity.find(params_.name);
    if (found == state_->scene.name_to_entity.end()) {
        return;
    }
    const auto ent    = found->second;
    previous_version_ = capture_volume(*engine_, ent);
    if (!previous_version_.valid()) {
        return;
    }
    const auto before = previous_version_.view();
    const auto edited = engine_->get_world().system<ecs::model_system>().edit(ent, [&](auto& edit) {
        edit.set_voxel(
            params_.position, matter{before.get_voxel(params_.position), params_.made_of}
        );
    });
    if (edited) {
        state_->file.dirty_models.insert(ent);
        state_->file.has_unsaved_changes = true;
    }
}

auto set_material_operation::undo() -> void {
    const auto found = state_->scene.name_to_entity.find(params_.name);
    if (found != state_->scene.name_to_entity.end() &&
        restore_volume(*engine_, found->second, previous_version_)) {
        state_->file.dirty_models.insert(found->second);
        state_->file.has_unsaved_changes = true;
    }
}

}  // namespace vw::sculptor
