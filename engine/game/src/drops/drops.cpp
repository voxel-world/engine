module vw.game;

import std;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;

namespace vw::game {

drop_system::drop_system(
    ecs::world& w, asset::asset_storage& assets, loot_catalog loot
)
    : world_{&w}, assets_{&assets}, loot_{std::move(loot)} {}

// см. docs/ENGINE.md#подбор
auto drop_system::update(float32) -> void {
    for (const interaction_use& use : world_->system<interaction_system>().uses()) {
        if (world_->has<dropped_component>(use.target)) {
            static_cast<void>(pick_up(use.actor, use.target));
        }
    }
    for (const blow_outcome& outcome : world_->system<combat_system>().outcomes()) {
        if (outcome.result == blow_result::killed) {
            loot_slain_(outcome.target, outcome.attacker);
        }
    }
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

auto drop_system::loot(
    const vec3f& at, const loot_source& source, ecs::entity receiver
) -> uint32 {
    const item_catalog& items = world_->system<outfit_system>().catalog();
    const auto* cls           = receiver.is_valid() ? world_->try_get<class_component>(receiver) : nullptr;
    const class_gear* wearer  = cls != nullptr && cls->get_kind() != class_kind::none
        ? &items.gear_of(std::to_underlying(cls->get_kind()))
        : nullptr;
    looted_.clear();
    loot_.roll(source, items, wearer, dice_, looted_);
    scatter(at, looted_);
    return static_cast<uint32>(looted_.size());
}

auto drop_system::scatter(
    const vec3f& at, std::span<const item> things
) -> void {
    for (const item& thing : things) {
        const float32 turn = std::uniform_real_distribution<float32>{0.0f, 2.0f * std::numbers::pi_v<float32>}(dice_);
        static_cast<void>(drop(
            at, thing,
            {std::cos(turn) * tuning_.scatter_speed, tuning_.scatter_lift, std::sin(turn) * tuning_.scatter_speed}
        ));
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
        .set_collides_with(ecs::spatial_layer::prop);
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
