project(arena VERSION 0.1.0 LANGUAGES CXX)

find_package(imgui CONFIG REQUIRED)

add_executable(${PROJECT_NAME})
target_compile_definitions(${PROJECT_NAME} PRIVATE VW_APP_VERSION="${PROJECT_VERSION}")

target_sources(${PROJECT_NAME}
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/arena.cppm
    PRIVATE
        src/main.cpp
        src/app/arena_app.cpp
        src/app/model_memory_probe.cpp
        src/app/training_ground.cpp
        src/app/world_setup.cpp
        src/app/debug_hud.cpp
        src/app/shot.cpp
)

target_link_libraries(${PROJECT_NAME} PRIVATE vw_world_options vw_world vw_game_worldgen vw_gfx vw_gfx_window vw_world_content vw_game vw_game_client imgui::imgui)
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_23)
vw_use_std_module(${PROJECT_NAME})
vw_set_warnings(${PROJECT_NAME})

if (MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /bigobj)
endif()

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

include(shaders)
vw_setup_shaders(${PROJECT_NAME})

include(assets)
vw_setup_assets(${PROJECT_NAME})
