project(testbed VERSION 0.1.0 LANGUAGES CXX)

find_package(imgui CONFIG REQUIRED)

add_executable(${PROJECT_NAME})
target_compile_definitions(${PROJECT_NAME} PRIVATE VW_APP_VERSION="${PROJECT_VERSION}")

target_sources(${PROJECT_NAME}
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/testbed.cppm
            src/creative.cppm
            src/args.cppm
            src/scene.cppm
            src/camera.cppm
            src/cameras.cppm
            src/probes/pipeline.cppm
            src/probes/streaming.cppm
            src/landmarks/landmarks.cppm
            src/app.cppm
            src/scenes.cppm
            src/scenes/terrain.cppm
            src/scenes/voxel_edits.cppm
            src/scenes/falling_cells.cppm
            src/scenes/lamp_edits.cppm
            src/scenes/standing_lights.cppm
            src/scenes/model_dormancy.cppm
            src/scenes/particle_storm.cppm
            src/scenes/lod_probe.cppm
            src/scenes/animated_crowd.cppm
            src/scenes/physics_pile.cppm
            src/scenes/terrain_lab.cppm
            src/scenes/visual_bounds.cppm
            src/scenes/corridors.cppm
            src/scenes/lit_corridor.cppm
            src/scenes/torches.cppm
            src/scenes/turning_model.cppm
    PRIVATE
        src/main.cpp
        src/creative.cpp
        src/cameras.cpp
        src/scenes.cpp
        src/probes/pipeline.cpp
        src/probes/streaming.cpp
        src/app/app.cpp
        src/app/world_setup.cpp
        src/landmarks/landmarks.cpp
        src/app/daynight.cpp
        src/app/editing.cpp
        src/app/ui.cpp
        src/scenes/voxel_edits.cpp
        src/scenes/falling_cells.cpp
        src/scenes/lamp_edits.cpp
        src/scenes/standing_lights.cpp
        src/scenes/model_dormancy.cpp
        src/scenes/particle_storm.cpp
        src/scenes/lod_probe.cpp
        src/scenes/animated_crowd.cpp
        src/scenes/physics_pile.cpp
        src/scenes/terrain_lab.cpp
        src/scenes/visual_bounds.cpp
        src/scenes/corridors.cpp
        src/scenes/lit_corridor.cpp
        src/scenes/torches.cpp
        src/scenes/torch_sides.cpp
        src/scenes/turning_model.cpp
)

target_link_libraries(${PROJECT_NAME} PRIVATE vw_world vw_game_worldgen vw_gfx vw_gfx_window vw_world_content imgui::imgui)
target_compile_definitions(${PROJECT_NAME} PRIVATE VW_TESTBED_ASSET_ROOT="${CMAKE_SOURCE_DIR}/assets")
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_23)
vw_use_std_module(${PROJECT_NAME})
vw_set_warnings(${PROJECT_NAME})

if (MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /bigobj)
endif()

include(shaders)
vw_setup_shaders(${PROJECT_NAME})

option(VW_ALLOC_PROBE "Count and time every heap allocation in testbed" OFF)
if(VW_ALLOC_PROBE)
    target_sources(${PROJECT_NAME} PRIVATE src/alloc_probe.cpp)
endif()
