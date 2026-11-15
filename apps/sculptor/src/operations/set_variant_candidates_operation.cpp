module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

set_variant_candidates_operation::set_variant_candidates_operation(
    engine_type& eng,
    app_state& st,
    vw::content::model_library& library,
    const set_variant_candidates_params& params
)
    : engine_(&eng), state_(&st), library_(&library), params_(params) {}

auto set_variant_candidates_operation::apply_(
    ecs::entity ent, std::size_t index, bool resolve_aliases
) const -> void {
    static_cast<void>(
        select_document_variant(*engine_, *state_, *library_, ent, index, resolve_aliases)
    );
}

auto set_variant_candidates_operation::execute() -> void {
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
    auto& slot      = world.edit<ecs::variant_slot_component>(ent);
    previous_       = slot.candidates;
    previous_index_ = slot.selected;

    const bool moved                 = ecs::replace_candidates(slot, params_.candidates);
    state_->file.has_unsaved_changes = true;

    if (moved && !params_.candidates.empty()) {
        apply_(ent, slot.selected, executed_);
    }
    executed_ = true;
}

auto set_variant_candidates_operation::undo() -> void {
    if (!state_->scene.name_to_entity.contains(params_.name)) {
        return;
    }

    const auto ent = state_->scene.name_to_entity[params_.name];
    auto& world    = engine_->get_world();
    if (!world.has<ecs::variant_slot_component>(ent)) {
        return;
    }

    auto& slot = world.edit<ecs::variant_slot_component>(ent);
    ecs::replace_candidates(slot, previous_);
    slot.selected = previous_index_;

    if (!previous_.empty()) {
        apply_(ent, previous_index_, true);
    }

    static_cast<void>(restore_volume(*engine_, ent, previous_volume_));
    state_->file.has_unsaved_changes = true;
}

}  // namespace vw::sculptor
