add_library(vw_physics STATIC)

target_sources(vw_physics
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/physics.cppm
            src/geometry/geometry.cppm
            src/collision/collision.cppm
            src/voxels/voxels.cppm
            src/clock/clock.cppm
            src/contact/contact.cppm
            src/space/space.cppm
            src/solver/solver.cppm
            src/walker/walker.cppm
    PRIVATE
        src/geometry/geometry.cpp
        src/collision/collision.cpp
        src/voxels/voxels.cpp
        src/clock/clock.cpp
        src/contact/contact.cpp
        src/space/space.cpp
        src/solver/solver.cpp
        src/solver/bundles.cpp
        src/solver/touches.cpp
        src/walker/walker.cpp
)

target_link_libraries(vw_physics PUBLIC vw_core)
target_compile_features(vw_physics PUBLIC cxx_std_23)
vw_use_std_module(vw_physics)
vw_set_warnings(vw_physics)
