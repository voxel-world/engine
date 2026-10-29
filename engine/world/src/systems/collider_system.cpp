module vw.world;

import std;
import vw.core;

namespace vw::ecs {

auto body_box_of(
    const world& w, entity ent
) -> const collider_box* {
    const auto* collider = w.try_get<collider_component>(ent);
    return collider != nullptr ? collider->get_body() : nullptr;
}

collider_system::collider_system(world& w)
    : world_(&w) {}

auto collider_system::update(float32) -> void {}

collider_system::collider_modifier::collider_modifier(
    collider_system* system, entity ent
)
    : system_(system), entity_(ent) {}

auto collider_system::modify(
    entity ent
) -> collider_modifier {
    return collider_modifier(this, ent);
}

auto collider_system::collider_modifier::add_box(
    const collider_box& box
) -> collider_modifier& {
    auto* comp = system_->world_->registry().try_get<collider_component>(entity_);
    if (comp == nullptr || comp->find(box.name) != nullptr) {
        return *this;
    }
    comp->boxes_.push_back(box);
    return *this;
}

auto collider_system::collider_modifier::set_box(
    std::string_view name, const collider_box& box
) -> collider_modifier& {
    auto* comp = system_->world_->registry().try_get<collider_component>(entity_);
    if (comp == nullptr) {
        return *this;
    }
    const auto it = std::ranges::find(comp->boxes_, name, &collider_box::name);
    const bool taken = box.name != name && comp->find(box.name) != nullptr;
    if (it != comp->boxes_.end() && !taken) {
        *it = box;
    }
    return *this;
}

auto collider_system::collider_modifier::remove_box(
    std::string_view name
) -> collider_modifier& {
    auto* comp = system_->world_->registry().try_get<collider_component>(entity_);
    if (comp == nullptr) {
        return *this;
    }
    std::erase_if(comp->boxes_, [&](const collider_box& box) { return box.name == name; });
    return *this;
}

// см. docs/ENGINE.md#коллайдер
auto collider_system::collider_modifier::set_body(
    const vec3f& size, const vec3f& centre
) -> collider_modifier& {
    auto* comp = system_->world_->registry().try_get<collider_component>(entity_);
    if (comp == nullptr) {
        return *this;
    }
    const auto it = std::ranges::find(comp->boxes_, collider_component::body_name, &collider_box::name);
    collider_box body{
        .name     = std::string{collider_component::body_name},
        .position = centre,
        .size     = size,
        .flags    = collider_flags::solid,
    };
    if (it != comp->boxes_.end()) {
        body.rotation = it->rotation;
        body.flags    = it->flags | collider_flags::solid;
        *it           = std::move(body);
    } else {
        comp->boxes_.push_back(std::move(body));
    }
    return *this;
}

auto collider_system::collider_modifier::set_passable(
    bool passable
) -> collider_modifier& {
    if (auto* comp = system_->world_->registry().try_get<collider_component>(entity_)) {
        comp->passable_ = passable;
    }
    return *this;
}

auto collider_system::collider_modifier::set_collides_with(
    spatial_layer_mask layers
) -> collider_modifier& {
    if (auto* comp = system_->world_->registry().try_get<collider_component>(entity_)) {
        comp->collides_with_ = layers;
    }
    return *this;
}

}  // namespace vw::ecs
