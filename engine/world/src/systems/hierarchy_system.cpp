module vw.world;

import std;
import vw.core;

namespace vw::ecs {

hierarchy_system::hierarchy_system(world& w)
    : world_{&w} {}

auto hierarchy_system::update(float32) -> void {}

auto hierarchy_system::cleanup(
    entity ent
) -> void {
    auto& reg = world_->registry();
    if (!reg.has<hierarchy_component>(ent)) {
        return;
    }

    auto& hierarchy_comp = reg.get<hierarchy_component>(ent);
    auto parent = invalid_entity;

    if (hierarchy_comp.has_parent()) {
        parent = hierarchy_comp.parent;
        if (reg.has<hierarchy_component>(parent)) {
            auto& parent_comp = reg.get<hierarchy_component>(parent);
            std::erase(parent_comp.children, ent);
        }
    }

    const auto& children = hierarchy_comp.children;
    for (entity child : children) {
        if (reg.has<hierarchy_component>(child)) {
            auto& child_comp = reg.get<hierarchy_component>(child);
            child_comp.parent = invalid_entity;

            world_->system<transform_system>().mark_world_dirty(child);
        }
    }
}

auto hierarchy_system::get_hierarchy_depth(
    entity ent
) const -> std::size_t {
    constexpr std::size_t max_hierarchy_depth = 64;

    std::size_t depth = 0;
    entity current    = ent;

    const auto& reg = world_->registry();
    while (depth < max_hierarchy_depth) {
        const auto* hierarchy_comp = reg.try_get<hierarchy_component>(current);
        if (hierarchy_comp == nullptr || !hierarchy_comp->has_parent()) {
            break;
        }

        current = hierarchy_comp->parent;
        ++depth;
    }

    return depth;
}

auto hierarchy_system::set_parent(
    entity child, entity parent, std::size_t index
) -> void {
    if (!parent.is_valid()) {
        throw std::invalid_argument("parent is not valid");
    }

    if (!child.is_valid()) {
        throw std::invalid_argument("child is not valid");
    }

    if (parent == child) {
        throw std::invalid_argument("parent and child cannot be the same");
    }

    if (check_hierarchy_cycle(parent, child)) {
        throw std::invalid_argument("setting parent to child would create a hierarchy cycle");
    }

    auto& reg = world_->registry();

    if (reg.has<hierarchy_component>(child)) {
        const auto previous = reg.get<hierarchy_component>(child).parent;
        if (previous.is_valid() && reg.has<hierarchy_component>(previous)) {
            std::erase(reg.get<hierarchy_component>(previous).children, child);
        }
    }

    if (reg.has<hierarchy_component>(parent)) {
        auto& children  = reg.get<hierarchy_component>(parent).children;
        const auto slot = std::min(index, children.size());
        children.insert(children.begin() + static_cast<std::ptrdiff_t>(slot), child);
    }

    if (reg.has<hierarchy_component>(child)) {
        auto& child_component   = reg.get<hierarchy_component>(child);
        child_component.parent = parent;

        world_->system<transform_system>().mark_world_dirty(child);
    }

}

auto hierarchy_system::remove_parent(
    entity child
) -> void {
    auto& reg = world_->registry();
    if (reg.has<hierarchy_component>(child)) {
        auto& child_component = reg.get<hierarchy_component>(child);

        if (reg.has<hierarchy_component>(child_component.parent)) {
            auto& parent_component =
                reg.get<hierarchy_component>(child_component.parent);
            std::erase_if(parent_component.children, [child](entity e) {
                return e == child;
            });
        }

        child_component.parent = invalid_entity;

        world_->system<transform_system>().mark_world_dirty(child);
    }

}

auto hierarchy_system::check_hierarchy_cycle(entity parent, entity child) const -> bool {
    entity current = parent;

    auto& reg = world_->registry();
    while (current.is_valid() && reg.has<hierarchy_component>(current)) {
        const auto& current_component = reg.get<hierarchy_component>(current);
        if (current_component.parent == child) {
            return true;
        }
        current = current_component.parent;
    }

    return false;
}

}  // namespace vw::ecs
