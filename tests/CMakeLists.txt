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

set(VCPKG_APPLOCAL_DEPS OFF)
set(CMAKE_CATCH_DISCOVER_TESTS_DISCOVERY_MODE PRE_TEST)

set(vw_test_runtime_dlls "")
if(WIN32 AND DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
    set(vw_vcpkg_bin "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(vw_vcpkg_bin "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/debug/bin")
    endif()
    file(GLOB vw_vcpkg_dlls CONFIGURE_DEPENDS "${vw_vcpkg_bin}/*.dll")
    foreach(dll IN LISTS vw_vcpkg_dlls)
        get_filename_component(name "${dll}" NAME)
        list(APPEND vw_test_runtime_dlls "${CMAKE_CURRENT_BINARY_DIR}/${name}")
    endforeach()
    if(vw_vcpkg_dlls)
        add_custom_command(
            OUTPUT ${vw_test_runtime_dlls}
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${vw_vcpkg_dlls} "${CMAKE_CURRENT_BINARY_DIR}"
            DEPENDS ${vw_vcpkg_dlls}
            VERBATIM
        )
    endif()
endif()
add_custom_target(vw_test_runtime DEPENDS ${vw_test_runtime_dlls})

add_library(vw_testing STATIC)
target_sources(vw_testing
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS support FILES
            support/testing.cppm
            support/ground.cppm
            support/prefabs.cppm
            support/waiting.cppm
            support/prepared.cppm
    PRIVATE
        support/ground.cpp
        support/prefabs.cpp
        support/prepared.cpp
)
set(VW_PREPARED_WORLDS_DIR "${CMAKE_CURRENT_BINARY_DIR}/prepared")
target_compile_definitions(vw_testing PRIVATE VW_PREPARED_WORLDS_DIR="${VW_PREPARED_WORLDS_DIR}")
target_link_libraries(vw_testing PUBLIC vw_core vw_world_content vw_world vw_game_worldgen vw_testing_scratch)
target_compile_features(vw_testing PUBLIC cxx_std_23)
vw_use_std_module(vw_testing)
vw_set_warnings(vw_testing)

add_executable(prepare_worlds support/prepare_worlds.cpp)
target_link_libraries(prepare_worlds PRIVATE vw_core vw_testing)
target_compile_features(prepare_worlds PRIVATE cxx_std_23)
vw_use_std_module(prepare_worlds)
vw_set_warnings(prepare_worlds)
add_test(NAME prepare_worlds COMMAND prepare_worlds "${VW_PREPARED_WORLDS_DIR}")
set_tests_properties(prepare_worlds PROPERTIES FIXTURES_SETUP prepared_worlds LABELS world)

add_library(vw_testing_scratch STATIC)
target_sources(vw_testing_scratch
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS support FILES
            support/scratch.cppm
)
target_link_libraries(vw_testing_scratch PUBLIC vw_core)
target_compile_features(vw_testing_scratch PUBLIC cxx_std_23)
vw_use_std_module(vw_testing_scratch)
vw_set_warnings(vw_testing_scratch)

add_executable(core_tests
    core/types.test.cpp
    core/cube.test.cpp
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
    vw_testing_scratch
    Catch2::Catch2WithMain
)

target_compile_features(core_tests PRIVATE cxx_std_23)
vw_use_std_module(core_tests)

catch_discover_tests(core_tests)

add_executable(core_task_tests
    core/tasks/task_executor.test.cpp
    core/tasks/executor_lifetime.test.cpp
)
target_link_libraries(core_task_tests PRIVATE vw_core Catch2::Catch2WithMain)
target_compile_features(core_task_tests PRIVATE cxx_std_23)
vw_use_std_module(core_task_tests)
catch_discover_tests(core_task_tests)

add_executable(core_data_tests
    core/model/page_pool.test.cpp
    core/model/page_format.test.cpp
    core/model/page_dictionary.test.cpp
    core/model/model_store.test.cpp
    core/model/model_emitters.test.cpp
    core/model/model_materials.test.cpp
    core/model/model_states.test.cpp
    core/model/occupancy_bricks.test.cpp
    core/model/model_edit.test.cpp
    core/model/model_trim.test.cpp
    core/model/model_reorient.test.cpp
    core/model/model_clip.test.cpp
    core/model/model_rewrite.test.cpp
    core/animation/animation_fsm.test.cpp
    core/animation/animation_events.test.cpp
    core/animation/animation_edit.test.cpp
    core/voxel/voxel_catalog.test.cpp
    core/model/resource_boundary.test.cpp
)
target_sources(core_data_tests
    PRIVATE
        FILE_SET CXX_MODULES BASE_DIRS "${CMAKE_SOURCE_DIR}/apps/sculptor/src" FILES
            "${CMAKE_SOURCE_DIR}/apps/sculptor/src/clipboard.cppm"
    PRIVATE
        "${CMAKE_SOURCE_DIR}/apps/sculptor/src/clipboard.cpp"
)
target_link_libraries(core_data_tests PRIVATE vw_core Catch2::Catch2WithMain)
target_compile_features(core_data_tests PRIVATE cxx_std_23)
vw_use_std_module(core_data_tests)
catch_discover_tests(core_data_tests)


add_executable(content_tests
    world/content/light_field.test.cpp
    world/content/file_io.test.cpp
    world/content/model_access.test.cpp
    world/content/model_fill.test.cpp
    world/content/voxf_format.test.cpp
    world/content/voxf_problems.test.cpp
    world/content/asset_ref.test.cpp
    world/content/model_library.test.cpp
    world/content/serial.test.cpp
    world/content/skeleton.test.cpp
    world/content/armor.test.cpp
    world/storage/chunk_codec.test.cpp
    world/storage/tile_file.test.cpp
    world/storage/world_store.test.cpp
)

target_link_libraries(content_tests PRIVATE
    vw_core
    vw_world_content
    vw_testing_scratch
    Catch2::Catch2WithMain
)

target_compile_definitions(content_tests PRIVATE
    VW_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

target_compile_features(content_tests PRIVATE cxx_std_23)
vw_use_std_module(content_tests)

catch_discover_tests(content_tests)

add_executable(model_store_bench core/model/model_store_bench.cpp)
target_link_libraries(model_store_bench PRIVATE vw_core)
target_compile_features(model_store_bench PRIVATE cxx_std_23)
vw_use_std_module(model_store_bench)

if(VW_BUILD_NET)
add_executable(net_tests
    core/net/endpoint.test.cpp
    core/net/socket.test.cpp
    core/net/http.test.cpp
)

target_link_libraries(net_tests PRIVATE
    vw_core
    vw_core_net
    Catch2::Catch2WithMain
)

target_compile_features(net_tests PRIVATE cxx_std_23)
vw_use_std_module(net_tests)

catch_discover_tests(net_tests)

endif()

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
    vw_world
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
    vw_world_content
    vw_world
    Catch2::Catch2WithMain
)

target_compile_features(ecs_tests PRIVATE cxx_std_23)
vw_use_std_module(ecs_tests)

catch_discover_tests(ecs_tests)

add_executable(world_tests
    world/cell_simulation.test.cpp
    world/cell_simulation_persistence.test.cpp
    world/generation_queue.test.cpp
    world/residency.test.cpp
    world/storage/world_persistence.test.cpp
    world/storage/stored_fixtures.test.cpp
    world/coord_map.test.cpp
    world/chunk_storage.test.cpp
    world/file_io.test.cpp
    world/headless.test.cpp
    world/dormancy.test.cpp
    world/moving_dormancy.test.cpp
    world/application_composition.test.cpp
    world/extension.test.cpp
    world/tick_events.test.cpp
    world/hierarchy.test.cpp
    world/shown.test.cpp
    world/world_streaming.test.cpp
    world/occupancy_log.test.cpp
    world/placement_cover.test.cpp
    world/grass_tuft.test.cpp
    world/sky_light.test.cpp
    world/emission.test.cpp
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
    world/fixture.test.cpp
    world/structure.test.cpp
    world/variant.test.cpp
    world/variant_subtree.test.cpp
    world/rig.test.cpp
    world/grid_voxels.test.cpp
    support/testing.test.cpp
)

target_link_libraries(world_tests PRIVATE
    vw_core
    vw_world_content
    vw_world
    vw_testing
    vw_testing_scratch
    Catch2::Catch2WithMain
)

target_compile_definitions(world_tests PRIVATE
    VW_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

target_compile_features(world_tests PRIVATE cxx_std_23)
vw_use_std_module(world_tests)

catch_discover_tests(world_tests PROPERTIES FIXTURES_REQUIRED prepared_worlds LABELS world)

add_executable(testbed_tests testbed/creative.test.cpp)
target_sources(testbed_tests
    PRIVATE
        FILE_SET CXX_MODULES BASE_DIRS "${CMAKE_SOURCE_DIR}/apps/testbed/src" FILES
            "${CMAKE_SOURCE_DIR}/apps/testbed/src/creative.cppm"
    PRIVATE
        "${CMAKE_SOURCE_DIR}/apps/testbed/src/creative.cpp"
)
target_link_libraries(testbed_tests PRIVATE vw_core vw_world Catch2::Catch2WithMain)
target_compile_features(testbed_tests PRIVATE cxx_std_23)
vw_use_std_module(testbed_tests)
vw_set_warnings(testbed_tests)
catch_discover_tests(testbed_tests)

add_executable(worldgen_tests
    game/worldgen/biomes.test.cpp
    game/worldgen/structures.test.cpp
    game/worldgen/caves.test.cpp
    game/worldgen/cover.test.cpp
    game/worldgen/regions.test.cpp
    game/worldgen/surface.test.cpp
    game/worldgen/terrain_step.test.cpp
    game/worldgen/trees.test.cpp
)

target_link_libraries(worldgen_tests PRIVATE
    vw_core
    vw_world_content
    vw_world
    vw_game_worldgen
    vw_testing
    vw_testing_scratch
    Catch2::Catch2WithMain
)

target_compile_definitions(worldgen_tests PRIVATE
    VW_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

target_compile_features(worldgen_tests PRIVATE cxx_std_23)
vw_use_std_module(worldgen_tests)

catch_discover_tests(worldgen_tests)

if(VW_BUILD_GAME)
add_executable(game_tests
    game/body_push.test.cpp
    game/commands.test.cpp
    game/dice.test.cpp
    game/effects.test.cpp
    game/fsm_triggers.test.cpp
    game/items.test.cpp
    game/chest_state.test.cpp
    game/loot.test.cpp
    game/simulation.test.cpp
    game/projectile.test.cpp
    game/surface_placement.test.cpp
    game/undead.test.cpp
)

target_link_libraries(game_tests PRIVATE
    vw_core
    vw_world_content
    vw_world
    vw_game
    vw_testing
    Catch2::Catch2WithMain
)

target_compile_definitions(game_tests PRIVATE
    VW_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

target_compile_features(game_tests PRIVATE cxx_std_23)
vw_use_std_module(game_tests)

catch_discover_tests(game_tests)

endif()

if(VW_BUILD_GFX)
    if(TARGET vw_game_client)
    add_executable(game_client_tests
        game/client/bow.test.cpp
        game/client/drops.test.cpp
        game/client/effects.test.cpp
        game/client/hud.test.cpp
        game/client/input.test.cpp
        game/client/input_bindings.test.cpp
        game/client/jump.test.cpp
        game/client/outfit.test.cpp
        game/client/player.test.cpp
        game/client/showcase.test.cpp
        game/client/sword.test.cpp
        game/client/third_person_camera.test.cpp
        game/client/tick.test.cpp
        game/client/vfx.test.cpp
    )
    target_link_libraries(game_client_tests PRIVATE vw_game_client vw_testing Catch2::Catch2WithMain)
    target_compile_definitions(game_client_tests PRIVATE VW_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets")
    target_compile_features(game_client_tests PRIVATE cxx_std_23)
    vw_use_std_module(game_client_tests)
    catch_discover_tests(game_client_tests)

    endif()

    add_executable(particle_bench gfx/particle_bench.cpp)
    target_link_libraries(particle_bench PRIVATE vw_gfx vw_game_worldgen vw_testing)
    target_compile_features(particle_bench PRIVATE cxx_std_23)
    vw_use_std_module(particle_bench)

    add_executable(window_tests gfx/input/input.test.cpp)
    target_link_libraries(window_tests PRIVATE vw_gfx_window Catch2::Catch2WithMain)
    target_compile_features(window_tests PRIVATE cxx_std_23)
    vw_use_std_module(window_tests)
    catch_discover_tests(window_tests)
    add_executable(ui_tests
        ui/canvas.test.cpp
        ui/text.test.cpp
        ui/menu.test.cpp
    )

    target_link_libraries(ui_tests PRIVATE
        vw_core
        vw_gfx
        Catch2::Catch2WithMain
    )

    target_compile_definitions(ui_tests PRIVATE
        VW_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
    )

    target_compile_features(ui_tests PRIVATE cxx_std_23)
    vw_use_std_module(ui_tests)

    catch_discover_tests(ui_tests)
    add_executable(gfx_tests
        gfx/lod_levels.test.cpp
        gfx/particle.test.cpp
        gfx/voxel_state.test.cpp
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
        gfx/frame_graph.test.cpp
        gfx/gbuffer.test.cpp
        gfx/motion_ledger.test.cpp
        gfx/temporal_aa.test.cpp
        gfx/sky.test.cpp
        gfx/voxel_rays.test.cpp
        gfx/model_ray_set.test.cpp
        gfx/cell_instances.test.cpp
        gfx/point_light_set.test.cpp
        gfx/light_map.test.cpp
        gfx/surface_light.test.cpp
    )

    target_link_libraries(gfx_tests PRIVATE
        vw_core
        vw_world_content
        vw_world
        vw_game_worldgen
        vw_gfx
        vw_testing
        Catch2::Catch2WithMain
    )

    target_compile_features(gfx_tests PRIVATE cxx_std_23)
    target_compile_definitions(gfx_tests PRIVATE VW_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets")
    vw_use_std_module(gfx_tests)

    catch_discover_tests(gfx_tests)
endif()

if(TARGET vw_atlas)
    add_executable(atlas_tests atlas/map.test.cpp)
    target_link_libraries(atlas_tests PRIVATE vw_atlas Catch2::Catch2WithMain)
    target_compile_features(atlas_tests PRIVATE cxx_std_23)
    vw_use_std_module(atlas_tests)
    catch_discover_tests(atlas_tests)
endif()

add_executable(view_bench ecs/view_bench.cpp)
target_link_libraries(view_bench PRIVATE vw_core vw_world)
target_compile_features(view_bench PRIVATE cxx_std_23)
vw_use_std_module(view_bench)

add_executable(physics_bench world/physics_bench.cpp)
target_link_libraries(physics_bench PRIVATE vw_core vw_world_content vw_world vw_game_worldgen vw_testing)
target_compile_features(physics_bench PRIVATE cxx_std_23)
vw_use_std_module(physics_bench)

if(TARGET vw_gfx)
    add_executable(mesh_bench gfx/mesh_bench.cpp)
    target_link_libraries(mesh_bench PRIVATE vw_core vw_world_content vw_world vw_game_worldgen vw_gfx vw_testing)
    target_compile_features(mesh_bench PRIVATE cxx_std_23)
    vw_use_std_module(mesh_bench)
endif()

get_property(vw_test_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(target IN LISTS vw_test_targets)
    get_target_property(kind ${target} TYPE)
    if(kind STREQUAL "EXECUTABLE")
        add_dependencies(${target} vw_test_runtime)
    endif()
endforeach()
