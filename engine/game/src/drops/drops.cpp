module vw.game;

import std;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;

namespace vw::game {
namespace {

auto carries_anything(const inventory_component& bag, const outfit_component& outfit) -> bool {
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

auto arms_of(loadout kit) -> item_kind {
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

drop_system::drop_system(
    ecs::world& w, asset::asset_storage& assets, loot_catalog loot
)
    : world_{&w}, assets_{&assets}, loot_{std::move(loot)} {}

// см. docs/ENGINE.md#подбор
auto drop_system::update(float32 delta_time) -> void {
    for (const interaction_use& use : world_->tick_events<interaction_use>(use_cursor_)) {
        if (world_->has<dropped_component>(use.target)) {
            static_cast<void>(pick_up(use.actor, use.target));
        } else if (world_->has<chest_component>(use.target)) {
            static_cast<void>(open(use.actor, use.target));
        }
    }
    for (const tick_death& death : world_->tick_events<tick_death>(death_cursor_)) {
        loot_slain_(death.fighter, death.slayer);
    }
    spill_fallen_();
    pick_up_kept_arrows_();
    loosen_pinned_();
    gather_arrows_(delta_time);
    spill_broken_chests_();
}

// см. docs/ENGINE.md#подбор-проходом
auto drop_system::gather_arrows_(float32 delta_time) -> void {
    const item_catalog& items          = world_->system<item_system>().catalog();
    const class_catalog& classes       = world_->system<fighter_system>().classes();
    const std::optional<uint32> arrow = items.arrow_kind();
    gatherers_.clear();
    world_->for_each<inventory_component, outfit_component, class_component, ecs::transform_component>(
        [&](ecs::entity fighter, const inventory_component&, const outfit_component&, const class_component& cls,
            const ecs::transform_component& placed) {
            const auto* body = world_->try_get<body_status_component>(fighter);
            if (world_->has<brain_component>(fighter) || (body != nullptr && body->is_dead())) {
                return;
            }
            if (classes.get(cls.get_kind()).gear.gathers_arrows) {
                gatherers_.emplace_back(fighter, placed.get_position());
            }
        }
    );
    const float32 reach = tuning_.arrow_reach;
    gathered_.clear();
    world_->for_each<dropped_component, ecs::transform_component>(
        [&](ecs::entity lying, dropped_component& one, const ecs::transform_component& placed) {
            if (one.tossed_ > 0.0f) {
                one.tossed_ = std::max(one.tossed_ - delta_time, 0.0f);
                return;
            }
            if (!arrow || one.thing_.kind != *arrow) {
                return;
            }
            const vec3f at = placed.get_position();
            for (const auto& [fighter, feet] : gatherers_) {
                const float32 dx    = at.x - feet.x;
                const float32 dz    = at.z - feet.z;
                const float32 above = at.y - feet.y;
                const bool beside   = (dx * dx) + (dz * dz) <= reach * reach;
                if (beside && above >= -tuning_.arrow_reach_down && above <= tuning_.arrow_reach_up) {
                    gathered_.emplace_back(lying, fighter);
                    return;
                }
            }
        }
    );
    for (const auto& [lying, fighter] : gathered_) {
        static_cast<void>(pick_up(fighter, lying));
    }
}

// см. docs/ENGINE.md#сундук
auto drop_system::spill_broken_chests_() -> void {
    auto* grid = world_->system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return;
    }
    for (const ecs::entity broken : grid->take_broken_fixtures()) {
        auto* held         = world_->try_get<chest_component>(broken);
        const auto* placed = world_->try_get<ecs::transform_component>(broken);
        if (held == nullptr || placed == nullptr) {
            continue;
        }
        if (!held->rolled_) {
            held->rolled_ = true;
            roll_(
                {.origin = loot_origin::chest, .who = held->kind_, .tier = held->tier_}, ecs::invalid_entity
            );
            for (const item& thing : looted_) {
                static_cast<void>(put_(*held, thing, std::nullopt));
            }
        }
        std::vector<item> things;
        for (const auto& one : held->contents_) {
            if (one) {
                things.push_back(*one);
            }
        }
        scatter(placed->get_position() + vec3f{0.0f, tuning_.loot_height, 0.0f}, things);
        std::vector<ecs::entity> parts;
        if (const auto* links = world_->try_get<ecs::hierarchy_component>(broken)) {
            parts.assign(links->get_children().begin(), links->get_children().end());
        }
        for (const ecs::entity part : parts) {
            world_->destroy(part);
        }
        world_->destroy(broken);
    }
}

// см. docs/ENGINE.md#стрела-остаётся
auto drop_system::pick_up_kept_arrows_() -> void {
    const item_catalog& items = world_->system<item_system>().catalog();
    for (const projectile_kept& one : world_->tick_events<projectile_kept>(kept_cursor_)) {
        if (one.kind >= items.kinds().size()) {
            continue;
        }
        if (one.pinned) {
            pin_(one.projectile, items.plain(one.kind), one.cell);
        } else {
            static_cast<void>(drop(one.at, items.plain(one.kind)));
        }
    }
}

auto drop_system::pin_(
    ecs::entity stuck, const item& thing, const vec3i& cell
) -> void {
    if (!world_->registry().alive(stuck) || !world_->has<projectile_component>(stuck)) {
        return;
    }
    world_->modify(stuck).without<projectile_component>();
    dropped_component lying;
    lying.thing_ = thing;
    world_->modify(stuck).with<dropped_component>(std::move(lying));

    if (const auto* shape = world_->try_get<ecs::model_component>(stuck); shape != nullptr && shape->has_model()) {
        const vec3i size = shape->get_model()->size();
        const vec3f full{static_cast<float32>(size.x), static_cast<float32>(size.y), static_cast<float32>(size.z)};
        if (!world_->has<ecs::collider_component>(stuck)) {
            world_->modify(stuck).with<ecs::collider_component>();
        }
        world_->system<ecs::collider_system>().modify(stuck).set_body(full, (full * 0.5f) - shape->get_pivot());
    }
    world_->system<ecs::spatial_system>().modify(stuck).set_layer(ecs::spatial_layer::prop);
    pinned_.push_back({.arrow = stuck, .cell = cell});
    world_->system<interaction_system>().offer(stuck);
}

// см. docs/ENGINE.md#стрела-остаётся
auto drop_system::loosen_pinned_() -> void {
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    if (grid == nullptr || pinned_.empty() || pinned_serial_ == grid->occupancy_serial()) {
        return;
    }
    pinned_serial_ = grid->occupancy_serial();
    std::erase_if(pinned_, [&](const pinned_arrow& one) {
        const auto* lying =
            world_->registry().alive(one.arrow) ? world_->try_get<dropped_component>(one.arrow) : nullptr;
        if (lying == nullptr) {
            return true;
        }
        const auto held = grid->cell_at(one.cell);
        if (!held || ecs::traits_of(held->kind).solid) {
            return false;
        }
        const vec3f at   = world_->get<ecs::transform_component>(one.arrow).get_position();
        const item thing = lying->thing_;
        remove(one.arrow);
        static_cast<void>(drop(at, thing));
        return true;
    });
}

auto drop_system::pick_up(
    ecs::entity taker, ecs::entity dropped
) -> uint32 {
    auto* lying = world_->try_get<dropped_component>(dropped);
    if (lying == nullptr) {
        return 0;
    }
    const uint32 taken = world_->system<outfit_system>().give(taker, lying->thing_);
    if (taken > 0) {
        item thing  = lying->thing_;
        thing.count = taken;
        world_->post_tick_event(tick_pickup{
            .taker = taker,
            .thing = std::move(thing),
            .at    = world_->get<ecs::transform_component>(dropped).get_position(),
        });
    }
    lying->thing_.count -= taken;
    if (lying->thing_.count == 0) {
        remove(dropped);
    }
    return taken;
}

// см. docs/ENGINE.md#выпадение-с-убитого
auto drop_system::loot_slain_(
    ecs::entity slain, ecs::entity slayer
) -> void {
    const auto* kit    = world_->try_get<fighter_component>(slain);
    const auto* placed = world_->try_get<ecs::transform_component>(slain);
    if (kit == nullptr || placed == nullptr || kit->get_kind().empty()) {
        return;
    }
    const auto* stats = world_->try_get<combat_stats_component>(slain);
    static_cast<void>(loot(
        placed->get_position() + vec3f{0.0f, tuning_.loot_height, 0.0f},
        {
            .origin = loot_origin::creature,
            .who    = kit->get_kind(),
            .arms   = arms_of(kit->get_loadout()),
            .rank   = kit->get_rank(),
            .tier   = stats != nullptr ? static_cast<uint32>(stats->tier) : 1U,
        },
        slayer
    ));
}

// см. docs/ENGINE.md#смерть-роняет-всё
auto drop_system::spill_fallen_() -> void {
    fallen_.clear();
    world_->for_each<body_status_component, inventory_component, outfit_component>(
        [&](ecs::entity fighter, const body_status_component& body, const inventory_component& bag,
            const outfit_component& outfit) {
            if (body.is_dead() && carries_anything(bag, outfit)) {
                fallen_.push_back(fighter);
            }
        }
    );
    for (const ecs::entity fighter : fallen_) {
        const auto* placed = world_->try_get<ecs::transform_component>(fighter);
        if (placed == nullptr) {
            continue;
        }
        const vec3f at                = placed->get_position() + vec3f{0.0f, tuning_.loot_height, 0.0f};
        const std::vector<item> things = world_->system<outfit_system>().spill(fighter);
        scatter(at, things);
    }
}

auto drop_system::roll_(
    const loot_source& source, ecs::entity receiver
) -> void {
    const auto* cls = receiver.is_valid() ? world_->try_get<class_component>(receiver) : nullptr;
    looted_.clear();
    loot_.roll(
        source, world_->system<item_system>().catalog(),
        world_->system<fighter_system>().classes().get(cls != nullptr ? cls->get_kind() : class_kind::none),
        world_->system<dice_system>().dice_for(dice_stream::loot), looted_
    );
}

auto drop_system::loot(
    const vec3f& at, const loot_source& source, ecs::entity receiver
) -> uint32 {
    roll_(source, receiver);
    scatter(at, looted_);
    return static_cast<uint32>(looted_.size());
}

// см. docs/ENGINE.md#выброс-из-сумки
auto drop_system::toss(
    ecs::entity fighter, const item& thing
) -> ecs::entity {
    const auto* placed = world_->try_get<ecs::transform_component>(fighter);
    if (placed == nullptr) {
        return ecs::invalid_entity;
    }
    vec3f ahead{0.0f, 0.0f, 1.0f};
    if (const auto* input = world_->try_get<control_component>(fighter)) {
        const vec3f look = input->get_frame().look_direction();
        const vec3f flat{look.x, 0.0f, look.z};
        const float32 length = math::length(flat);
        if (length > math::epsilon) {
            ahead = flat * (1.0f / length);
        }
    }
    const ecs::entity tossed = drop(
        placed->get_position() + (ahead * tuning_.toss_ahead) + vec3f{0.0f, tuning_.loot_height, 0.0f}, thing,
        (ahead * tuning_.toss_speed) + vec3f{0.0f, tuning_.toss_lift, 0.0f}
    );
    if (auto* lying = world_->try_get<dropped_component>(tossed)) {
        lying->tossed_ = tuning_.toss_keep_seconds;
    }
    return tossed;
}

// см. docs/ENGINE.md#сундук
auto drop_system::make_chest(
    ecs::entity chest, std::string_view prefab, uint32 tier, std::string_view kind
) -> void {
    chest_component made;
    made.kind_ = std::string{kind};
    made.tier_ = std::max(tier, 1U);
    world_->modify(chest).with<chest_component>(std::move(made));

    if (const auto* described = assets_->get_prefab(prefab)) {
        world_->modify(chest).with<ecs::animation_player_component>().with<ecs::animation_fsm_component>();
        for (std::size_t layer = 0; layer < described->fsm_refs.size(); ++layer) {
            if (const auto* data = assets_->get_fsm(described->fsm_refs[layer])) {
                const auto machines = world_->system<ecs::animation_fsm_system>().modify(chest);
                machines.add_machine(layer, assets_->make_fsm(*data));
                machines.declare_parameters(*data);
            }
        }
    }

    world_->system<ecs::spatial_system>().modify(chest).set_layer(ecs::spatial_layer::fixture);
    world_->system<interaction_system>().offer(chest);
}

auto drop_system::open(
    ecs::entity opener, ecs::entity chest
) -> bool {
    auto* held = world_->try_get<chest_component>(chest);
    if (held == nullptr) {
        return false;
    }
    held->opened_ = true;
    show_lid_(chest, true);
    if (!held->rolled_) {
        held->rolled_ = true;
        roll_({.origin = loot_origin::chest, .who = held->kind_, .tier = held->tier_}, opener);
        for (const item& thing : looted_) {
            static_cast<void>(put_(*held, thing, std::nullopt));
        }
    }
    world_->post_tick_event(tick_chest_open{.opener = opener, .chest = chest});
    return true;
}

auto drop_system::close(
    ecs::entity chest
) -> void {
    if (auto* held = world_->try_get<chest_component>(chest)) {
        held->opened_ = false;
        show_lid_(chest, false);
    }
}

// см. docs/ENGINE.md#сундук
auto drop_system::show_lid_(
    ecs::entity chest, bool open
) -> void {
    if (world_->has<ecs::animation_fsm_component>(chest)) {
        world_->system<ecs::animation_fsm_system>().modify(chest).set_parameter(
            tuning_.lid_open_parameter, open ? 1.0f : 0.0f
        );
    }
}

auto drop_system::room_in_(
    const chest_component& chest, const item& thing
) const -> uint32 {
    const uint32 limit = std::max(world_->system<item_system>().catalog().kind(thing.kind).stack.bag, 1U);
    uint32 room        = 0;
    for (const auto& one : chest.contents_) {
        if (!one) {
            room += limit;
        } else if (limit > 1 && one->kind == thing.kind && one->count < limit) {
            room += limit - one->count;
        }
    }
    return std::min(room, thing.count);
}

auto drop_system::put_(
    chest_component& chest, const item& thing, std::optional<std::size_t> into
) -> uint32 {
    const uint32 limit = std::max(world_->system<item_system>().catalog().kind(thing.kind).stack.bag, 1U);
    uint32 left        = thing.count;
    const auto pour    = [&](std::optional<item>& slot) {
        if (left == 0) {
            return;
        }
        if (!slot) {
            item put  = thing;
            put.count = std::min(left, limit);
            slot      = put;
            left -= put.count;
        } else if (limit > 1 && slot->kind == thing.kind && slot->count < limit) {
            const uint32 moved = std::min(limit - slot->count, left);
            slot->count += moved;
            left -= moved;
        }
    };
    if (into && *into < chest.contents_.size()) {
        pour(chest.contents_[*into]);
    }
    if (limit > 1) {
        for (auto& slot : chest.contents_) {
            if (slot) {
                pour(slot);
            }
        }
    }
    for (auto& slot : chest.contents_) {
        if (!slot) {
            pour(slot);
        }
    }
    return thing.count - left;
}

auto drop_system::take(
    ecs::entity taker, ecs::entity chest, std::size_t index, std::optional<std::size_t> into
) -> uint32 {
    auto* held = world_->try_get<chest_component>(chest);
    if (held == nullptr || index >= held->contents_.size() || !held->contents_[index]) {
        return 0;
    }
    auto& slot         = held->contents_[index];
    const uint32 taken = world_->system<outfit_system>().give(taker, *slot, into);
    slot->count -= taken;
    if (slot->count == 0) {
        slot.reset();
    }
    return taken;
}

auto drop_system::store(
    ecs::entity giver, std::size_t bag_index, ecs::entity chest, std::optional<std::size_t> into
) -> uint32 {
    auto* held = world_->try_get<chest_component>(chest);
    const auto* bag = world_->try_get<inventory_component>(giver);
    if (held == nullptr || bag == nullptr || bag_index >= bag->get_bag().size() || !bag->get_bag()[bag_index]) {
        return 0;
    }
    auto& outfit = world_->system<outfit_system>();
    const auto given = outfit.discard(giver, bag_index);
    const uint32 stored = put_(*held, *given, into);
    if (stored < given->count) {
        item back  = *given;
        back.count = given->count - stored;
        static_cast<void>(outfit.give(giver, back, bag_index));
    }
    return stored;
}

auto drop_system::store(
    ecs::entity giver, item_slot slot, ecs::entity chest, std::optional<std::size_t> into
) -> uint32 {
    auto* held          = world_->try_get<chest_component>(chest);
    const auto* outfit  = world_->try_get<outfit_component>(giver);
    if (held == nullptr || outfit == nullptr || !outfit->get_worn(slot)) {
        return 0;
    }
    const item& worn = *outfit->get_worn(slot);
    if (room_in_(*held, worn) < worn.count) {
        return 0;
    }
    const auto given = world_->system<outfit_system>().discard(giver, slot);
    if (!given) {
        return 0;
    }
    return put_(*held, *given, into);
}

auto drop_system::shift(
    ecs::entity chest, std::size_t from, std::size_t to
) -> bool {
    auto* held = world_->try_get<chest_component>(chest);
    if (held == nullptr || from >= held->contents_.size() || to >= held->contents_.size() || from == to ||
        !held->contents_[from]) {
        return false;
    }
    auto& source       = held->contents_[from];
    auto& target       = held->contents_[to];
    const uint32 limit = std::max(world_->system<item_system>().catalog().kind(source->kind).stack.bag, 1U);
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
    return true;
}

auto drop_system::take_out(
    ecs::entity chest, std::size_t index
) -> std::optional<item> {
    auto* held = world_->try_get<chest_component>(chest);
    if (held == nullptr || index >= held->contents_.size()) {
        return std::nullopt;
    }
    return std::exchange(held->contents_[index], std::nullopt);
}

auto drop_system::scatter(
    const vec3f& at, std::span<const item> things
) -> void {
    const float32 crowd =
        std::sqrt(std::max(1.0f, static_cast<float32>(things.size()) / std::max(tuning_.scatter_crowd, 1.0f)));
    auto& dice = world_->system<dice_system>().dice_for(dice_stream::drops);
    for (const item& thing : things) {
        const float32 turn  = dice.within(0.0f, 2.0f * std::numbers::pi_v<float32>);
        const float32 share = crowd > 1.0f ? dice.within(0.3f, crowd) : 1.0f;
        const float32 speed = tuning_.scatter_speed * share;
        static_cast<void>(drop(at, thing, {std::cos(turn) * speed, tuning_.scatter_lift, std::sin(turn) * speed}));
    }
}

// см. docs/ENGINE.md#вещь-в-мире
auto drop_system::drop(
    const vec3f& at, const item& thing, const vec3f& toss
) -> ecs::entity {
    if (thing.count == 0) {
        return ecs::invalid_entity;
    }
    const item_template& kind = world_->system<item_system>().catalog().kind(thing.kind);
    const bool held           = kind.wear.slot == item_slot::weapon || kind.wear.slot == item_slot::offhand;
    std::string_view prefab   = tuning_.fallback_prefab;
    if (held) {
        prefab = held_prefab(kind.wear.holds);
    } else if (!kind.looks.prefabs.empty()) {
        prefab = kind.looks.prefabs.front();
    }

    const auto root = world_->create()
        .with<ecs::hierarchy_component>()
        .with<ecs::transform_component>()
        .with<ecs::spatial_component>()
        .with<ecs::rigid_body_component>()
        .with<ecs::collider_component>()
        .get_entity();
    const auto shown = world_->create()
        .with<ecs::hierarchy_component>()
        .with<ecs::transform_component>()
        .with<ecs::spatial_component>()
        .get_entity();
    ecs::apply_node(*world_, shown, assets_->get_entity(prefab, item_model_node), assets_->library());

    auto& transforms = world_->system<ecs::transform_system>();
    auto& dice           = world_->system<dice_system>().dice_for(dice_stream::drops);
    const float32 facing = tuning_.facings > 0
        ? math::radians(360.0f / static_cast<float32>(tuning_.facings)) *
            static_cast<float32>(dice.whole(0, tuning_.facings - 1))
        : 0.0f;
    const float32 tilt = held ? math::radians(tuning_.held_tilt_degrees) : 0.0f;
    transforms.modify(shown).set_rotation(
        math::euler_to_quat({0.0f, facing, 0.0f}) * math::euler_to_quat({tilt, 0.0f, 0.0f})
    );

    vec3f low{0.0f, 0.0f, 0.0f};
    vec3f high{0.0f, 0.0f, 0.0f};
    const auto* model  = world_->try_get<ecs::model_component>(shown);
    const auto* placed = world_->try_get<ecs::transform_component>(shown);
    if (model != nullptr && model->has_model() && placed != nullptr) {
        const vec3i size   = model->get_model()->size();
        const mat4f turned = math::rotation_matrix(placed->get_rotation());
        const vec3f scale  = placed->get_scale();
        bool first         = true;
        for (uint32 corner = 0; corner < 8; ++corner) {
            const vec3f inside{
                (corner & 1U) != 0 ? static_cast<float32>(size.x) : 0.0f,
                (corner & 2U) != 0 ? static_cast<float32>(size.y) : 0.0f,
                (corner & 4U) != 0 ? static_cast<float32>(size.z) : 0.0f,
            };
            const vec3f from_pivot = inside - model->get_pivot();
            const vec3f out = turned * vec3f{from_pivot.x * scale.x, from_pivot.y * scale.y, from_pivot.z * scale.z};
            low  = first ? out : vec3f{std::min(low.x, out.x), std::min(low.y, out.y), std::min(low.z, out.z)};
            high = first ? out : vec3f{std::max(high.x, out.x), std::max(high.y, out.y), std::max(high.z, out.z)};
            first = false;
        }
    }
    transforms.modify(shown).set_position({-(low.x + high.x) * 0.5f, -low.y, -(low.z + high.z) * 0.5f});
    world_->system<ecs::hierarchy_system>().modify(shown).set_parent(root);

    const vec3f box{
        std::max(high.x - low.x, tuning_.least_side), std::max(high.y - low.y, tuning_.least_side),
        std::max(high.z - low.z, tuning_.least_side),
    };
    world_->system<ecs::collider_system>()
        .modify(root)
        .set_body(box, {0.0f, box.y * 0.5f, 0.0f})
        .set_collides_with(
            ecs::spatial_layer::prop | ecs::spatial_layer::fixture | ecs::spatial_layer::character |
            ecs::spatial_layer::limb
        );
    auto& physics = world_->system<ecs::physics_system>();
    physics.modify(root).set_velocity(toss);
    // см. docs/physics-plan.md#3-решатель-без-вращения
    physics.make_loose(root, kind.stats.weight * static_cast<float32>(thing.count));
    if (math::dot(toss, toss) > 0.0f && tuning_.throw_spin > 0.0f) {
        const float32 far = tuning_.throw_spin;
        const vec3f spin{dice.within(-far, far), dice.within(-far, far), dice.within(-far, far)};
        physics.set_spin(root, spin);
    }
    transforms.modify(root).set_position(at);

    auto& spatial = world_->system<ecs::spatial_system>();
    spatial.modify(root).set_layer(ecs::spatial_layer::prop);
    spatial.modify(shown).set_layer(ecs::spatial_layer::prop);

    dropped_component lying;
    lying.thing_ = thing;
    lying.shown_ = shown;
    world_->modify(root).with<dropped_component>(std::move(lying));
    world_->system<interaction_system>().offer(root);
    world_->post_tick_event(tick_drop{.dropped = root, .thing = thing, .at = at});
    return root;
}

auto drop_system::remove(
    ecs::entity dropped
) -> void {
    const auto* lying = world_->try_get<dropped_component>(dropped);
    if (lying == nullptr) {
        return;
    }
    const ecs::entity shown = lying->get_shown();
    if (shown.is_valid()) {
        world_->destroy(shown);
    }
    world_->destroy(dropped);
}

}  // namespace vw::game
