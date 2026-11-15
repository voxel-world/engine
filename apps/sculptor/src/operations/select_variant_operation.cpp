module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

select_variant_operation::select_variant_operation(
    engine_type& eng,
    app_state& st,
    vw::content::model_library& library,
    const select_variant_params& params
)
    : engine_(&eng), state_(&st), library_(&library), params_(params) {}

auto select_variant_operation::execute() -> void {
    const auto ent = state_->scene.name_to_entity[params_.name];

    auto& world = engine_->get_world();
    if (!world.has<ecs::variant_slot_component>(ent)) {
        return;
    }

    previous_ = world.get<ecs::variant_slot_component>(ent).selected;

    const auto result =
        select_document_variant(*engine_, *state_, *library_, ent, params_.index, executed_);
    if (!result) {
        log::warn(
            "failed to put candidate {} into slot '{}'",
            params_.index,
            world.get<ecs::variant_slot_component>(ent).name
        );
        return;
    }

    executed_                        = true;
    state_->file.has_unsaved_changes = true;
}

auto select_variant_operation::undo() -> void {
    const auto ent = state_->scene.name_to_entity[params_.name];

    auto& world = engine_->get_world();
    if (!world.has<ecs::variant_slot_component>(ent)) {
        return;
    }

    static_cast<void>(select_document_variant(*engine_, *state_, *library_, ent, previous_, true));

    state_->file.has_unsaved_changes = true;
}

}  // namespace vw::sculptor
