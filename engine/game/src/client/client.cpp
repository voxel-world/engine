module vw.game.client;
import std;
import vw.core;
import vw.world;
import vw.world.content;
import vw.game;
namespace vw::client {
auto install_controls(
    ecs::world& world
) -> void {
    world.add_system_before<local_control_system, game::control_system>(ecs::tick_stage::intent);
}
auto install_systems(
    ecs::world& world,
    ::vw::content::asset_storage& assets,
    game::item_catalog items,
    vfx_catalog effects,
    game::loot_catalog loot,
    game::class_catalog classes,
    game::character_rules character
) -> void {
    game::install_systems(
        world, assets, std::move(items), std::move(loot), std::move(classes), character
    );
    install_controls(world);
    world.add_system<presentation_impact_system>(ecs::tick_stage::react);
    world.add_system<vfx_system>(ecs::tick_stage::react, std::move(effects));
}
auto load_content(
    ::vw::content::asset_storage& assets, const game::item_catalog& items
) -> void {
    game::load_content(assets, items);
    for (const game::item_template& kind : items.kinds()) {
        for (const game::showcase_part& part : kind.looks.showcase.parts) {
            if (!part.prefab.empty() && assets.get_prefab(part.prefab) == nullptr) {
                assets.load_prefab(
                    part.prefab,
                    ::vw::content::asset_ref{std::format("prefabs/{}.vox", part.prefab)}
                );
            }
        }
    }
}
}  // namespace vw::client
