module vw.game;

import std;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;

namespace vw::game {

auto install_systems(
    ecs::world& world, asset::asset_storage& assets, item_catalog items, vfx_catalog effects, loot_catalog loot,
    class_catalog classes, character_rules character
) -> void {
    world.add_system<dice_system>(ecs::tick_stage::before_engine);
    world.add_system<surface_placement_system>(ecs::tick_stage::before_engine);
    world.add_system<brain_system>(ecs::tick_stage::before_engine);
    world.add_system<control_system>(ecs::tick_stage::before_engine);
    world.add_system<effects_system>(ecs::tick_stage::before_engine);
    world.add_system<class_ability_system>(ecs::tick_stage::before_engine);
    world.add_system<humanoid_reaction_system>(ecs::tick_stage::before_engine, assets);
    world.add_system<body_orders_system>(ecs::tick_stage::before_engine);
    world.add_system<dodge_system>(ecs::tick_stage::before_engine);
    world.add_system<stamina_system>(ecs::tick_stage::before_engine);
    world.add_system<bow_moves_system>(ecs::tick_stage::before_engine, assets);
    world.add_system<sword_moves_system>(ecs::tick_stage::before_engine);
    world.add_system<shield_moves_system>(ecs::tick_stage::before_engine);
    world.add_system<unarmed_moves_system>(ecs::tick_stage::before_engine);
    world.add_system<humanoid_system>(ecs::tick_stage::before_engine, assets);
    world.add_system<body_drive_system>(ecs::tick_stage::before_engine);
    world.add_system<body_air_system>(ecs::tick_stage::before_engine);
    world.add_system<body_pose_system>(ecs::tick_stage::before_engine);
    world.add_system<locomotion_system>(ecs::tick_stage::before_engine);
    world.add_system<equipment_system>(ecs::tick_stage::before_engine, assets);
    world.add_system<fighter_system>(ecs::tick_stage::before_engine, std::move(classes));
    world.add_system<item_system>(ecs::tick_stage::before_engine, std::move(items), character);
    world.add_system<outfit_system>(ecs::tick_stage::before_engine);
    world.add_system<interaction_system>(ecs::tick_stage::before_engine);
    world.add_system<ground_item_system>(ecs::tick_stage::before_engine, assets);
    world.add_system<chest_system>(ecs::tick_stage::before_engine, assets);
    world.add_system<loot_drop_system>(ecs::tick_stage::before_engine, std::move(loot));
    world.add_system<arrow_recovery_system>(ecs::tick_stage::before_engine);
    world.add_system<body_push_system>(ecs::tick_stage::after_engine);
    world.add_system<strike_system>(ecs::tick_stage::after_engine);
    world.add_system<projectile_system>(ecs::tick_stage::after_engine);
    world.add_system<combat_system>(ecs::tick_stage::after_engine);
    world.add_system<impact_system>(ecs::tick_stage::after_engine);
    world.add_system<resource_system>(ecs::tick_stage::after_engine);
    world.add_system<vfx_system>(ecs::tick_stage::after_engine, std::move(effects));

    auto& brains = world.system<brain_system>();
    brains.add_tactic(brain_behavior::melee, std::make_unique<melee_tactic>());
    brains.add_tactic(brain_behavior::ranged, std::make_unique<ranged_tactic>());

    auto& fighters = world.system<fighter_system>();
    fighters.add_move_set(world.system<sword_moves_system>().as_move_set());
    fighters.add_move_set(world.system<shield_moves_system>().as_move_set());
    fighters.add_move_set(world.system<bow_moves_system>().as_move_set());
    fighters.add_move_set(world.system<unarmed_moves_system>().as_move_set());
}

auto load_content(
    asset::asset_storage& assets, const item_catalog& items
) -> void {
    std::vector<std::string_view> named{
        humanoid_prefab, skeleton_recipe.body, skeleton_archer_recipe.body, arrow_prefab,
        ground_item_tuning{}.fallback_prefab,
    };
    for (const item_kind held : {item_kind::sword, item_kind::shield, item_kind::bow}) {
        named.push_back(held_prefab(held));
    }
    for (const item_template& kind : items.kinds()) {
        named.insert(named.end(), kind.looks.prefabs.begin(), kind.looks.prefabs.end());
        for (const showcase_part& part : kind.looks.showcase.parts) {
            named.push_back(part.prefab);
        }
    }
    std::ranges::sort(named);
    const auto repeated = std::ranges::unique(named);
    named.erase(repeated.begin(), repeated.end());
    for (const std::string_view name : named) {
        if (!name.empty() && assets.get_prefab(name) == nullptr) {
            assets.load_prefab(name, asset::asset_ref{std::format("prefabs/{}.vox", name)});
        }
    }
}

}  // namespace vw::game
