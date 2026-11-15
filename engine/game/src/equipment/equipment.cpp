module vw.game;

import std;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::game {
namespace {

struct item_place final {
    std::string_view prefab;
    std::string_view socket;
    hand_side hand;
};

auto place_of(
    item_kind kind
) -> std::optional<item_place> {
    switch (kind) {
        case item_kind::sword:
            return item_place{"p_sword", "hand_right", hand_side::right};
        case item_kind::shield:
            return item_place{"p_shield", "hand_left", hand_side::left};
        case item_kind::bow:
            return item_place{"p_bow", "hand_left", hand_side::left};
        case item_kind::none:
            break;
    }
    return std::nullopt;
}

auto hand_of(
    const humanoid_rig_component& body, hand_side hand
) -> ecs::entity {
    return hand == hand_side::right ? body.get_hand_right() : body.get_hand_left();
}

}  // namespace

equipment_system::equipment_system(
    ecs::world& w, ::vw::content::asset_storage& assets
)
    : world_{&w}, assets_{&assets} {}

auto equipment_system::update(
    float32
) -> void {}

auto held_prefab(
    item_kind kind
) -> std::string_view {
    const auto place = place_of(kind);
    return place ? place->prefab : std::string_view{};
}

auto equipment_system::attach(
    ecs::entity part, std::string_view socket, std::string_view prefab
) const -> ecs::entity {
    const auto item =
        world_->create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .get_entity();

    ecs::apply_node(
        *world_, item, assets_->get_entity(prefab, item_model_node), assets_->library()
    );
    world_->system<ecs::socket_system>().attach(part, std::string{socket}, item);
    world_->edit<ecs::spatial_component>(item).layer = ecs::spatial_layer::character;
    return item;
}

auto equipment_system::detach(
    ecs::entity part, std::string_view socket, ecs::entity item
) const -> void {
    if (!item.is_valid()) {
        return;
    }
    if (part.is_valid()) {
        world_->system<ecs::socket_system>().detach(part, std::string{socket}, item);
    }
    world_->destroy(item);
}

auto equipment_system::hold(
    ecs::entity fighter, item_kind kind
) -> bool {
    const auto place = place_of(kind);
    const auto* body = world_->try_get<humanoid_rig_component>(fighter);
    if (!place || body == nullptr) {
        return false;
    }
    const auto hand = hand_of(*body, place->hand);
    if (!hand.is_valid()) {
        return false;
    }
    if (!world_->has<equipment_component>(fighter)) {
        world_->modify(fighter).with<equipment_component>();
    }

    const std::size_t slot = std::to_underlying(place->hand);
    const auto held_kind   = world_->get<equipment_component>(fighter).kinds[slot];
    const auto held        = world_->get<equipment_component>(fighter).items[slot];
    if (const auto was = place_of(held_kind)) {
        detach(hand, was->socket, held);
    }

    const auto item = attach(hand, place->socket, place->prefab);

    auto& equipped       = world_->registry().get<equipment_component>(fighter);
    equipped.items[slot] = item;
    equipped.kinds[slot] = kind;
    return true;
}

auto equipment_system::put_away(
    ecs::entity fighter
) -> void {
    auto* equipped   = world_->registry().try_get<equipment_component>(fighter);
    const auto* body = world_->try_get<humanoid_rig_component>(fighter);
    if (equipped == nullptr || body == nullptr) {
        return;
    }

    for (const hand_side hand : {hand_side::right, hand_side::left}) {
        const std::size_t slot = std::to_underlying(hand);
        if (const auto was = place_of(equipped->kinds[slot])) {
            detach(hand_of(*body, hand), was->socket, equipped->items[slot]);
        }
        equipped->items[slot] = ecs::invalid_entity;
        equipped->kinds[slot] = item_kind::none;
    }
}

}  // namespace vw::game
