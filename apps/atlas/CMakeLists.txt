add_library(vw_atlas STATIC)
target_sources(vw_atlas
    PUBLIC FILE_SET CXX_MODULES BASE_DIRS src FILES src/map.cppm
    PRIVATE src/map.cpp src/render.cpp src/options.cpp
)
target_link_libraries(vw_atlas PUBLIC vw_game_worldgen vw_gfx_image)
target_compile_definitions(vw_atlas PRIVATE VW_ATLAS_SETTINGS="${CMAKE_SOURCE_DIR}/assets/data/world_gen.json")
target_compile_features(vw_atlas PUBLIC cxx_std_23)
vw_use_std_module(vw_atlas)
vw_set_warnings(vw_atlas)

add_executable(atlas src/main.cpp)
target_link_libraries(atlas PRIVATE vw_atlas)
target_compile_features(atlas PRIVATE cxx_std_23)
vw_use_std_module(atlas)
vw_set_warnings(atlas)

if(VW_BUILD_GFX)
    find_package(imgui CONFIG REQUIRED)
    target_sources(atlas
        PRIVATE FILE_SET CXX_MODULES BASE_DIRS src FILES src/window.cppm
        PRIVATE src/window.cpp src/generation.cpp
    )
    target_compile_definitions(atlas PRIVATE VW_ATLAS_WINDOW)
    target_link_libraries(atlas PRIVATE vw_gfx vw_gfx_window imgui::imgui)
    include(shaders)
    vw_setup_shaders(atlas)
endif()
