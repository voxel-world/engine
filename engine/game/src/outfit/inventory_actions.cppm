export module vw.game:outfit.inventory_actions;

import std;

import vw.core;
import vw.ecs;
import :items;
import :outfit;
import :drops;

// см. docs/architecture/ui.md#интерфейс-игры
export namespace vw::game {

struct inventory_cell final {
    enum class place : uint8 {
        none,
        worn,
        bag,
        chest,
        pocket,
    };

    place where       = place::none;
    std::size_t index = 0;
};

struct inventory_choice final {
    enum class kind : uint8 {
        none,
        wear,
        take_off,
        toggle_stats,
        take,
        store,
        move,
        throw_away,
    };

    kind what             = kind::none;
    std::size_t bag_index = 0;
    item_slot slot        = item_slot::head;
    inventory_cell from;
    inventory_cell to;
    std::size_t stats_first = 0;
};

inline constexpr std::size_t inventory_cell_count =
    item_slot_count + 1 + outfit_component::pocket_count + inventory_component::most_slots + chest_component::slots;

auto apply_inventory_choice(ecs::world& w, ecs::entity fighter, ecs::entity chest, const inventory_choice& chosen)
    -> outfit_system::outcome;

}  // namespace vw::game
