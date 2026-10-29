module vw.sculptor;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import vw.platform;
import vw.gfx;

namespace vw::sculptor {

set_socket_transform_operation::set_socket_transform_operation(
    engine_type& engine, app_state& st, const set_socket_transform_params& params
)
    : engine_(&engine), state_(&st), params_(params) {}

auto set_socket_transform_operation::execute() -> void {
    auto& world = engine_->get_world();
    auto ent    = state_->scene.name_to_entity[params_.entity_name];

    auto& socket_comp = world.get<ecs::socket_component>(ent);
    const auto* sp    = socket_comp.find(params_.socket_name);
    if (!sp) {
        return;
    }

    previous_position_ = sp->position;
    previous_rotation_ = sp->rotation;
    previous_scale_    = sp->scale;

    auto& sockets = const_cast<std::vector<ecs::socket_point>&>(socket_comp.sockets);
    for (auto& slot : sockets) {
        if (slot.name == params_.socket_name) {
            slot.position = params_.position;
            slot.rotation = params_.rotation;
            slot.scale    = params_.scale;
            break;
        }
    }

    update_attached_(params_.position, params_.rotation, params_.scale);
    update_preview_(params_.position, params_.rotation, params_.scale);
    state_->file.has_unsaved_changes = true;
}

auto set_socket_transform_operation::undo() -> void {
    auto& world = engine_->get_world();
    auto ent    = state_->scene.name_to_entity[params_.entity_name];

    auto& socket_comp = world.get<ecs::socket_component>(ent);
    auto& sockets     = const_cast<std::vector<ecs::socket_point>&>(socket_comp.sockets);
    for (auto& slot : sockets) {
        if (slot.name == params_.socket_name) {
            slot.position = previous_position_;
            slot.rotation = previous_rotation_;
            slot.scale    = previous_scale_;
            break;
        }
    }

    update_attached_(previous_position_, previous_rotation_, previous_scale_);
    update_preview_(previous_position_, previous_rotation_, previous_scale_);
    state_->file.has_unsaved_changes = true;
}

auto set_socket_transform_operation::update_attached_(
    const vec3f& position, const quat& rotation, const vec3f& scale
) -> void {
    auto& world = engine_->get_world();
    auto ent    = state_->scene.name_to_entity[params_.entity_name];

    world.system<ecs::socket_system>().move_socket(ent, params_.socket_name, {.position = position, .rotation = rotation, .scale = scale});
}

auto set_socket_transform_operation::update_preview_(
    const vec3f& position, const quat& rotation, const vec3f& scale
) -> void {
    const auto pkey = socket_state::socket_preview_key(params_.entity_name, params_.socket_name);
    const auto it   = state_->sockets.socket_previews.find(pkey);
    if (it == state_->sockets.socket_previews.end()) {
        return;
    }

    const auto& preview = it->second;
    if (preview.entities.empty()) {
        return;
    }

    const ecs::socket_point moved{.position = position, .rotation = rotation, .scale = scale};
    const ecs::socket_placement at = ecs::place_in_socket(moved, preview.own);
    auto& transform_sys = engine_->get_world().system<ecs::transform_system>();
    engine_->get_world().edit<ecs::transform_component>(preview.entities[0]).set_position(at.position);
    engine_->get_world().edit<ecs::transform_component>(preview.entities[0]).set_rotation(at.rotation);
    engine_->get_world().edit<ecs::transform_component>(preview.entities[0]).set_scale(at.scale);
}

}  // namespace vw::sculptor
