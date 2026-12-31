cmake_minimum_required(VERSION 4.0)
project(voxelworld_apps)

set(vw_app_build_type "${CMAKE_BUILD_TYPE}")
if(NOT vw_app_build_type)
    set(vw_app_build_type "Unspecified")
endif()
string(TOLOWER "${vw_app_build_type}" vw_app_build_type)

add_library(vw_world_options STATIC)
target_sources(vw_world_options
    PUBLIC FILE_SET CXX_MODULES BASE_DIRS shared/src FILES shared/src/world_options.cppm
    PRIVATE shared/src/world_options.cpp
)
target_link_libraries(vw_world_options PUBLIC vw_game_worldgen)
target_compile_features(vw_world_options PUBLIC cxx_std_23)
vw_use_std_module(vw_world_options)
vw_set_warnings(vw_world_options)

add_subdirectory(atlas)

if(VW_BUILD_GFX)
    add_subdirectory(testbed)
    add_subdirectory(sculptor)
    if(TARGET vw_game_client)
        add_subdirectory(arena)
    endif()

    foreach(vw_app IN ITEMS testbed arena sculptor)
        if(TARGET ${vw_app})
            target_compile_definitions(${vw_app} PRIVATE VW_APP_BUILD_TYPE="${vw_app_build_type}")
        endif()
    endforeach()
endif()
