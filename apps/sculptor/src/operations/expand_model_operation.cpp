module vw.sculptor;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

namespace vw::sculptor {

expand_model_operation::expand_model_operation(
    engine_type& engine, app_state& state, const expand_model_params& params
)
    : engine_(&engine), state_(&state), params_(params) {}

auto expand_model_operation::execute() -> void {
    const auto ent     = state_->scene.name_to_entity.at(params_.name);
    auto& world        = engine_->get_world();
    const auto current = world.system<ecs::model_system>().resource(ent);
    if (!current) {
        return;
    }
    const vec3i at_min{
        std::max(-params_.dir.x, 0), std::max(-params_.dir.y, 0), std::max(-params_.dir.z, 0)
    };
    const vec3i at_max{
        std::max(params_.dir.x, 0), std::max(params_.dir.y, 0), std::max(params_.dir.z, 0)
    };
    const auto size = current.read().size() + at_min + at_max;
    if (size.x > 64 || size.y > 64 || size.z > 64) {
        return;
    }
    previous_        = capture_volume(*engine_, ent);
    const auto grown = vw::content::resized(
        current, at_min, at_max, world.resource<vw::content::model_registry>()
    );
    if (grown && replace_volume(*engine_, ent, grown)) {
        state_->file.has_unsaved_changes = true;
    }
}

auto expand_model_operation::undo() -> void {
    const auto ent = state_->scene.name_to_entity.at(params_.name);
    if (restore_volume(*engine_, ent, previous_)) {
        state_->file.has_unsaved_changes = true;
    }
}

}  // namespace vw::sculptor
