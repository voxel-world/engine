module vw.game;

import std;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;

namespace vw::game {

namespace {

struct worn_place final {
    std::string_view socket;
    ecs::entity part;
};

auto places_of(const humanoid_rig_component& body, item_slot slot) -> std::array<worn_place, 2> {
    switch (slot) {
        case item_slot::head: return {{{"head", body.get_head()}, {}}};
        case item_slot::body: return {{{"body", body.get_body()}, {}}};
        case item_slot::hands:
            return {{{"hand_right", body.get_hand_right()}, {"hand_left", body.get_hand_left()}}};
        case item_slot::feet:
            return {{{"foot_right", body.get_foot_right()}, {"foot_left", body.get_foot_left()}}};
        case item_slot::back: return {{{"body", body.get_body()}, {}}};
        case item_slot::weapon:
        case item_slot::offhand:
        case item_slot::none: break;
    }
    return {};
}

auto first_free(std::span<std::optional<item>> bag) -> std::optional<std::size_t> {
    const auto found = std::ranges::find_if(bag, [](const std::optional<item>& one) { return !one.has_value(); });
    if (found == bag.end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(found - bag.begin());
}

}  // namespace

outfit_system::outfit_system(
    ecs::world& w
)
    : world_{&w} {}

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
auto outfit_system::update(float32) -> void {
    constexpr auto& keys = outfit_component::pocket_actions;
    pressed_.clear();
    world_->for_each<outfit_component, control_component>(
        [&](ecs::entity fighter, const outfit_component&, const control_component& input) {
            if (world_->has<surface_placement_component>(fighter)) {
                return;
            }
            for (std::size_t pocket = 0; pocket < keys.size(); ++pocket) {
                if (input.frame.was_pressed(keys[pocket])) {
                    pressed_.push_back({.fighter = fighter, .pocket = pocket});
                }
            }
        }
    );
    for (const pocket_press& press : pressed_) {
        static_cast<void>(use_pocket(press.fighter, press.pocket));
    }
}

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
auto outfit_system::grant(
    ecs::entity fighter
) -> void {
    world_->modify(fighter).with<inventory_component>().with<outfit_component>();
    world_->registry().get<inventory_component>(fighter).open_count = slots_with_(std::nullopt);
    refresh(fighter);
}

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
auto outfit_system::slots_with_(
    const std::optional<item>& pack
) const -> std::size_t {
    const std::size_t added = pack ? items_().kind(pack->kind).wear.capacity : 0;
    return std::min<std::size_t>(
        world_->resource<character_rules>().bag_slots + added, inventory_component::most_slots
    );
}

auto outfit_system::shrink_(
    inventory_component& bag, std::size_t open
) -> void {
    for (std::size_t index = open; index < bag.open_count; ++index) {
        if (!bag.bag[index]) {
            continue;
        }
        if (const auto free = first_free({bag.bag.data(), open})) {
            bag.bag[*free] = bag.bag[index];
        }
        bag.bag[index].reset();
    }
    bag.open_count = open;
}

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
auto outfit_system::give(
    ecs::entity fighter, const item& given, std::optional<std::size_t> into
) -> uint32 {
    uint32 pocketed = 0;
    if (auto* outfit = world_->registry().try_get<outfit_component>(fighter); outfit != nullptr && !into) {
        pocketed = top_up_pockets_(*outfit, given);
    }
    if (pocketed == given.count) {
        refresh(fighter);
        return pocketed;
    }
    item rest           = given;
    rest.count          = given.count - pocketed;
    const uint32 bagged = give_to_bag_(fighter, rest, into);
    if (pocketed > 0 && bagged == 0) {
        refresh(fighter);
    }
    return pocketed + bagged;
}

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
auto outfit_system::top_up_pockets_(
    outfit_component& outfit, const item& given
) const -> uint32 {
    const uint32 limit = items_().kind(given.kind).stack.pocket;
    uint32 left        = given.count;
    for (std::size_t index = 0; index < outfit.open_pockets && left > 0; ++index) {
        auto& pocket = outfit.pockets[index];
        if (pocket && pocket->kind == given.kind && pocket->count < limit) {
            const uint32 moved = std::min(limit - pocket->count, left);
            pocket->count += moved;
            left -= moved;
        }
    }
    return given.count - left;
}

auto outfit_system::give_to_bag_(
    ecs::entity fighter, const item& given, std::optional<std::size_t> into
) -> uint32 {
    auto* bag = world_->registry().try_get<inventory_component>(fighter);
    if (bag == nullptr) {
        return 0;
    }
    const uint32 limit = std::max(items_().kind(given.kind).stack.bag, 1U);
    uint32 left        = given.count;
    if (into && *into < bag->open_count) {
        auto& chosen = bag->bag[*into];
        if (!chosen) {
            item put  = given;
            put.count = std::min(left, limit);
            chosen    = put;
            left -= put.count;
        } else if (limit > 1 && chosen->kind == given.kind && chosen->count < limit) {
            const uint32 moved = std::min(limit - chosen->count, left);
            chosen->count += moved;
            left -= moved;
        }
    }
    if (limit > 1) {
        for (auto& one : bag->slots_()) {
            if (left > 0 && one && one->kind == given.kind && one->count < limit) {
                const uint32 moved = std::min(limit - one->count, left);
                one->count += moved;
                left -= moved;
            }
        }
    }
    while (left > 0) {
        const auto free = first_free(bag->slots_());
        if (!free) {
            break;
        }
        item put         = given;
        put.count        = std::min(left, limit);
        bag->bag[*free] = put;
        left -= put.count;
    }
    const uint32 taken = given.count - left;
    if (taken > 0) {
        refresh(fighter);
    }
    return taken;
}

auto outfit_system::room_for(
    ecs::entity fighter, const item& given
) const -> uint32 {
    const auto* bag = world_->try_get<inventory_component>(fighter);
    if (bag == nullptr) {
        return 0;
    }
    const uint32 limit = std::max(items_().kind(given.kind).stack.bag, 1U);
    uint32 room        = 0;
    if (const auto* outfit = world_->try_get<outfit_component>(fighter)) {
        const uint32 pocket_limit = items_().kind(given.kind).stack.pocket;
        for (std::size_t index = 0; index < outfit->open_pockets; ++index) {
            const auto& pocket = outfit->pockets[index];
            if (pocket && pocket->kind == given.kind && pocket->count < pocket_limit) {
                room += pocket_limit - pocket->count;
            }
        }
    }
    for (const auto& one : bag->get_bag()) {
        if (!one) {
            room += limit;
        } else if (limit > 1 && one->kind == given.kind && one->count < limit) {
            room += limit - one->count;
        }
    }
    return std::min(room, given.count);
}

auto outfit_system::count_of(
    ecs::entity fighter, uint32 kind
) const -> uint32 {
    const auto* bag = world_->try_get<inventory_component>(fighter);
    if (bag == nullptr) {
        return 0;
    }
    uint32 total = 0;
    for (const auto& one : bag->get_bag()) {
        total += one && one->kind == kind ? one->count : 0;
    }
    return total;
}

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
auto outfit_system::spend(
    ecs::entity fighter, uint32 kind, uint32 count
) -> bool {
    auto* bag = world_->registry().try_get<inventory_component>(fighter);
    if (bag == nullptr || count_of(fighter, kind) < count) {
        return false;
    }
    while (count > 0) {
        std::optional<item>* smallest = nullptr;
        for (auto& one : bag->slots_()) {
            if (one && one->kind == kind && (smallest == nullptr || one->count < (*smallest)->count)) {
                smallest = &one;
            }
        }
        const uint32 taken = std::min((*smallest)->count, count);
        (*smallest)->count -= taken;
        count -= taken;
        if ((*smallest)->count == 0) {
            smallest->reset();
        }
    }
    refresh(fighter);
    return true;
}

auto outfit_system::discard(
    ecs::entity fighter, std::size_t bag_index
) -> std::optional<item> {
    auto* bag = world_->registry().try_get<inventory_component>(fighter);
    if (bag == nullptr || bag_index >= bag->open_count) {
        return std::nullopt;
    }
    const std::optional<item> gone = bag->bag[bag_index];
    bag->bag[bag_index].reset();
    refresh(fighter);
    return gone;
}

auto outfit_system::discard(
    ecs::entity fighter, item_slot slot
) -> std::expected<item, wear_refusal> {
    auto* bag    = world_->registry().try_get<inventory_component>(fighter);
    auto* outfit = world_->registry().try_get<outfit_component>(fighter);
    if (bag == nullptr || outfit == nullptr) {
        return std::unexpected{wear_refusal::not_a_wearer};
    }
    auto& worn = outfit->worn[std::to_underlying(slot)];
    if (!worn) {
        return std::unexpected{wear_refusal::nothing_there};
    }
    if (slot == item_slot::back) {
        const std::size_t bare    = slots_with_(std::nullopt);
        const std::size_t carried = bag->open_count - bag->free_slots();
        if (carried > bare) {
            return std::unexpected{wear_refusal::no_room};
        }
        shrink_(*bag, bare);
    }
    const item gone = *worn;
    worn.reset();
    refresh(fighter);
    return gone;
}

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
auto outfit_system::spill(
    ecs::entity fighter
) -> std::vector<item> {
    std::vector<item> gone;
    auto* bag    = world_->registry().try_get<inventory_component>(fighter);
    auto* outfit = world_->registry().try_get<outfit_component>(fighter);
    if (bag == nullptr || outfit == nullptr) {
        return gone;
    }
    const auto take = [&](std::optional<item>& one) {
        if (one) {
            gone.push_back(*one);
            one.reset();
        }
    };
    std::ranges::for_each(bag->bag, take);
    std::ranges::for_each(outfit->worn, take);
    std::ranges::for_each(outfit->pockets, take);
    bag->open_count = slots_with_(std::nullopt);
    refresh(fighter);
    return gone;
}

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
auto outfit_system::open_pockets(
    ecs::entity fighter, std::size_t count
) -> void {
    auto* outfit = world_->registry().try_get<outfit_component>(fighter);
    if (outfit == nullptr) {
        return;
    }
    outfit->open_pockets = std::clamp<std::size_t>(count, 1, outfit_component::pocket_count);
    for (std::size_t index = outfit->open_pockets; index < outfit_component::pocket_count; ++index) {
        auto& pocket = outfit->pockets[index];
        if (!pocket) {
            continue;
        }
        pocket->count -= give_to_bag_(fighter, *pocket, std::nullopt);
        if (pocket->count == 0) {
            pocket.reset();
        }
    }
    refresh(fighter);
}

auto outfit_system::stow(
    ecs::entity fighter, std::size_t bag_index, std::size_t pocket
) -> outcome {
    auto* bag    = world_->registry().try_get<inventory_component>(fighter);
    auto* outfit = world_->registry().try_get<outfit_component>(fighter);
    if (bag == nullptr || outfit == nullptr) {
        return std::unexpected{wear_refusal::not_a_wearer};
    }
    if (pocket >= outfit->open_pockets) {
        return std::unexpected{wear_refusal::locked};
    }
    if (bag_index >= bag->open_count || !bag->bag[bag_index]) {
        return std::unexpected{wear_refusal::nothing_there};
    }
    auto& source       = bag->bag[bag_index];
    auto& target       = outfit->pockets[pocket];
    const uint32 limit = items_().kind(source->kind).stack.pocket;
    if (limit == 0) {
        return std::unexpected{wear_refusal::not_pocketable};
    }
    if (!target || target->kind == source->kind) {
        const uint32 held  = target ? std::min(target->count, limit) : 0;
        const uint32 moved = std::min(limit - held, source->count);
        if (moved == 0) {
            return std::unexpected{wear_refusal::no_room};
        }
        if (!target) {
            target        = *source;
            target->count = 0;
        }
        target->count += moved;
        source->count -= moved;
        if (source->count == 0) {
            source.reset();
        }
    } else if (source->count <= limit) {
        std::swap(source, target);
    } else {
        return std::unexpected{wear_refusal::no_room};
    }
    refresh(fighter);
    return {};
}

auto outfit_system::unstow(
    ecs::entity fighter, std::size_t pocket, std::optional<std::size_t> into
) -> outcome {
    auto* outfit = world_->registry().try_get<outfit_component>(fighter);
    if (outfit == nullptr) {
        return std::unexpected{wear_refusal::not_a_wearer};
    }
    if (pocket >= outfit->open_pockets) {
        return std::unexpected{wear_refusal::locked};
    }
    auto& held = outfit->pockets[pocket];
    if (!held) {
        return std::unexpected{wear_refusal::nothing_there};
    }
    const uint32 moved = give_to_bag_(fighter, *held, into);
    if (moved == 0) {
        return std::unexpected{wear_refusal::no_room};
    }
    held->count -= moved;
    if (held->count == 0) {
        held.reset();
    }
    refresh(fighter);
    return {};
}

auto outfit_system::shift_pocket(
    ecs::entity fighter, std::size_t from, std::size_t to
) -> outcome {
    auto* outfit = world_->registry().try_get<outfit_component>(fighter);
    if (outfit == nullptr) {
        return std::unexpected{wear_refusal::not_a_wearer};
    }
    if (from >= outfit->open_pockets || to >= outfit->open_pockets) {
        return std::unexpected{wear_refusal::locked};
    }
    auto& source = outfit->pockets[from];
    auto& target = outfit->pockets[to];
    if (from == to || !source) {
        return {};
    }
    const uint32 limit = items_().kind(source->kind).stack.pocket;
    if (target && target->kind == source->kind && target->count < limit) {
        const uint32 moved = std::min(limit - target->count, source->count);
        target->count += moved;
        source->count -= moved;
        if (source->count == 0) {
            source.reset();
        }
    } else {
        std::swap(source, target);
    }
    return {};
}

auto outfit_system::discard_pocket(
    ecs::entity fighter, std::size_t pocket
) -> std::optional<item> {
    auto* outfit = world_->registry().try_get<outfit_component>(fighter);
    if (outfit == nullptr || pocket >= outfit->open_pockets) {
        return std::nullopt;
    }
    const std::optional<item> gone = std::exchange(outfit->pockets[pocket], std::nullopt);
    refresh(fighter);
    return gone;
}

auto outfit_system::use_pocket(
    ecs::entity fighter, std::size_t pocket
) -> std::expected<void, pocket_refusal> {
    auto* outfit = world_->registry().try_get<outfit_component>(fighter);
    if (outfit == nullptr) {
        return std::unexpected{pocket_refusal::cannot_act};
    }
    if (pocket >= outfit->open_pockets) {
        return std::unexpected{pocket_refusal::locked};
    }
    auto& held = outfit->pockets[pocket];
    if (!held) {
        return std::unexpected{pocket_refusal::empty};
    }
    const auto* body  = world_->try_get<body_status_component>(fighter);
    const auto* vigor = world_->try_get<health_component>(fighter);
    if (vigor == nullptr || vigor->is_spent() || (body != nullptr && body->dead)) {
        return std::unexpected{pocket_refusal::cannot_act};
    }
    const item_template& kind = items_().kind(held->kind);
    if (kind.use.effect == item_use::heal) {
        if (vigor->health >= vigor->max_health) {
            return std::unexpected{pocket_refusal::full_health};
        }
        const auto amount = static_cast<int32>(std::lround(kind.use.amount));
        static_cast<void>(world_->system<combat_system>().heal(fighter, std::max(amount, 1)));
    }
    if (--held->count == 0) {
        held.reset();
    }
    refresh(fighter);
    return {};
}

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
auto outfit_system::shift(
    ecs::entity fighter, std::size_t from, std::size_t to
) -> bool {
    auto* bag = world_->registry().try_get<inventory_component>(fighter);
    if (bag == nullptr || from >= bag->open_count || to >= bag->open_count || from == to || !bag->bag[from]) {
        return false;
    }
    auto& source = bag->bag[from];
    auto& target = bag->bag[to];
    const uint32 limit = std::max(items_().kind(source->kind).stack.bag, 1U);
    if (target && limit > 1 && target->kind == source->kind && target->count < limit) {
        const uint32 moved = std::min(limit - target->count, source->count);
        target->count += moved;
        source->count -= moved;
        if (source->count == 0) {
            source.reset();
        }
    } else {
        std::swap(source, target);
    }
    refresh(fighter);
    return true;
}

auto outfit_system::wear(
    ecs::entity fighter, std::size_t bag_index
) -> outcome {
    auto* bag    = world_->registry().try_get<inventory_component>(fighter);
    auto* outfit = world_->registry().try_get<outfit_component>(fighter);
    if (bag == nullptr || outfit == nullptr) {
        return std::unexpected{wear_refusal::not_a_wearer};
    }
    if (bag_index >= bag->open_count || !bag->bag[bag_index]) {
        return std::unexpected{wear_refusal::nothing_there};
    }

    const item taken          = *bag->bag[bag_index];
    const item_template& kind = items_().kind(taken.kind);
    if (!kind.is_worn()) {
        return std::unexpected{wear_refusal::not_worn};
    }
    const auto* own           = world_->try_get<class_component>(fighter);
    const auto cls            = own != nullptr ? own->kind : class_kind::none;
    if (!gear_of_(cls).allows(kind)) {
        return std::unexpected{wear_refusal::not_for_class};
    }

    auto& worn    = outfit->worn;
    const auto at = [](item_slot slot) { return std::to_underlying(slot); };

    std::optional<item_slot> also_off;
    if (kind.wear.slot == item_slot::weapon && kind.wear.two_handed && worn[at(item_slot::offhand)]) {
        also_off = item_slot::offhand;
    }
    const auto& main = worn[at(item_slot::weapon)];
    if (kind.wear.slot == item_slot::offhand && main && items_().kind(main->kind).wear.two_handed) {
        also_off = item_slot::weapon;
    }
    if (also_off && bag->free_slots() == 0) {
        return std::unexpected{wear_refusal::no_room};
    }
    if (kind.wear.slot == item_slot::back) {
        const std::size_t carried = bag->open_count - bag->free_slots();
        const std::size_t kept    = carried - 1 + (worn[at(item_slot::back)] ? 1 : 0);
        if (kept > slots_with_(taken)) {
            return std::unexpected{wear_refusal::no_room};
        }
    }

    bag->bag[bag_index] = worn[at(kind.wear.slot)];
    worn[at(kind.wear.slot)]  = taken;
    if (kind.wear.slot == item_slot::back) {
        const std::size_t open = slots_with_(taken);
        if (open < bag->open_count) {
            shrink_(*bag, open);
        }
        bag->open_count = open;
    }
    if (also_off) {
        bag->bag[*first_free(bag->slots_())] = worn[at(*also_off)];
        worn[at(*also_off)].reset();
    }
    refresh(fighter);
    return {};
}

auto outfit_system::take_off(
    ecs::entity fighter, item_slot slot, std::optional<std::size_t> into
) -> outcome {
    auto* bag    = world_->registry().try_get<inventory_component>(fighter);
    auto* outfit = world_->registry().try_get<outfit_component>(fighter);
    if (bag == nullptr || outfit == nullptr) {
        return std::unexpected{wear_refusal::not_a_wearer};
    }
    auto& worn = outfit->worn[std::to_underlying(slot)];
    if (!worn) {
        return std::unexpected{wear_refusal::nothing_there};
    }
    if (into && *into < bag->open_count && bag->bag[*into]) {
        const item_template& there = items_().kind(bag->bag[*into]->kind);
        if (there.is_worn() && there.wear.slot == slot) {
            return wear(fighter, *into);
        }
    }
    if (slot == item_slot::back) {
        const std::size_t bare    = slots_with_(std::nullopt);
        const std::size_t carried = bag->open_count - bag->free_slots();
        if (carried + 1 > bare) {
            return std::unexpected{wear_refusal::no_room};
        }
        shrink_(*bag, bare);
    }
    const auto free = into && *into < bag->open_count && !bag->bag[*into] ? std::optional{*into}
                                                                           : first_free(bag->slots_());
    if (!free) {
        return std::unexpected{wear_refusal::no_room};
    }
    bag->bag[*free] = worn;
    worn.reset();
    refresh(fighter);
    return {};
}

auto outfit_system::gear_of_(
    class_kind cls
) const -> const class_gear& {
    return world_->system<fighter_system>().classes().get(cls).gear;
}

auto outfit_system::items_() const -> const item_catalog& {
    return world_->resource<item_catalog>();
}

auto outfit_system::start_as(
    ecs::entity fighter, class_kind cls
) -> void {
    auto* bag    = world_->registry().try_get<inventory_component>(fighter);
    auto* outfit = world_->registry().try_get<outfit_component>(fighter);
    if (bag == nullptr || outfit == nullptr) {
        return;
    }
    const class_gear& gear = gear_of_(cls);

    for (auto& worn : outfit->worn) {
        if (worn && !gear.allows(items_().kind(worn->kind))) {
            if (const auto free = first_free(bag->slots_())) {
                bag->bag[*free] = worn;
            }
            worn.reset();
        }
    }
    for (const std::string& id : gear.kit) {
        const auto found = items_().find(id);
        if (!found) {
            continue;
        }
        const uint32 kind_index   = *found;
        const item_template& kind = items_().kind(kind_index);
        if (!kind.is_worn()) {
            const uint32 full = std::max(kind.stack.bag, 1U);
            const uint32 held = count_of(fighter, kind_index);
            if (held < full) {
                item stack  = items_().plain(kind_index);
                stack.count = full - held;
                static_cast<void>(give_to_bag_(fighter, stack, std::nullopt));
            }
            continue;
        }
        auto& worn = outfit->worn[std::to_underlying(kind.wear.slot)];
        if (!worn) {
            worn = items_().plain(kind_index);
        }
    }
    refresh(fighter);
}

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
auto outfit_system::dress_as(
    ecs::entity fighter, class_kind cls
) -> void {
    auto* bag    = world_->registry().try_get<inventory_component>(fighter);
    auto* outfit = world_->registry().try_get<outfit_component>(fighter);
    if (bag == nullptr || outfit == nullptr) {
        return;
    }
    bag->bag.fill(std::nullopt);
    outfit->worn.fill(std::nullopt);
    outfit->pockets.fill(std::nullopt);
    bag->open_count = slots_with_(std::nullopt);
    start_as(fighter, cls);

    const class_gear& gear = gear_of_(cls);
    const auto& lines      = items_().rules().line_attributes;
    for (std::size_t index = 0; index < items_().kinds().size(); ++index) {
        const item_template& kind = items_().kinds()[index];
        const attribute_kind line = lines[std::to_underlying(kind.wear.line)];
        const bool foreign_line   = kind.wear.line != armor_line::none &&
            gear.attribute != attribute_kind::none && line != gear.attribute;
        if (!gear.allows(kind) || foreign_line) {
            continue;
        }
        auto& worn = outfit->worn[std::to_underlying(kind.wear.slot)];
        if (!worn || (!std::ranges::contains(gear.kit, items_().kind(worn->kind).id) &&
                      items_().kind(worn->kind).stats.tier > kind.stats.tier)) {
            worn = items_().plain(static_cast<uint32>(index));
        }
    }
    bag->open_count = slots_with_(outfit->worn[std::to_underlying(item_slot::back)]);

    const auto drink = std::ranges::find_if(items_().kinds(), [](const item_template& kind) {
        return kind.stack.pocket > 0 && kind.use.effect != item_use::none;
    });
    if (drink != items_().kinds().end() && outfit->open_pockets > 0) {
        item filled  = items_().plain(static_cast<uint32>(std::distance(items_().kinds().begin(), drink)));
        filled.count = drink->stack.pocket;
        outfit->pockets[0] = filled;
    }
    refresh(fighter);
}

auto outfit_system::show_(
    ecs::entity fighter, outfit_component& outfit
) -> void {
    const auto* body = world_->try_get<humanoid_rig_component>(fighter);
    if (body == nullptr) {
        return;
    }
    auto& equipment = world_->system<equipment_system>();
    for (std::size_t index = 0; index < item_slot_count; ++index) {
        const auto slot   = static_cast<item_slot>(index);
        const auto places = places_of(*body, slot);
        const std::optional<uint32> wanted =
            outfit.worn[index] ? std::optional<uint32>{outfit.worn[index]->kind} : std::nullopt;
        if (outfit.shown_kinds[index] == wanted) {
            continue;
        }
        outfit.shown_kinds[index] = wanted;
        for (std::size_t side = 0; side < places.size(); ++side) {
            ecs::entity& shown = outfit.shown[index][side];
            if (shown.is_valid()) {
                equipment.detach(places[side].part, places[side].socket, shown);
                shown = ecs::invalid_entity;
            }
            const auto& worn = outfit.worn[index];
            if (!worn || !places[side].part.is_valid()) {
                continue;
            }
            const auto& prefabs = items_().kind(worn->kind).looks.prefabs;
            if (prefabs.empty()) {
                continue;
            }
            shown = equipment.attach(places[side].part, places[side].socket, prefabs[std::min(side, prefabs.size() - 1)]);
        }
    }
}

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
auto outfit_system::refresh(
    ecs::entity fighter
) -> void {
    auto* outfit = world_->registry().try_get<outfit_component>(fighter);
    if (outfit == nullptr) {
        return;
    }
    const character_rules& rules = world_->resource<character_rules>();
    const auto worn = [&](item_slot slot) -> const std::optional<item>& {
        return outfit->worn[std::to_underlying(slot)];
    };
    const auto* own        = world_->try_get<class_component>(fighter);
    const class_gear& gear = gear_of_(own != nullptr ? own->kind : class_kind::none);

    show_(fighter, *outfit);

    held_kit kit;
    if (const auto& weapon = worn(item_slot::weapon)) {
        kit.weapon = items_().kind(weapon->kind).wear.holds;
    }
    if (const auto& offhand = worn(item_slot::offhand)) {
        kit.offhand          = items_().kind(offhand->kind).wear.holds;
        kit.block_threshold  = offhand->block_threshold;
        kit.block_durability = offhand->block_durability;
    }
    if (outfit->held != kit) {
        outfit->held = kit;
        world_->system<fighter_system>().hold(fighter, kit);
    }

    float32 armor    = 0.0f;
    float32 vitality = rules.body_vitality;
    float32 main     = 0.0f;
    float32 crit     = rules.base_crit;
    float32 load     = 0.0f;
    float32 plates   = 0.0f;
    for (const auto& one : outfit->worn) {
        if (!one) {
            continue;
        }
        const item_template& kind = items_().kind(one->kind);
        armor += one->armor;
        vitality += kind.stats.vitality + static_cast<float32>(one->vitality_bonus);
        if (gear.attribute == attribute_kind::none || one->attribute == gear.attribute) {
            main += static_cast<float32>(one->main_attribute);
        }
        crit += one->crit_chance;
        load += kind.stats.weight * static_cast<float32>(one->count);
        plates += kind.wear.line != armor_line::none ? kind.stats.weight : 0.0f;
    }
    if (const auto* bag = world_->try_get<inventory_component>(fighter)) {
        for (const auto& one : bag->get_bag()) {
            load += one ? items_().kind(one->kind).stats.weight * static_cast<float32>(one->count) : 0.0f;
        }
    }
    for (const auto& one : outfit->pockets) {
        load += one ? items_().kind(one->kind).stats.weight * static_cast<float32>(one->count) : 0.0f;
    }

    if (auto* stats = world_->try_edit<combat_stats_component>(fighter)) {
        const auto& weapon    = worn(item_slot::weapon);
        stats->weapon_damage  = weapon ? weapon->damage : 0.0f;
        stats->main_attribute = main;
        stats->armor          = armor;
        stats->crit_chance    = std::min(crit, rules.crit_cap);
        stats->tier           = weapon ? items_().kind(weapon->kind).stats.tier : 1;
    }
    world_->system<combat_system>().resize(
        fighter, static_cast<int32>(std::lround(health_of(rules, vitality)))
    );

    const float32 capacity = gear.carry_capacity > 0.0f ? gear.carry_capacity
                                                        : rules.carry_capacity;
    const float32 share    = capacity > 0.0f ? load / capacity : 0.0f;
    outfit->load       = load;
    // см. docs/architecture/physics.md#физика
    if (const auto* fighter_data = world_->try_get<fighter_component>(fighter)) {
        world_->edit<ecs::rigid_body_component>(fighter).mass = fighter_data->mass + load;
    }
    outfit->capacity   = capacity;
    outfit->vitality   = vitality;
    outfit->pace       = share > 1.0f ? rules.overloaded_pace : (share > rules.loaded_from ? rules.loaded_pace : 1.0f);
    world_->system<body_drive_system>().burden(fighter, outfit->pace);

    const dodge_kind dodge = plates >= rules.dash_weight ? dodge_kind::dash : dodge_kind::roll;
    world_->system<dodge_system>().change(fighter, dodge);
    world_->system<stamina_system>().bar(fighter, share > 1.0f);
}

}  // namespace vw::game
