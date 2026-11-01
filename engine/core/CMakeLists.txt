set(VW_LOG_MIN_LEVEL "trace" CACHE STRING "Log levels below this are compiled out")
set_property(CACHE VW_LOG_MIN_LEVEL PROPERTY STRINGS
    trace debug info warn error critical off)

add_library(vw_core STATIC)

target_sources(vw_core
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/core.cppm
            src/types/types.cppm
            src/color/color.cppm
            src/color/palette.cppm
            src/text/string_map.cppm
            src/time/timing.cppm
            src/containers/coord_map.cppm
            src/diagnostics/latency.cppm
            src/concurrency/jobs.cppm
            src/build/build_info.cppm
            src/fs/files.cppm
            src/math/vector.cppm
            src/math/matrix.cppm
            src/math/transform.cppm
            src/math/math.cppm
            src/spatial/spatial.cppm
            src/voxels/voxels.cppm
            src/voxels/catalog.cppm
            src/voxels/materials.cppm
            src/spatial/face_direction.cppm
            src/log/log.cppm
            src/json/json.cppm
            src/input/input.cppm
    PRIVATE
        src/diagnostics/latency.cpp
        src/concurrency/jobs.cpp
        src/fs/files.cpp
        src/math/math.cpp
        src/math/transform.cpp
        src/spatial/spatial.cpp
        src/voxels/voxels.cpp
        src/voxels/catalog.cpp
        src/voxels/materials.cpp
        src/log/log.cpp
        src/json/json.cpp
)

set(vw_build_config "${CMAKE_BUILD_TYPE}")
if(NOT vw_build_config)
    set(vw_build_config "Unspecified")
endif()

target_compile_definitions(vw_core PRIVATE
    VW_LOG_MIN_LEVEL=${VW_LOG_MIN_LEVEL}
    VW_BUILD_CONFIG="${vw_build_config}"
)
target_compile_features(vw_core PUBLIC cxx_std_23)
vw_use_std_module(vw_core)
vw_set_warnings(vw_core)
