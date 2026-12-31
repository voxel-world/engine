cmake_minimum_required(VERSION 4.0)
project(voxelworld_apps)

set(vw_app_build_type "${CMAKE_BUILD_TYPE}")
if(NOT vw_app_build_type)
    set(vw_app_build_type "Unspecified")
endif()
string(TOLOWER "${vw_app_build_type}" vw_app_build_type)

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
