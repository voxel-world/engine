cmake_minimum_required(VERSION 4.0)

project(vw_engine VERSION 0.1.0 LANGUAGES CXX)

set(VW_ENGINE_VERSION "${PROJECT_VERSION}")
set(VW_ENGINE_BUILD_TYPE "${CMAKE_BUILD_TYPE}")
if(NOT VW_ENGINE_BUILD_TYPE)
    set(VW_ENGINE_BUILD_TYPE "Unspecified")
endif()
string(TOLOWER "${VW_ENGINE_BUILD_TYPE}" VW_ENGINE_BUILD_TYPE)

add_subdirectory(core)

target_compile_definitions(vw_core PRIVATE
    VW_ENGINE_VERSION="${VW_ENGINE_VERSION}"
    VW_ENGINE_BUILD_TYPE="${VW_ENGINE_BUILD_TYPE}"
)
add_subdirectory(runtime)
add_subdirectory(input)
add_subdirectory(asset)
add_subdirectory(net)
add_subdirectory(physics)
add_subdirectory(ecs)
add_subdirectory(world)
add_subdirectory(game)
add_subdirectory(ui)

if(NOT VW_BUILD_GFX)
    return()
endif()

add_subdirectory(platform)
add_subdirectory(gfx)

add_library(${PROJECT_NAME} INTERFACE)

target_compile_features(${PROJECT_NAME} INTERFACE cxx_std_23)

target_link_libraries(${PROJECT_NAME} INTERFACE
        vw_core
        vw_input
        vw_asset
        vw_net
        vw_physics
        vw_ecs
        vw_world
        vw_runtime
        vw_platform
        vw_gfx
)
