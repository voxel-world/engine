module vw.world;

import std;
import vw.core;

namespace vw::ecs {

auto compose_placements(
    const socket_placement& outer, const socket_placement& inner
) -> socket_placement {
    return {
        .position = outer.position +
            (math::rotation_matrix(outer.rotation) * (outer.scale * inner.position)),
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

auto settle(
    world& w, const socket_point& socket, const socket_attachment& held
) -> void {
    const socket_placement at = place_in_socket(socket, held.own);
    w.edit<ecs::transform_component>(held.item).set_position(at.position);
    w.edit<ecs::transform_component>(held.item).set_rotation(at.rotation);
    w.edit<ecs::transform_component>(held.item).set_scale(at.scale);
}

auto find_socket(
    socket_component* comp, std::vector<socket_point>& sockets, const std::string& name
) -> socket_point* {
    static_cast<void>(comp);
    const auto it =
        std::ranges::find_if(sockets, [&](const socket_point& sp) { return sp.name == name; });
    return it != sockets.end() ? &*it : nullptr;
}

}  // namespace

socket_system::socket_system(
    world& w
)
    : world_(&w) {}

auto socket_system::update(
    float32
) -> void {}

auto socket_system::cleanup(
    entity ent
) -> void {
    auto& reg = world_->registry();
    if (!reg.has<socket_component>(ent)) {
        return;
    }
    auto& comp = reg.get<socket_component>(ent);
    for (auto& slot : comp.sockets) {
        for (const socket_attachment& held : slot.attached) {
            world_->system<hierarchy_system>().remove_parent(held.item);
        }
        slot.attached.clear();
    }
}

auto socket_system::attach(
    entity holder, const std::string& socket_name, entity child
) -> void {
    auto& reg = world_->registry();
    if (!reg.has<socket_component>(holder)) {
        return;
    }
    auto& comp = reg.get<socket_component>(holder);
    auto* slot = find_socket(&comp, comp.sockets, socket_name);
    if (slot == nullptr || slot->holds(child)) {
        return;
    }

    socket_attachment held{.item = child};
    if (const auto* placed = reg.try_get<transform_component>(child)) {
        held.own = {
            .position = placed->get_position(),
            .rotation = placed->get_rotation(),
            .scale    = placed->get_scale()
        };
    }
    slot->attached.push_back(held);
    world_->system<hierarchy_system>().set_parent(child, holder);
    settle(*world_, *slot, held);
}

auto socket_system::detach(
    entity holder, const std::string& socket_name
) -> void {
    auto& reg = world_->registry();
    if (!reg.has<socket_component>(holder)) {
        return;
    }
    auto& comp = reg.get<socket_component>(holder);
    auto* slot = find_socket(&comp, comp.sockets, socket_name);
    if (slot == nullptr) {
        return;
    }
    for (const socket_attachment& held : slot->attached) {
        world_->system<hierarchy_system>().remove_parent(held.item);
    }
    slot->attached.clear();
}

auto socket_system::detach(
    entity holder, const std::string& socket_name, entity child
) -> void {
    auto& reg = world_->registry();
    if (!reg.has<socket_component>(holder)) {
        return;
    }
    auto& comp = reg.get<socket_component>(holder);
    auto* slot = find_socket(&comp, comp.sockets, socket_name);
    if (slot == nullptr || !slot->holds(child)) {
        return;
    }
    std::erase_if(slot->attached, [&](const socket_attachment& held) {
        return held.item == child;
    });
    world_->system<hierarchy_system>().remove_parent(child);
}

auto socket_system::move_socket(
    entity holder, const std::string& socket_name, const socket_placement& to
) -> void {
    auto& reg = world_->registry();
    if (!reg.has<socket_component>(holder)) {
        return;
    }
    auto& comp = reg.get<socket_component>(holder);
    auto* slot = find_socket(&comp, comp.sockets, socket_name);
    if (slot == nullptr) {
        return;
    }
    slot->position = to.position;
    slot->rotation = to.rotation;
    slot->scale    = to.scale;
    for (const socket_attachment& held : slot->attached) {
        settle(*world_, *slot, held);
    }
}

auto socket_system::add_socket(
    entity holder,
    const std::string& name,
    const vec3f& position,
    const quat& rotation,
    const vec3f& scale
) -> void {
    auto& reg = world_->registry();
    if (!reg.has<socket_component>(holder)) {
        return;
    }
    auto& comp = reg.get<socket_component>(holder);
    comp.sockets.push_back(socket_point{name, position, rotation, scale, {}});
}

auto socket_system::remove_socket(
    entity holder, const std::string& name
) -> void {
    auto& reg = world_->registry();
    if (!reg.has<socket_component>(holder)) {
        return;
    }
    auto& comp = reg.get<socket_component>(holder);
    auto it    = std::ranges::find_if(comp.sockets, [&](const socket_point& sp) -> auto {
        return sp.name == name;
    });
    if (it == comp.sockets.end()) {
        return;
    }
    for (const socket_attachment& held : it->attached) {
        world_->system<hierarchy_system>().remove_parent(held.item);
    }
    comp.sockets.erase(it);
}

}  // namespace vw::ecs
