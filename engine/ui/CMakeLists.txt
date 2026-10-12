add_library(vw_ui STATIC)

target_sources(vw_ui
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/ui.cppm
            src/layout/layout.cppm
            src/atlas/atlas.cppm
            src/font/font.cppm
            src/text/text.cppm
            src/canvas/canvas.cppm
            src/menu/menu.cppm
    PRIVATE
        src/layout/layout.cpp
        src/atlas/atlas.cpp
        src/font/font.cpp
        src/text/text.cpp
        src/canvas/canvas.cpp
        src/menu/menu.cpp
)

target_link_libraries(vw_ui PUBLIC vw_core)
target_compile_features(vw_ui PUBLIC cxx_std_23)
vw_use_std_module(vw_ui)
vw_set_warnings(vw_ui)
