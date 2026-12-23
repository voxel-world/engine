module vw.game;

import std;
import vw.core;
import vw.world;

namespace vw::game {
namespace {

auto carries_anything(
    const inventory_component& bag, const outfit_component& outfit
) -> bool {
    const auto held = [](const std::optional<item>& one) { return one.has_value(); };
    if (std::ranges::any_of(bag.get_bag(), held)) {
        return true;
    }
    for (std::size_t slot = 0; slot < item_slot_count; ++slot) {
        if (outfit.get_worn(static_cast<item_slot>(slot))) {
            return true;
        }
    }
    for (std::size_t pocket = 0; pocket < outfit_component::pocket_count; ++pocket) {
        if (outfit.get_pocket(pocket)) {
            return true;
        }
    }
    return false;
}

auto arms_of(
    loadout kit
) -> item_kind {
    switch (kit) {
        case loadout::melee:
            return item_kind::sword;
        case loadout::bow:
            return item_kind::bow;
        case loadout::unarmed:
            break;
    }
    return item_kind::none;
}

}  // namespace

loot_drop_system::loot_drop_system(
    ecs::world& w, loot_catalog loot
)
    : world_{&w}, loot_{std::move(loot)} {}

auto loot_drop_system::update(
    float32
) -> void {
    for (const tick_death& death : world_->tick_events<tick_death>(death_cursor_)) {
        loot_slain_(death.fighter, death.slayer);
    }
    spill_fallen_();
}

auto loot_drop_system::loot_slain_(
    ecs::entity slain, ecs::entity slayer
) -> void {
    const auto* who    = world_->try_get<loot_identity_component>(slain);
    const auto* placed = world_->try_get<ecs::transform_component>(slain);
    if (who == nullptr || placed == nullptr || who->kind.empty()) {
        return;
    }
    const auto* kit   = world_->try_get<fighter_component>(slain);
    const auto* stats = world_->try_get<combat_stats_component>(slain);
    static_cast<void>(loot(
        placed->get_position() +
            vec3f{0.0f, world_->system<ground_item_system>().tuning().loot_height, 0.0f},
        {
            .origin = loot_origin::creature,
            .who    = who->kind,
            .arms   = kit != nullptr ? arms_of(kit->loadout) : item_kind::none,
            .rank   = who->rank,
            .tier   = stats != nullptr ? static_cast<uint32>(stats->tier) : 1U,
        },
        slayer
    ));
}

auto loot_drop_system::spill_fallen_() -> void {
    fallen_.clear();
    world_->for_each<body_status_component, inventory_component, outfit_component>(
        [&](ecs::entity fighter,
            const body_status_component& body,
            const inventory_component& bag,
            const outfit_component& outfit) {
            if (body.dead && carries_anything(bag, outfit)) {
                fallen_.push_back(fighter);
            }
        }
    );
    for (const ecs::entity fighter : fallen_) {
        const auto* placed = world_->try_get<ecs::transform_component>(fighter);
        if (placed == nullptr) {
            continue;
        }
        auto& ground   = world_->system<ground_item_system>();
        const vec3f at = placed->get_position() + vec3f{0.0f, ground.tuning().loot_height, 0.0f};
        const std::vector<item> things = world_->system<outfit_system>().spill(fighter);
        ground.scatter(at, things);
    }
}

auto loot_drop_system::roll(
    const loot_source& source, ecs::entity receiver
) -> std::span<const item> {
    return roll(source, receiver, world_->system<dice_system>().dice_for(dice_stream::loot));
}

auto loot_drop_system::roll(
    const loot_source& source, ecs::entity receiver, dice& with
) -> std::span<const item> {
    const auto* cls = receiver.is_valid() ? world_->try_get<class_component>(receiver) : nullptr;
    looted_.clear();
    loot_.roll(
        source,
        world_->resource<item_catalog>(),
        world_->system<fighter_system>().classes().get(
            cls != nullptr ? cls->kind : class_kind::none
        ),
        with,
        looted_
    );
    return looted_;
}

auto loot_drop_system::loot(
    const vec3f& at, const loot_source& source, ecs::entity receiver
) -> uint32 {
    const auto rolled = roll(source, receiver);
    world_->system<ground_item_system>().scatter(at, rolled);
    return static_cast<uint32>(rolled.size());
}

}  // namespace vw::game
