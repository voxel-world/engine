add_library(vw_game STATIC)

target_sources(vw_game
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/game.cppm
            src/input/input.cppm
            src/input/mapper.cppm
            src/input/bindings_file.cppm
            src/control/control.cppm
            src/humanoid/humanoid.cppm
            src/humanoid/body.cppm
            src/humanoid/dodge.cppm
            src/equipment/equipment.cppm
            src/items/items.cppm
            src/outfit/outfit.cppm
            src/moves/moves.cppm
            src/moves/table.cppm
            src/moves/sword.cppm
            src/moves/shield.cppm
            src/moves/bow.cppm
            src/moves/unarmed.cppm
            src/combat/strike.cppm
            src/combat/rules.cppm
            src/combat/projectile.cppm
            src/combat/impact.cppm
            src/combat/resource.cppm
            src/combat/effects.cppm
            src/spawn/surface_placement.cppm
            src/spawn/fighter.cppm
            src/brain/path.cppm
            src/brain/brain.cppm
            src/hud/showcase.cppm
            src/hud/hud.cppm
    PRIVATE
        src/game.cpp
        src/input/mapper.cpp
        src/input/bindings_file.cpp
        src/control/control.cpp
        src/humanoid/body.cpp
        src/humanoid/dodge.cpp
        src/equipment/equipment.cpp
        src/items/items.cpp
        src/outfit/outfit.cpp
        src/moves/sword.cpp
        src/moves/shield.cpp
        src/moves/bow.cpp
        src/moves/unarmed.cpp
        src/combat/strike.cpp
        src/combat/rules.cpp
        src/combat/projectile.cpp
        src/combat/impact.cpp
        src/combat/resource.cpp
        src/combat/effects.cpp
        src/spawn/surface_placement.cpp
        src/spawn/fighter.cpp
        src/brain/path.cpp
        src/brain/brain.cpp
        src/hud/hud.cpp
        src/hud/inventory.cpp
        src/hud/showcase.cpp
)

target_link_libraries(vw_game PUBLIC vw_core vw_asset vw_ecs vw_world vw_ui)
target_compile_features(vw_game PUBLIC cxx_std_23)
vw_use_std_module(vw_game)
vw_set_warnings(vw_game)
