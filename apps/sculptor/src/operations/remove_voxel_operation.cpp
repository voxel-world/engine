module vw.sculptor;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

namespace vw::sculptor {

remove_voxel_operation::remove_voxel_operation(
    engine_type& engine, app_state& state, const remove_voxel_params& params
)
    : engine_(&engine), state_(&state), params_(params) {}

auto remove_voxel_operation::execute() -> void {
    const auto found = state_->scene.name_to_entity.find(params_.name);
    if (found == state_->scene.name_to_entity.end()) {
        return;
    }
    const auto ent    = found->second;
    previous_version_ = capture_volume(*engine_, ent);
    if (!previous_version_.valid()) {
        return;
    }
    const auto edited = engine_->get_world().system<ecs::model_system>().edit(ent, [&](auto& edit) {
        return edit.set_voxel(params_.position, color_ids::air);
    });
    if (edited) {
        state_->file.dirty_models.insert(ent);
        state_->file.has_unsaved_changes = true;
    }
}

auto remove_voxel_operation::undo() -> void {
    const auto found = state_->scene.name_to_entity.find(params_.name);
    if (found != state_->scene.name_to_entity.end() &&
        restore_volume(*engine_, found->second, previous_version_)) {
        state_->file.dirty_models.insert(found->second);
        state_->file.has_unsaved_changes = true;
    }
}

}  // namespace vw::sculptor
