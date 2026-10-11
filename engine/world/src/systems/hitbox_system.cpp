module vw.world;

import std;
import vw.core;

namespace vw::ecs {

hitbox_system::hitbox_system(world& w)
    : world_(&w) {}

auto hitbox_system::update(float32) -> void {}

hitbox_system::hitbox_modifier::hitbox_modifier(
    hitbox_system* system, entity ent
)
    : system_(system), entity_(ent) {}

auto hitbox_system::modify(
    entity ent
) -> hitbox_modifier {
    return hitbox_modifier(this, ent);
}

auto hitbox_system::hitbox_modifier::add_box(
    const hitbox& box
) -> hitbox_modifier& {
    auto* comp = system_->world_->try_get<hitbox_component>(entity_);
    if (comp == nullptr || comp->find(box.name) != nullptr) {
        return *this;
    }
    comp->boxes_.push_back(box);
    return *this;
}

auto hitbox_system::hitbox_modifier::set_box(
    std::string_view name, const hitbox& box
) -> hitbox_modifier& {
    auto* comp = system_->world_->try_get<hitbox_component>(entity_);
    if (comp == nullptr) {
        return *this;
    }
    const auto it = std::ranges::find(comp->boxes_, name, &hitbox::name);
    const bool taken = box.name != name && comp->find(box.name) != nullptr;
    if (it != comp->boxes_.end() && !taken) {
        *it = box;
    }
    return *this;
}

auto hitbox_system::hitbox_modifier::remove_box(
    std::string_view name
) -> hitbox_modifier& {
    auto* comp = system_->world_->try_get<hitbox_component>(entity_);
    if (comp == nullptr) {
        return *this;
    }
    std::erase_if(comp->boxes_, [&](const hitbox& box) { return box.name == name; });
    return *this;
}

}  // namespace vw::ecs
