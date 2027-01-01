add_library(vw_game_worldgen STATIC)
target_sources(vw_game_worldgen
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/worldgen/worldgen.cppm
            src/worldgen/terrain_palette.cppm
            src/worldgen/perlin_noise.cppm
            src/worldgen/terrain_biomes.cppm
            src/worldgen/region_map.cppm
            src/worldgen/trees.cppm
            src/worldgen/terrain_params.cppm
            src/worldgen/relief_noise.cppm
            src/worldgen/flora.cppm
            src/worldgen/overworld_tile_builder.cppm
            src/worldgen/cave_network.cppm
            src/worldgen/structure_planner.cppm
            src/worldgen/dungeon_layout.cppm
            src/worldgen/dungeon_builder.cppm
            src/worldgen/world_settings.cppm
            src/worldgen/world_options.cppm
            src/worldgen/overworld.cppm
            src/worldgen/terrain_settings.cppm
    PRIVATE
        src/worldgen/terrain_biomes.cpp
        src/worldgen/biome_plains.cpp
        src/worldgen/biome_hills.cpp
        src/worldgen/region_map.cpp
        src/worldgen/region_rings.cpp
        src/worldgen/trees.cpp
        src/worldgen/relief_noise.cpp
        src/worldgen/flora.cpp
        src/worldgen/overworld_tile_builder.cpp
        src/worldgen/cave_network.cpp
        src/worldgen/structure_planner.cpp
        src/worldgen/dungeon_layout.cpp
        src/worldgen/dungeon_builder.cpp
        src/worldgen/biome_landforms.cpp
        src/worldgen/overworld.cpp
        src/worldgen/terrain_settings.cpp
        src/worldgen/world_options.cpp
)
target_link_libraries(vw_game_worldgen PUBLIC vw_core vw_world_content vw_world)
target_compile_features(vw_game_worldgen PUBLIC cxx_std_23)
vw_use_std_module(vw_game_worldgen)
vw_set_warnings(vw_game_worldgen)

if(NOT VW_BUILD_GAME)
    return()
endif()

add_library(vw_game STATIC)
target_sources(vw_game
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/abilities/abilities.cppm
            src/brain/brain.cppm
            src/brain/melee.cppm
            src/brain/mind.cppm
            src/brain/path.cppm
            src/brain/ranged.cppm
            src/classes/classes.cppm
            src/combat/class_ability.cppm
            src/combat/impact.cppm
            src/combat/projectile.cppm
            src/combat/push.cppm
            src/combat/resource.cppm
            src/combat/rules.cppm
            src/combat/strike.cppm
            src/commands/commands.cppm
            src/control/control.cppm
            src/dice/dice.cppm
            src/drops/chest.cppm
            src/drops/drops.cppm
            src/drops/ground.cppm
            src/drops/loot_drop.cppm
            src/effects/effects.cppm
            src/equipment/equipment.cppm
            src/game.cppm
            src/humanoid/body.cppm
            src/humanoid/dodge.cppm
            src/humanoid/humanoid.cppm
            src/humanoid/stamina.cppm
            src/interaction/interaction.cppm
            src/items/items.cppm
            src/layers/layers.cppm
            src/loot/loot.cppm
            src/moves/arrow_recovery.cppm
            src/moves/bow.cppm
            src/moves/common.cppm
            src/moves/moves.cppm
            src/moves/shield.cppm
            src/moves/sword.cppm
            src/moves/table.cppm
            src/moves/unarmed.cppm
            src/outfit/inventory_actions.cppm
            src/outfit/outfit.cppm
            src/spawn/fighter.cppm
            src/spawn/surface_placement.cppm
    PRIVATE
        src/abilities/abilities.cpp
        src/brain/brain.cpp
        src/brain/crowd.cpp
        src/brain/legs.cpp
        src/brain/melee.cpp
        src/brain/path.cpp
        src/brain/ranged.cpp
        src/brain/reflexes.cpp
        src/brain/senses.cpp
        src/classes/classes.cpp
        src/combat/class_ability.cpp
        src/combat/impact.cpp
        src/combat/projectile.cpp
        src/combat/push.cpp
        src/combat/resource.cpp
        src/combat/rules.cpp
        src/combat/strike.cpp
        src/control/control.cpp
        src/dice/dice.cpp
        src/drops/chest.cpp
        src/drops/ground.cpp
        src/drops/loot_drop.cpp
        src/effects/effects.cpp
        src/equipment/equipment.cpp
        src/game.cpp
        src/humanoid/body.cpp
        src/humanoid/dodge.cpp
        src/humanoid/stamina.cpp
        src/interaction/interaction.cpp
        src/items/items.cpp
        src/loot/loot.cpp
        src/moves/arrow_recovery.cpp
        src/moves/bow.cpp
        src/moves/common.cpp
        src/moves/shield.cpp
        src/moves/sword.cpp
        src/moves/unarmed.cpp
        src/outfit/inventory_actions.cpp
        src/outfit/outfit.cpp
        src/spawn/fighter.cpp
        src/spawn/surface_placement.cpp
)

target_link_libraries(vw_game PUBLIC vw_core vw_world_content vw_world)
target_compile_features(vw_game PUBLIC cxx_std_23)
vw_use_std_module(vw_game)
vw_set_warnings(vw_game)

if(VW_BUILD_GFX AND VW_BUILD_GAME_CLIENT)
    add_library(vw_game_client STATIC)
    target_sources(vw_game_client
        PUBLIC
            FILE_SET CXX_MODULES BASE_DIRS src FILES
                src/client/camera/camera.cppm
                src/client/client.cppm
                src/client/control/control.cppm
                src/client/debug/debug.cppm
                src/client/hud/draw.cppm
                src/client/hud/hud.cppm
                src/client/hud/menus.cppm
                src/client/hud/screens.cppm
                src/client/hud/showcase.cppm
                src/client/hud/views.cppm
                src/client/impact/impact.cppm
                src/client/input/bindings_file.cppm
                src/client/input/input.cppm
                src/client/input/mapper.cppm
                src/client/player/player.cppm
                src/client/vfx/vfx.cppm
        PRIVATE
            src/client/camera/camera.cpp
            src/client/client.cpp
            src/client/control/control.cpp
            src/client/debug/debug.cpp
            src/client/hud/draw.cpp
            src/client/hud/inventory.cpp
            src/client/hud/menus.cpp
            src/client/hud/pickup.cpp
            src/client/hud/screens.cpp
            src/client/hud/showcase.cpp
            src/client/hud/views.cpp
            src/client/impact/impact.cpp
            src/client/input/bindings_file.cpp
            src/client/input/mapper.cpp
            src/client/player/player.cpp
            src/client/vfx/vfx.cpp
    )

    target_link_libraries(vw_game_client PUBLIC vw_game vw_gfx vw_gfx_window)
    target_compile_features(vw_game_client PUBLIC cxx_std_23)
    vw_use_std_module(vw_game_client)
    vw_set_warnings(vw_game_client)
endif()
