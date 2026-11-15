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
add_subdirectory(world)

if(VW_BUILD_GFX)
    add_subdirectory(gfx)
endif()

if(VW_BUILD_GAME)
    add_subdirectory(game)
endif()
