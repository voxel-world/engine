export module vw.game.client;
export import :input;
export import :control;
export import :camera;
export import :player;
export import :hud;
export import :hud.showcase;
export import :vfx;
export import :impact;
export import :debug;
import std;
import vw.world;
import vw.world.content;
import vw.game;
export namespace vw::client {
auto install_controls(ecs::world& world) -> void;
auto install_systems(
    ecs::world& world,
    ::vw::content::asset_storage& assets,
    game::item_catalog items        = {},
    vfx_catalog effects             = {},
    game::loot_catalog loot         = {},
    game::class_catalog classes     = {},
    game::character_rules character = {}
) -> void;
auto load_content(::vw::content::asset_storage& assets, const game::item_catalog& items) -> void;
}  // namespace vw::client
