cmake_minimum_required(VERSION 4.0)
project(voxelworld_tests)

find_package(Catch2 3 CONFIG QUIET)

if(NOT Catch2_FOUND)
    include(FetchContent)
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.15.3
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
endif()

include(CTest)
include(Catch)

add_executable(core_tests
    core/types.test.cpp
    core/cube.test.cpp
    core/voxels.test.cpp
    core/color.test.cpp
    core/files.test.cpp
    core/vec2.test.cpp
    core/vec3.test.cpp
    core/vec4.test.cpp
    core/quat.test.cpp
    core/mat4.test.cpp
    core/math.test.cpp
    core/transform.test.cpp
    core/log.test.cpp
    core/latency.test.cpp
    core/frame_budget.test.cpp
    core/build_info.test.cpp
    core/json.test.cpp
    core/json_suite.test.cpp
)

target_compile_definitions(core_tests PRIVATE
    VW_JSON_SUITE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data/json_test_suite/test_parsing"
)

target_link_libraries(core_tests PRIVATE
    vw_core
    Catch2::Catch2WithMain
)

target_compile_features(core_tests PRIVATE cxx_std_23)
vw_use_std_module(core_tests)

catch_discover_tests(core_tests)

add_executable(input_tests input/input.test.cpp)
target_link_libraries(input_tests PRIVATE vw_input Catch2::Catch2WithMain)
target_compile_features(input_tests PRIVATE cxx_std_23)
vw_use_std_module(input_tests)
catch_discover_tests(input_tests)

add_executable(runtime_tests
    runtime/jobs.test.cpp
    runtime/engine.test.cpp
)
target_link_libraries(runtime_tests PRIVATE vw_runtime Catch2::Catch2WithMain)
target_compile_features(runtime_tests PRIVATE cxx_std_23)
vw_use_std_module(runtime_tests)
catch_discover_tests(runtime_tests)

add_executable(asset_tests
    asset/light_field.test.cpp
    asset/file_io.test.cpp
    asset/page_pool.test.cpp
    asset/page_format.test.cpp
    asset/model_store.test.cpp
    asset/model_access.test.cpp
    asset/model_emitters.test.cpp
    asset/model_materials.test.cpp
    asset/model_states.test.cpp
    asset/model_fill.test.cpp
    asset/occupancy_bricks.test.cpp
    asset/model_edit.test.cpp
    asset/model_trim.test.cpp
    asset/model_reorient.test.cpp
    asset/model_clip.test.cpp
    asset/model_rewrite.test.cpp
    asset/animation_fsm.test.cpp
    asset/animation_events.test.cpp
    asset/animation_edit.test.cpp
    asset/voxf_format.test.cpp
    asset/voxf_problems.test.cpp
    asset/asset_ref.test.cpp
    asset/model_library.test.cpp
    asset/serial.test.cpp
    asset/skeleton.test.cpp
    asset/undead.test.cpp
    asset/armor.test.cpp
)

target_link_libraries(asset_tests PRIVATE
    vw_core
    vw_asset
    Catch2::Catch2WithMain
)

target_compile_definitions(asset_tests PRIVATE
    VW_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

target_compile_features(asset_tests PRIVATE cxx_std_23)
vw_use_std_module(asset_tests)

catch_discover_tests(asset_tests)

add_executable(model_store_bench asset/model_store_bench.cpp)
target_link_libraries(model_store_bench PRIVATE vw_core vw_asset)
target_compile_features(model_store_bench PRIVATE cxx_std_23)
vw_use_std_module(model_store_bench)

add_executable(net_tests
    net/endpoint.test.cpp
    net/socket.test.cpp
    net/http.test.cpp
)

target_link_libraries(net_tests PRIVATE
    vw_core
    vw_net
    Catch2::Catch2WithMain
)

target_compile_features(net_tests PRIVATE cxx_std_23)
vw_use_std_module(net_tests)

catch_discover_tests(net_tests)

add_executable(physics_tests
    physics/collision_filter.test.cpp
    physics/geometry.test.cpp
    physics/voxels.test.cpp
    physics/clock.test.cpp
    physics/space.test.cpp
    physics/body_state.test.cpp
    physics/contact.test.cpp
    physics/solver.test.cpp
    physics/footing.test.cpp
    physics/walker.test.cpp
)

target_link_libraries(physics_tests PRIVATE
    vw_core
    vw_physics
    Catch2::Catch2WithMain
)

target_compile_features(physics_tests PRIVATE cxx_std_23)
vw_use_std_module(physics_tests)

catch_discover_tests(physics_tests)

add_executable(ecs_tests
    ecs/entity_pool.test.cpp
    ecs/component_pool.test.cpp
    ecs/registry.test.cpp
    ecs/dormancy.test.cpp
    ecs/socket.test.cpp
    ecs/animation_layer.test.cpp
)

target_link_libraries(ecs_tests PRIVATE
    vw_core
    vw_asset
    vw_ecs
    vw_world
    Catch2::Catch2WithMain
)

target_compile_features(ecs_tests PRIVATE cxx_std_23)
vw_use_std_module(ecs_tests)

catch_discover_tests(ecs_tests)

add_executable(world_tests
    world/coord_map.test.cpp
    world/chunk_storage.test.cpp
    world/file_io.test.cpp
    world/headless.test.cpp
    world/dormancy.test.cpp
    world/moving_dormancy.test.cpp
    world/extension.test.cpp
    world/tick_events.test.cpp
    world/hierarchy.test.cpp
    world/shown.test.cpp
    world/column_staging.test.cpp
    world/occupancy_log.test.cpp
    world/surface.test.cpp
    world/cover.test.cpp
    world/placement_cover.test.cpp
    world/grass_tuft.test.cpp
    world/trees.test.cpp
    world/terrain_step.test.cpp
    world/lod_levels.test.cpp
    world/sky_light.test.cpp
    world/emission.test.cpp
    world/block_light.test.cpp
    world/caves.test.cpp
    world/chunk_links.test.cpp
    world/chunk_walk.test.cpp
    world/cave_culling.test.cpp
    world/scene_serial.test.cpp
    world/component_codec.test.cpp
    world/collider.test.cpp
    world/collision_catalog.test.cpp
    world/collision_bootstrap.test.cpp
    world/model_bounds.test.cpp
    world/model_gateway.test.cpp
    world/world_grid_component.test.cpp
    world/world_edit.test.cpp
    world/fixture_transaction.test.cpp
    world/simulation_boundary.test.cpp
    world/blob_shadow.test.cpp
    world/fixture.test.cpp
    world/structure.test.cpp
    world/variant.test.cpp
    world/variant_subtree.test.cpp
    world/rig.test.cpp
    world/particle.test.cpp
    world/grid_voxels.test.cpp
)

target_link_libraries(world_tests PRIVATE
    vw_core
    vw_asset
    vw_physics
    vw_ecs
    vw_world
    Catch2::Catch2WithMain
)

target_compile_definitions(world_tests PRIVATE
    VW_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

target_compile_features(world_tests PRIVATE cxx_std_23)
vw_use_std_module(world_tests)

catch_discover_tests(world_tests)

add_executable(game_tests
    game/surface_placement.test.cpp
    game/input.test.cpp
    game/tick.test.cpp
    game/dice.test.cpp
    game/input_bindings.test.cpp
    game/player.test.cpp
    game/undead.test.cpp
    game/jump.test.cpp
    game/body_push.test.cpp
    game/bow.test.cpp
    game/projectile.test.cpp
    game/sword.test.cpp
    game/hud.test.cpp
    game/items.test.cpp
    game/loot.test.cpp
    game/outfit.test.cpp
    game/drops.test.cpp
    game/showcase.test.cpp
    game/effects.test.cpp
    game/vfx.test.cpp
    game/fsm_triggers.test.cpp
    game/third_person_camera.test.cpp
)

target_link_libraries(game_tests PRIVATE
    vw_core
    vw_asset
    vw_ecs
    vw_world
    vw_game
    vw_ui
    Catch2::Catch2WithMain
)

target_compile_definitions(game_tests PRIVATE
    VW_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

target_compile_features(game_tests PRIVATE cxx_std_23)
vw_use_std_module(game_tests)

catch_discover_tests(game_tests)

add_executable(ui_tests
    ui/canvas.test.cpp
    ui/text.test.cpp
    ui/menu.test.cpp
)

target_link_libraries(ui_tests PRIVATE
    vw_core
    vw_ui
    Catch2::Catch2WithMain
)

target_compile_definitions(ui_tests PRIVATE
    VW_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

target_compile_features(ui_tests PRIVATE cxx_std_23)
vw_use_std_module(ui_tests)

catch_discover_tests(ui_tests)

if(VW_BUILD_GFX)
    add_executable(gfx_tests
        gfx/voxel_state.test.cpp
        gfx/cluster_grid.test.cpp
        gfx/occupancy_march.test.cpp
        gfx/occupancy_bricks.test.cpp
        gfx/mesher.test.cpp
        gfx/occlusion.test.cpp
        gfx/mesh_pool.test.cpp
        gfx/dormancy.test.cpp
        gfx/camera.test.cpp
        gfx/image.test.cpp
        gfx/tonemap.test.cpp
        gfx/cull_rings.test.cpp
    )

    target_link_libraries(gfx_tests PRIVATE
        vw_core
        vw_asset
        vw_ecs
        vw_world
        vw_gfx
        Catch2::Catch2WithMain
    )

    target_compile_features(gfx_tests PRIVATE cxx_std_23)
    vw_use_std_module(gfx_tests)

    catch_discover_tests(gfx_tests)
endif()

add_executable(view_bench ecs/view_bench.cpp)
target_link_libraries(view_bench PRIVATE vw_core vw_ecs)
target_compile_features(view_bench PRIVATE cxx_std_23)
vw_use_std_module(view_bench)

add_executable(physics_bench world/physics_bench.cpp)
target_link_libraries(physics_bench PRIVATE vw_core vw_asset vw_physics vw_ecs vw_world)
target_compile_features(physics_bench PRIVATE cxx_std_23)
vw_use_std_module(physics_bench)

if(TARGET vw_gfx)
    add_executable(mesh_bench gfx/mesh_bench.cpp)
    target_link_libraries(mesh_bench PRIVATE vw_core vw_asset vw_ecs vw_world vw_gfx)
    target_compile_features(mesh_bench PRIVATE cxx_std_23)
    vw_use_std_module(mesh_bench)
endif()
