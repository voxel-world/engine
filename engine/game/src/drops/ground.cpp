module vw.game;

import std;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::game {

ground_item_system::ground_item_system(
    ecs::world& w, ::vw::content::asset_storage& assets
)
    : world_{&w}, assets_{&assets} {}

auto ground_item_system::update(
    float32 delta_time
) -> void {
    for (const interaction_use& use : world_->tick_events<interaction_use>(use_cursor_)) {
        if (world_->has<dropped_component>(use.target)) {
            static_cast<void>(pick_up(use.actor, use.target));
        }
    }
    world_->registry().for_each<dropped_component>([&](ecs::entity, dropped_component& one) {
        one.tossed = std::max(one.tossed - delta_time, 0.0f);
    });
}

auto ground_item_system::pick_up(
    ecs::entity taker, ecs::entity dropped
) -> uint32 {
    auto* lying = world_->registry().try_get<dropped_component>(dropped);
    if (lying == nullptr) {
        return 0;
    }
    const uint32 taken = world_->system<outfit_system>().give(taker, lying->thing);
    if (taken > 0) {
        item thing  = lying->thing;
        thing.count = taken;
        world_->post_tick_event(
            tick_pickup{
                .taker = taker,
                .thing = std::move(thing),
                .at    = world_->get<ecs::transform_component>(dropped).get_position(),
            }
        );
    }
    lying->thing.count -= taken;
    if (lying->thing.count == 0) {
        remove(dropped);
    }
    return taken;
}

auto ground_item_system::toss(
    ecs::entity fighter, const item& thing
) -> ecs::entity {
    const auto* placed = world_->try_get<ecs::transform_component>(fighter);
    if (placed == nullptr) {
        return ecs::invalid_entity;
    }
    vec3f ahead{0.0f, 0.0f, 1.0f};
    if (const auto* input = world_->try_get<control_component>(fighter)) {
        const vec3f look = input->frame.look_direction();
        const vec3f flat{look.x, 0.0f, look.z};
        const float32 length = math::length(flat);
        if (length > math::epsilon) {
            ahead = flat * (1.0f / length);
        }
    }
    const ecs::entity tossed = drop(
        placed->get_position() + (ahead * tuning_.toss_ahead) +
            vec3f{0.0f, tuning_.loot_height, 0.0f},
        thing,
        (ahead * tuning_.toss_speed) + vec3f{0.0f, tuning_.toss_lift, 0.0f}
    );
    if (auto* lying = world_->registry().try_get<dropped_component>(tossed)) {
        lying->tossed = tuning_.toss_keep_seconds;
    }
    return tossed;
}

auto ground_item_system::scatter(
    const vec3f& at, std::span<const item> things
) -> void {
    const float32 crowd = std::sqrt(
        std::max(1.0f, static_cast<float32>(things.size()) / std::max(tuning_.scatter_crowd, 1.0f))
    );
    auto& dice = world_->system<dice_system>().dice_for(dice_stream::drops);
    for (const item& thing : things) {
        const float32 turn  = dice.within(0.0f, 2.0f * std::numbers::pi_v<float32>);
        const float32 share = crowd > 1.0f ? dice.within(0.3f, crowd) : 1.0f;
        const float32 speed = tuning_.scatter_speed * share;
        static_cast<void>(
            drop(at, thing, {std::cos(turn) * speed, tuning_.scatter_lift, std::sin(turn) * speed})
        );
    }
}

auto ground_item_system::drop(
    const vec3f& at, const item& thing, const vec3f& toss
) -> ecs::entity {
    if (thing.count == 0) {
        return ecs::invalid_entity;
    }
    const item_template& kind = world_->resource<item_catalog>().kind(thing.kind);
    const bool held = kind.wear.slot == item_slot::weapon || kind.wear.slot == item_slot::offhand;
    std::string_view prefab = tuning_.fallback_prefab;
    if (held) {
        prefab = held_prefab(kind.wear.holds);
    } else if (!kind.looks.prefabs.empty()) {
        prefab = kind.looks.prefabs.front();
    }

    const auto root =
        world_->create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .with<ecs::rigid_body_component>()
            .with<ecs::collider_component>()
            .get_entity();
    const auto shown =
        world_->create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .get_entity();
    ecs::apply_node(
        *world_, shown, assets_->get_entity(prefab, item_model_node), assets_->library()
    );

    auto& dice           = world_->system<dice_system>().dice_for(dice_stream::drops);
    const float32 facing = tuning_.facings > 0 ?
        math::radians(360.0f / static_cast<float32>(tuning_.facings)) *
            static_cast<float32>(dice.whole(0, tuning_.facings - 1)) :
        0.0f;
    const float32 tilt   = held ? math::radians(tuning_.held_tilt_degrees) : 0.0f;
    world_->edit<ecs::transform_component>(shown).set_rotation(
        math::euler_to_quat({0.0f, facing, 0.0f}) * math::euler_to_quat({tilt, 0.0f, 0.0f})
    );

    vec3f low{0.0f, 0.0f, 0.0f};
    vec3f high{0.0f, 0.0f, 0.0f};
    const auto* model  = world_->try_get<ecs::model_component>(shown);
    const auto* placed = world_->try_get<ecs::transform_component>(shown);
    if (model != nullptr && model->has_model() && placed != nullptr) {
        const vec3i size   = model->resource.read().size();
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
            const vec3f out        = turned *
                vec3f{from_pivot.x * scale.x, from_pivot.y * scale.y, from_pivot.z * scale.z};
            low   = first ?
                  out :
                  vec3f{std::min(low.x, out.x), std::min(low.y, out.y), std::min(low.z, out.z)};
            high  = first ?
                 out :
                 vec3f{std::max(high.x, out.x), std::max(high.y, out.y), std::max(high.z, out.z)};
            first = false;
        }
    }
    world_->edit<ecs::transform_component>(shown).set_position(
        {-(low.x + high.x) * 0.5f, -low.y, -(low.z + high.z) * 0.5f}
    );
    world_->system<ecs::hierarchy_system>().set_parent(shown, root);

    const vec3f box{
        std::max(high.x - low.x, tuning_.least_side),
        std::max(high.y - low.y, tuning_.least_side),
        std::max(high.z - low.z, tuning_.least_side),
    };
    world_->edit<ecs::collider_component>(root).set_body(box, {0.0f, box.y * 0.5f, 0.0f});
    world_->edit<ecs::collider_component>(root).collides_with = ecs::spatial_layer::prop |
        ecs::spatial_layer::fixture | ecs::spatial_layer::character |
        world_->resource<game_layers>().limb;
    auto& physics                                          = world_->system<ecs::physics_system>();
    world_->edit<ecs::rigid_body_component>(root).velocity = toss;
    physics.make_loose(root, kind.stats.weight * static_cast<float32>(thing.count));
    if (math::dot(toss, toss) > 0.0f && tuning_.throw_spin > 0.0f) {
        const float32 far = tuning_.throw_spin;
        const vec3f spin{dice.within(-far, far), dice.within(-far, far), dice.within(-far, far)};
        physics.set_spin(root, spin);
    }
    world_->edit<ecs::transform_component>(root).set_position(at);

    world_->edit<ecs::spatial_component>(root).layer  = ecs::spatial_layer::prop;
    world_->edit<ecs::spatial_component>(shown).layer = ecs::spatial_layer::prop;

    dropped_component lying;
    lying.thing = thing;
    lying.shown = shown;
    world_->modify(root).with<dropped_component>(std::move(lying));
    world_->system<interaction_system>().offer(root);
    world_->post_tick_event(tick_drop{.dropped = root, .thing = thing, .at = at});
    return root;
}

auto ground_item_system::remove(
    ecs::entity dropped
) -> void {
    const auto* lying = world_->try_get<dropped_component>(dropped);
    if (lying == nullptr) {
        return;
    }
    const ecs::entity shown = lying->shown;
    if (shown.is_valid()) {
        world_->destroy(shown);
    }
    world_->destroy(dropped);
}

}  // namespace vw::game
