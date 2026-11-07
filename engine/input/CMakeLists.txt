add_library(vw_input STATIC)

target_sources(vw_input
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/input.cppm
)

target_link_libraries(vw_input PUBLIC vw_core)
target_compile_features(vw_input PUBLIC cxx_std_23)
vw_use_std_module(vw_input)
vw_set_warnings(vw_input)
