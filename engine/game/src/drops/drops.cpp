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

}  // namespace

drop_system::drop_system(
    ecs::world& w, asset::asset_storage& assets, loot_catalog loot
)
    : world_{&w}, assets_{&assets}, loot_{std::move(loot)} {}

// см. docs/ENGINE.md#подбор
auto drop_system::update(float32) -> void {
    opened_.clear();
    for (const interaction_use& use : world_->system<interaction_system>().uses()) {
        if (world_->has<dropped_component>(use.target)) {
            static_cast<void>(pick_up(use.actor, use.target));
        } else if (world_->has<chest_component>(use.target)) {
            static_cast<void>(open(use.actor, use.target));
        }
    }
    for (const blow_outcome& outcome : world_->system<combat_system>().outcomes()) {
        if (outcome.result == blow_result::killed) {
            loot_slain_(outcome.target, outcome.attacker);
        }
    }
    spill_fallen_();
    pick_up_kept_arrows_();
    resting_.clear();
    world_->for_each<
        dropped_component, ecs::rigid_body_component, ecs::transform_component, ecs::box_collider_component
    >([&](ecs::entity thing, const dropped_component&, const ecs::rigid_body_component& body,
          const ecs::transform_component& placed, const ecs::box_collider_component& box) {
        if (body.is_frozen()) {
            return;
        }
        resting_.push_back({
            .thing    = thing,
            .centre   = placed.get_position() + box.get_offset(),
            .half     = box.get_extents() * 0.5f,
            .velocity = body.get_velocity(),
            .grounded = body.is_grounded(),
        });
    });
    slide_off_small_supports_();
    yield_to_walkers_();
}

// см. docs/ENGINE.md#вещи-под-ногами
auto drop_system::yield_to_walkers_() -> void {
    walkers_.clear();
    world_->for_each<
        ecs::character_controller_component, ecs::rigid_body_component, ecs::transform_component,
        ecs::box_collider_component
    >([&](ecs::entity, const ecs::character_controller_component&, const ecs::rigid_body_component& body,
          const ecs::transform_component& placed, const ecs::box_collider_component& box) {
        const vec3f pace = body.get_velocity();
        if (box.is_passable() ||
            (pace.x * pace.x) + (pace.z * pace.z) < tuning_.kick_least_speed * tuning_.kick_least_speed) {
            return;
        }
        walkers_.push_back({
            .centre = placed.get_position() + box.get_offset(), .half = box.get_extents() * 0.5f, .velocity = pace
        });
    });
    if (walkers_.empty()) {
        return;
    }

    auto& physics = world_->system<ecs::physics_system>();
    for (const resting& mine : resting_) {
        for (const walker& passing : walkers_) {
            const vec3f gap = mine.centre - passing.centre;
            if (std::abs(gap.x) >= mine.half.x + passing.half.x || std::abs(gap.y) >= mine.half.y + passing.half.y ||
                std::abs(gap.z) >= mine.half.z + passing.half.z) {
                continue;
            }
            const float32 pace = std::sqrt(
                (passing.velocity.x * passing.velocity.x) + (passing.velocity.z * passing.velocity.z)
            );
            const float32 off = std::sqrt((gap.x * gap.x) + (gap.z * gap.z));
            const vec3f way   = off > 0.05f
                ? vec3f{gap.x / off, 0.0f, gap.z / off}
                : vec3f{passing.velocity.x / pace, 0.0f, passing.velocity.z / pace};
            const float32 lacks =
                std::min(pace * tuning_.kick_share, tuning_.kick_most_speed) -
                ((mine.velocity.x * way.x) + (mine.velocity.z * way.z));
            if (lacks <= 0.0f) {
                continue;
            }
            vec3f kicked = mine.velocity + (way * lacks);
            if (mine.grounded) {
                kicked.y = std::max(kicked.y, tuning_.kick_lift);
            }
            physics.modify(mine.thing).set_velocity(kicked);
            break;
        }
    }
}

// см. docs/ENGINE.md#неустойчивая-стопка
auto drop_system::slide_off_small_supports_() -> void {
    auto& physics = world_->system<ecs::physics_system>();
    for (std::size_t own = 0; own < resting_.size(); ++own) {
        const resting& mine = resting_[own];
        if (!mine.grounded) {
            continue;
        }
        const float32 bottom = mine.centre.y - mine.half.y;
        float32 covered      = 0.0f;
        vec3f under{0.0f, 0.0f, 0.0f};
        for (std::size_t other = 0; other < resting_.size(); ++other) {
            const resting& theirs = resting_[other];
            if (other == own || !theirs.grounded ||
                std::abs((theirs.centre.y + theirs.half.y) - bottom) > tuning_.support_skin) {
                continue;
            }
            const float32 across = std::min(mine.centre.x + mine.half.x, theirs.centre.x + theirs.half.x) -
                std::max(mine.centre.x - mine.half.x, theirs.centre.x - theirs.half.x);
            const float32 along = std::min(mine.centre.z + mine.half.z, theirs.centre.z + theirs.half.z) -
                std::max(mine.centre.z - mine.half.z, theirs.centre.z - theirs.half.z);
            if (across <= 0.0f || along <= 0.0f) {
                continue;
            }
            covered += across * along;
            under    = under + (theirs.centre * (across * along));
        }
        if (covered <= 0.0f || covered >= tuning_.support_share * 4.0f * mine.half.x * mine.half.z) {
            continue;
        }
        under = under * (1.0f / covered);
        const vec3f gap{mine.centre.x - under.x, 0.0f, mine.centre.z - under.z};
        const float32 off   = math::length(gap);
        const vec3f way     = off > 0.05f ? gap * (1.0f / off) : vec3f{1.0f, 0.0f, 0.0f};
        const float32 lacks = tuning_.slide_speed - ((mine.velocity.x * way.x) + (mine.velocity.z * way.z));
        if (lacks > 0.0f) {
            physics.modify(mine.thing).set_velocity(mine.velocity + (way * lacks));
        }
    }
}

// см. docs/ENGINE.md#стрела-остаётся
auto drop_system::pick_up_kept_arrows_() -> void {
    const auto* projectiles = world_->try_system<projectile_system>();
    if (projectiles == nullptr) {
        return;
    }
    const item_catalog& items = world_->system<outfit_system>().catalog();
    for (const projectile_kept& one : projectiles->kept()) {
        if (one.kind >= items.kinds().size()) {
            continue;
        }
        if (one.pinned) {
            pin_(one.projectile, items.plain(one.kind));
        } else {
            static_cast<void>(drop(one.at, items.plain(one.kind)));
        }
    }
}

auto drop_system::pin_(
    ecs::entity stuck, const item& thing
) -> void {
    if (!world_->registry().alive(stuck) || !world_->has<projectile_component>(stuck)) {
        return;
    }
    world_->modify(stuck).without<projectile_component>();
    dropped_component lying;
    lying.thing_ = thing;
    world_->modify(stuck).with<dropped_component>(std::move(lying));
    world_->system<interaction_system>().offer(stuck);
}

auto drop_system::pick_up(
    ecs::entity taker, ecs::entity dropped
) -> uint32 {
    auto* lying = world_->try_get<dropped_component>(dropped);
    if (lying == nullptr) {
        return 0;
    }
    const uint32 taken = world_->system<outfit_system>().give(taker, lying->thing_);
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
            .rank   = kit->get_rank(),
            .tier   = stats != nullptr ? static_cast<uint32>(stats->tier) : 1U,
        },
        slayer
    ));
}

// см. docs/ENGINE.md#смерть-роняет-всё
auto drop_system::spill_fallen_() -> void {
    fallen_.clear();
    world_->for_each<humanoid_component, inventory_component, outfit_component>(
        [&](ecs::entity fighter, const humanoid_component& body, const inventory_component& bag,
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
        source, world_->system<outfit_system>().catalog(),
        cls != nullptr ? std::size_t{std::to_underlying(cls->get_kind())} : 0, dice_, looted_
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
    return drop(
        placed->get_position() + (ahead * tuning_.toss_ahead) + vec3f{0.0f, tuning_.loot_height, 0.0f}, thing,
        (ahead * tuning_.toss_speed) + vec3f{0.0f, tuning_.toss_lift, 0.0f}
    );
}

// см. docs/ENGINE.md#сундук
auto drop_system::make_chest(
    ecs::entity chest, std::string_view prefab, uint32 tier
) -> void {
    chest_component made;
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

    const auto* placed = world_->try_get<ecs::transform_component>(chest);
    if (placed == nullptr) {
        world_->system<interaction_system>().offer(chest);
        return;
    }
    vec3f low{0.0f, 0.0f, 0.0f};
    vec3f high{0.0f, 0.0f, 0.0f};
    bool first       = true;
    const auto cover = [&](ecs::entity part, const vec3f& at, const quat& turn, const vec3f& scale) {
        const auto* model = world_->try_get<ecs::model_component>(part);
        if (model == nullptr || !model->has_model()) {
            return;
        }
        const vec3i size   = model->get_model()->size();
        const mat4f turned = math::rotation_matrix(turn);
        for (uint32 corner = 0; corner < 8; ++corner) {
            const vec3f inside{
                (corner & 1U) != 0 ? static_cast<float32>(size.x) : 0.0f,
                (corner & 2U) != 0 ? static_cast<float32>(size.y) : 0.0f,
                (corner & 4U) != 0 ? static_cast<float32>(size.z) : 0.0f,
            };
            const vec3f from_pivot = inside - model->get_pivot();
            const vec3f out = at + (turned * vec3f{from_pivot.x * scale.x, from_pivot.y * scale.y, from_pivot.z * scale.z});
            low  = first ? out : vec3f{std::min(low.x, out.x), std::min(low.y, out.y), std::min(low.z, out.z)};
            high = first ? out : vec3f{std::max(high.x, out.x), std::max(high.y, out.y), std::max(high.z, out.z)};
            first = false;
        }
    };
    const quat upright = placed->get_rotation();
    const vec3f scale  = placed->get_scale();
    cover(chest, {0.0f, 0.0f, 0.0f}, upright, scale);
    if (const auto* links = world_->try_get<ecs::hierarchy_component>(chest)) {
        const mat4f turned = math::rotation_matrix(upright);
        for (const ecs::entity part : links->get_children()) {
            if (const auto* fitted = world_->try_get<ecs::transform_component>(part)) {
                const vec3f at = fitted->get_position();
                const vec3f fitted_scale = fitted->get_scale();
                cover(
                    part, turned * vec3f{at.x * scale.x, at.y * scale.y, at.z * scale.z},
                    upright * fitted->get_rotation(),
                    vec3f{scale.x * fitted_scale.x, scale.y * fitted_scale.y, scale.z * fitted_scale.z}
                );
            }
        }
    }
    if (!first) {
        world_->modify(chest).with<ecs::box_collider_component>().with<ecs::rigid_body_component>();
        auto& physics = world_->system<ecs::physics_system>();
        physics.modify_collider(chest)
            .set_extents(high - low)
            .set_offset((low + high) * 0.5f)
            .set_collides_with(ecs::spatial_layer::fixture);
        world_->system<ecs::spatial_system>().modify(chest).set_layer(ecs::spatial_layer::fixture);
    }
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
        roll_({.origin = loot_origin::chest, .tier = held->tier_}, opener);
        for (const item& thing : looted_) {
            static_cast<void>(put_(*held, thing, std::nullopt));
        }
    }
    opened_.push_back({.actor = opener, .target = chest});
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
    const uint32 limit = std::max(world_->system<outfit_system>().catalog().kind(thing.kind).stack, 1U);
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
    const uint32 limit = std::max(world_->system<outfit_system>().catalog().kind(thing.kind).stack, 1U);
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
    const uint32 limit = std::max(world_->system<outfit_system>().catalog().kind(source->kind).stack, 1U);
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
    for (const item& thing : things) {
        const float32 turn = std::uniform_real_distribution<float32>{0.0f, 2.0f * std::numbers::pi_v<float32>}(dice_);
        const float32 speed =
            tuning_.scatter_speed * (crowd > 1.0f ? std::uniform_real_distribution<float32>{0.3f, crowd}(dice_) : 1.0f);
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
    const item_template& kind = world_->system<outfit_system>().catalog().kind(thing.kind);
    const bool held           = kind.slot == item_slot::weapon || kind.slot == item_slot::offhand;
    std::string_view prefab   = tuning_.fallback_prefab;
    if (held) {
        prefab = held_prefab(kind.holds);
    } else if (!kind.prefabs.empty()) {
        prefab = kind.prefabs.front();
    }

    const auto root = world_->create()
        .with<ecs::hierarchy_component>()
        .with<ecs::transform_component>()
        .with<ecs::spatial_component>()
        .with<ecs::rigid_body_component>()
        .with<ecs::box_collider_component>()
        .get_entity();
    const auto shown = world_->create()
        .with<ecs::hierarchy_component>()
        .with<ecs::transform_component>()
        .with<ecs::spatial_component>()
        .get_entity();
    ecs::apply_node(*world_, shown, assets_->get_entity(prefab, item_model_node), assets_->library());

    auto& transforms = world_->system<ecs::transform_system>();
    const float32 facing = tuning_.facings > 0
        ? math::radians(360.0f / static_cast<float32>(tuning_.facings)) *
            static_cast<float32>(dice_() % tuning_.facings)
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
    auto& physics = world_->system<ecs::physics_system>();
    physics.modify_collider(root)
        .set_extents(box)
        .set_offset({0.0f, box.y * 0.5f, 0.0f})
        .set_collides_with(ecs::spatial_layer::prop | ecs::spatial_layer::fixture);
    physics.modify(root).set_velocity(toss).set_ground_friction(tuning_.ground_friction);
    transforms.modify(root).set_position(at);

    auto& spatial = world_->system<ecs::spatial_system>();
    spatial.modify(root).set_layer(ecs::spatial_layer::prop);
    spatial.modify(shown).set_layer(ecs::spatial_layer::prop);

    dropped_component lying;
    lying.thing_ = thing;
    lying.shown_ = shown;
    world_->modify(root).with<dropped_component>(std::move(lying));
    world_->system<interaction_system>().offer(root);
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
