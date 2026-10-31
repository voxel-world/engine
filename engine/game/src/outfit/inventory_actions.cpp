module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

// см. docs/architecture/ui.md#интерфейс-игры
auto apply_inventory_choice(
    ecs::world& w, ecs::entity fighter, ecs::entity chest, const inventory_choice& chosen
) -> outfit_system::outcome {
    using place = inventory_cell::place;
    auto& outfit = w.system<outfit_system>();
    auto& chests = w.system<chest_system>();
    const inventory_cell& from = chosen.from;
    const inventory_cell& to   = chosen.to;
    const auto slot_of         = [](const inventory_cell& cell) { return static_cast<item_slot>(cell.index); };

    switch (chosen.what) {
        case inventory_choice::kind::wear: return outfit.wear(fighter, chosen.bag_index);
        case inventory_choice::kind::take_off: return outfit.take_off(fighter, chosen.slot);
        case inventory_choice::kind::take:
            if (chests.take(fighter, chest, chosen.from.index) == 0) {
                return std::unexpected{wear_refusal::no_room};
            }
            return {};
        case inventory_choice::kind::store:
            if (chests.store(fighter, chosen.from.index, chest) == 0) {
                return std::unexpected{wear_refusal::no_room};
            }
            return {};
        case inventory_choice::kind::throw_away: {
            std::optional<item> gone;
            if (from.where == place::bag) {
                gone = outfit.discard(fighter, from.index);
            } else if (from.where == place::worn) {
                auto stripped = outfit.discard(fighter, slot_of(from));
                if (!stripped) {
                    return std::unexpected{stripped.error()};
                }
                gone = *stripped;
            } else if (from.where == place::chest) {
                gone = chests.take_out(chest, from.index);
            } else if (from.where == place::pocket) {
                gone = outfit.discard_pocket(fighter, from.index);
            }
            if (gone) {
                static_cast<void>(w.system<ground_item_system>().toss(fighter, *gone));
            }
            return {};
        }
        case inventory_choice::kind::move: break;
        case inventory_choice::kind::none:
        case inventory_choice::kind::toggle_stats: return {};
    }

    if (from.where == place::bag && to.where == place::bag) {
        static_cast<void>(outfit.shift(fighter, from.index, to.index));
    } else if (from.where == place::bag && to.where == place::worn) {
        const auto* bag   = w.try_get<inventory_component>(fighter);
        const auto& there = bag != nullptr && from.index < bag->get_bag().size() ? bag->get_bag()[from.index]
                                                                                : std::optional<item>{};
        if (!there || w.resource<item_catalog>().kind(there->kind).wear.slot != slot_of(to)) {
            return std::unexpected{wear_refusal::not_worn};
        }
        return outfit.wear(fighter, from.index);
    } else if (from.where == place::worn && to.where == place::bag) {
        return outfit.take_off(fighter, slot_of(from), to.index);
    } else if (from.where == place::bag && to.where == place::chest) {
        if (chests.store(fighter, from.index, chest, to.index) == 0) {
            return std::unexpected{wear_refusal::no_room};
        }
    } else if (from.where == place::worn && to.where == place::chest) {
        if (chests.store(fighter, slot_of(from), chest, to.index) == 0) {
            return std::unexpected{wear_refusal::no_room};
        }
    } else if (from.where == place::chest && to.where == place::bag) {
        if (chests.take(fighter, chest, from.index, to.index) == 0) {
            return std::unexpected{wear_refusal::no_room};
        }
    } else if (from.where == place::chest && to.where == place::worn) {
        if (chests.take(fighter, chest, from.index) == 0) {
            return std::unexpected{wear_refusal::no_room};
        }
    } else if (from.where == place::chest && to.where == place::chest) {
        static_cast<void>(chests.shift(chest, from.index, to.index));
    } else if (from.where == place::bag && to.where == place::pocket) {
        return outfit.stow(fighter, from.index, to.index);
    } else if (from.where == place::pocket && to.where == place::bag) {
        return outfit.unstow(fighter, from.index, to.index);
    } else if (from.where == place::pocket && to.where == place::pocket) {
        return outfit.shift_pocket(fighter, from.index, to.index);
    } else if (from.where == place::worn && to.where == place::pocket) {
        return std::unexpected{wear_refusal::not_pocketable};
    } else if (from.where == place::pocket && to.where == place::worn) {
        return std::unexpected{wear_refusal::not_worn};
    }
    return {};
}

}  // namespace vw::game
