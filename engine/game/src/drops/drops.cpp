module vw.game;

import std;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;

namespace vw::game {

drop_system::drop_system(
    ecs::world& w, asset::asset_storage& assets
)
    : world_{&w}, assets_{&assets} {}

auto drop_system::update(float32) -> void {}

// см. docs/ENGINE.md#вещь-в-мире
auto drop_system::drop(
    const vec3f& at, std::span<const item> things, const vec3f& toss
) -> ecs::entity {
    if (things.empty()) {
        return ecs::invalid_entity;
    }
    const item_catalog& catalog = world_->system<outfit_system>().catalog();
    std::string_view prefab     = tuning_.bag_prefab;
    bool held                   = false;
    bool bag                    = true;
    if (things.size() == 1) {
        const item_template& kind = catalog.kind(things.front().kind);
        held                      = kind.slot == item_slot::weapon || kind.slot == item_slot::offhand;
        if (held) {
            prefab = held_prefab(kind.holds);
        } else if (!kind.prefabs.empty()) {
            prefab = kind.prefabs.front();
        }
        bag = prefab == tuning_.bag_prefab;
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
    lying.things_.assign(things.begin(), things.end());
    lying.shown_ = shown;
    lying.bag_   = bag;
    world_->modify(root).with<dropped_component>(std::move(lying));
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
