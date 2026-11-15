module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

remove_variant_slot_operation::remove_variant_slot_operation(
    engine_type& eng,
    app_state& st,
    vw::content::model_library& library,
    const remove_variant_slot_params& params
)
    : engine_(&eng), state_(&st), library_(&library), params_(params) {}

auto remove_variant_slot_operation::execute() -> void {
    if (!state_->scene.name_to_entity.contains(params_.name)) {
        return;
    }

    const auto ent = state_->scene.name_to_entity[params_.name];
    auto& world    = engine_->get_world();
    if (!world.has<ecs::variant_slot_component>(ent)) {
        return;
    }

    previous_volume_ = capture_volume(*engine_, ent);
    remember_candidate(*engine_, *state_, ent);
    const auto& slot = world.get<ecs::variant_slot_component>(ent);
    saved_name_      = slot.name;
    saved_           = slot.candidates;
    saved_index_     = slot.selected;
    saved_targets_   = slot.required_targets;
    saved_sockets_   = slot.required_sockets;

    for (const auto content : slot.content) {
        world.destroy(content);
    }

    world.modify(ent).without<ecs::variant_slot_component>();

    state_->file.has_unsaved_changes = true;
}

auto remove_variant_slot_operation::undo() -> void {
    if (!state_->scene.name_to_entity.contains(params_.name)) {
        return;
    }

    const auto ent = state_->scene.name_to_entity[params_.name];
    auto& world    = engine_->get_world();

    world.modify(ent).with<ecs::variant_slot_component>();

    auto& slot = world.edit<ecs::variant_slot_component>(ent);
    slot.name  = saved_name_;
    ecs::replace_candidates(slot, saved_);
    slot.required_targets = saved_targets_;
    slot.required_sockets = saved_sockets_;
    slot.selected         = saved_index_;

    if (!saved_.empty()) {
        static_cast<void>(
            select_document_variant(*engine_, *state_, *library_, ent, saved_index_, true)
        );
    }

    static_cast<void>(restore_volume(*engine_, ent, previous_volume_));
    state_->file.has_unsaved_changes = true;
}

}  // namespace vw::sculptor
