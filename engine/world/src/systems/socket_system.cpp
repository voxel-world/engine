module vw.world;

import std;
import vw.core;

namespace vw::ecs {

// см. docs/ENGINE.md#сокеты
auto compose_placements(
    const socket_placement& outer, const socket_placement& inner
) -> socket_placement {
    return {
        .position = outer.position + (math::rotation_matrix(outer.rotation) * (outer.scale * inner.position)),
        .rotation = outer.rotation * inner.rotation,
        .scale    = outer.scale * inner.scale,
    };
}

auto invert_placement(
    const socket_placement& placed
) -> socket_placement {
    const quat back{-placed.rotation.x, -placed.rotation.y, -placed.rotation.z, placed.rotation.w};
    const vec3f shrunk{1.0f / placed.scale.x, 1.0f / placed.scale.y, 1.0f / placed.scale.z};
    const vec3f undone = math::rotation_matrix(back) * placed.position;
    return {
        .position = vec3f{-undone.x * shrunk.x, -undone.y * shrunk.y, -undone.z * shrunk.z},
        .rotation = back,
        .scale    = shrunk,
    };
}

auto place_in_socket(
    const socket_point& socket, const socket_placement& own
) -> socket_placement {
    return compose_placements(
        {.position = socket.position, .rotation = socket.rotation, .scale = socket.scale}, own
    );
}

namespace {

auto settle(world& w, const socket_point& socket, const socket_attachment& held) -> void {
    const socket_placement at = place_in_socket(socket, held.own);
    w.system<transform_system>().modify(held.item)
        .set_position(at.position)
        .set_rotation(at.rotation)
        .set_scale(at.scale);
}

auto find_socket(socket_component* comp, std::vector<socket_point>& sockets, const std::string& name) -> socket_point* {
    static_cast<void>(comp);
    const auto it = std::ranges::find_if(sockets, [&](const socket_point& sp) { return sp.name == name; });
    return it != sockets.end() ? &*it : nullptr;
}

}  // namespace

socket_system::socket_system(world& w)
    : world_(&w) {}

auto socket_system::update(float32) -> void {}

auto socket_system::cleanup(
    entity ent
) -> void {
    auto& reg = world_->registry();
    if (!reg.has<socket_component>(ent)) {
        return;
    }
    auto& comp = reg.get<socket_component>(ent);
    for (auto& slot : comp.sockets_) {
        for (const socket_attachment& held : slot.attached) {
            world_->system<hierarchy_system>().modify(held.item).remove_parent();
        }
        slot.attached.clear();
    }
}

socket_system::socket_modifier::socket_modifier(
    socket_system* system, entity ent
)
    : system_(system), entity_(ent) {}

auto socket_system::modify(
    entity ent
) -> socket_modifier {
    return socket_modifier(this, ent);
}

auto socket_system::socket_modifier::attach(
    const std::string& socket_name, entity child
) -> socket_modifier& {
    auto& reg = system_->world_->registry();
    if (!reg.has<socket_component>(entity_)) {
        return *this;
    }
    auto& comp = reg.get<socket_component>(entity_);
    auto* slot = find_socket(&comp, comp.sockets_, socket_name);
    if (slot == nullptr || slot->holds(child)) {
        return *this;
    }

    socket_attachment held{.item = child};
    if (const auto* placed = reg.try_get<transform_component>(child)) {
        held.own = {
            .position = placed->get_position(), .rotation = placed->get_rotation(), .scale = placed->get_scale()
        };
    }
    slot->attached.push_back(held);
    system_->world_->system<hierarchy_system>().modify(child).set_parent(entity_);
    settle(*system_->world_, *slot, held);
    return *this;
}

auto socket_system::socket_modifier::detach(
    const std::string& socket_name
) -> socket_modifier& {
    auto& reg = system_->world_->registry();
    if (!reg.has<socket_component>(entity_)) {
        return *this;
    }
    auto& comp = reg.get<socket_component>(entity_);
    auto* slot = find_socket(&comp, comp.sockets_, socket_name);
    if (slot == nullptr) {
        return *this;
    }
    for (const socket_attachment& held : slot->attached) {
        system_->world_->system<hierarchy_system>().modify(held.item).remove_parent();
    }
    slot->attached.clear();
    return *this;
}

auto socket_system::socket_modifier::detach(
    const std::string& socket_name, entity child
) -> socket_modifier& {
    auto& reg = system_->world_->registry();
    if (!reg.has<socket_component>(entity_)) {
        return *this;
    }
    auto& comp = reg.get<socket_component>(entity_);
    auto* slot = find_socket(&comp, comp.sockets_, socket_name);
    if (slot == nullptr || !slot->holds(child)) {
        return *this;
    }
    std::erase_if(slot->attached, [&](const socket_attachment& held) { return held.item == child; });
    system_->world_->system<hierarchy_system>().modify(child).remove_parent();
    return *this;
}

auto socket_system::socket_modifier::move_socket(
    const std::string& socket_name, const socket_placement& to
) -> socket_modifier& {
    auto& reg = system_->world_->registry();
    if (!reg.has<socket_component>(entity_)) {
        return *this;
    }
    auto& comp = reg.get<socket_component>(entity_);
    auto* slot = find_socket(&comp, comp.sockets_, socket_name);
    if (slot == nullptr) {
        return *this;
    }
    slot->position = to.position;
    slot->rotation = to.rotation;
    slot->scale    = to.scale;
    for (const socket_attachment& held : slot->attached) {
        settle(*system_->world_, *slot, held);
    }
    return *this;
}

auto socket_system::socket_modifier::add_socket(
    const std::string& name, const vec3f& position, const quat& rotation, const vec3f& scale
) -> socket_modifier& {
    auto& reg = system_->world_->registry();
    if (!reg.has<socket_component>(entity_)) {
        return *this;
    }
    auto& comp = reg.get<socket_component>(entity_);
    comp.sockets_.push_back(socket_point{name, position, rotation, scale, {}});
    return *this;
}

auto socket_system::socket_modifier::remove_socket(
    const std::string& name
) -> socket_modifier& {
    auto& reg = system_->world_->registry();
    if (!reg.has<socket_component>(entity_)) {
        return *this;
    }
    auto& comp = reg.get<socket_component>(entity_);
    auto it    = std::ranges::find_if(comp.sockets_, [&](const socket_point& sp) -> auto {
        return sp.name == name;
    });
    if (it == comp.sockets_.end()) {
        return *this;
    }
    for (const socket_attachment& held : it->attached) {
        system_->world_->system<hierarchy_system>().modify(held.item).remove_parent();
    }
    comp.sockets_.erase(it);
    return *this;
}

}  // namespace vw::ecs
