export module vw.game;

export import :layers;
export import :input;
export import :control;
export import :effects;
export import :humanoid;
export import :equipment;
export import :dice;
export import :items;
export import :loot;
export import :outfit;
export import :interaction;
export import :drops;
export import :outfit.inventory_actions;
export import :moves;
export import :combat.strike;
export import :combat.rules;
export import :combat.projectile;
export import :combat.impact;
export import :combat.push;
export import :combat.resource;
export import :combat.class_ability;
export import :abilities;
export import :spawn.surface_placement;
export import :spawn.fighter;
export import :brain;
export import :classes;
export import :vfx;
export import :hud.showcase;
export import :hud;
export import :camera;
export import :player;
export import :debug;

import vw.asset;
import vw.world;

export namespace vw::game {

// см. docs/architecture/game-combat.md#игра-и-бой
auto install_systems(
    ecs::world& world, asset::asset_storage& assets, item_catalog items = {}, vfx_catalog effects = {},
    loot_catalog loot = {}, class_catalog classes = {}, character_rules character = {}
) -> void;

// см. docs/architecture/game-combat.md#игра-и-бой
auto load_content(asset::asset_storage& assets, const item_catalog& items) -> void;

}  // namespace vw::game
