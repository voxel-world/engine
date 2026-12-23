set(VW_LOG_MIN_LEVEL "trace" CACHE STRING "Log levels below this are compiled out")
set_property(CACHE VW_LOG_MIN_LEVEL PROPERTY STRINGS
    trace debug info warn error critical off)

find_package(zstd CONFIG REQUIRED)

add_library(vw_core STATIC)

target_sources(vw_core
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/core.cppm
            src/types.cppm
            src/color/color.cppm
            src/color/palette.cppm
            src/time/timing.cppm
            src/time/latency.cppm
            src/fs/fs.cppm
            src/compress/compress.cppm
            src/math/vector.cppm
            src/math/matrix.cppm
            src/math/transform.cppm
            src/math/math.cppm
            src/spatial/spatial.cppm
            src/spatial/cube.cppm
            src/log/log.cppm
            src/json/json.cppm
            src/voxel/catalog.cppm
            src/voxel/materials.cppm
            src/voxel/colors.cppm
            src/tasks/task_executor.cppm
            src/model/model.cppm
            src/model/model_access.cppm
            src/model/model_content.cppm
            src/model/model_edit.cppm
            src/model/model_pages.cppm
            src/model/model_materials.cppm
            src/model/model_occupancy.cppm
            src/animation/animation.cppm
            src/animation/animation_channel.cppm
            src/animation/animation_clip.cppm
            src/animation/animation_fsm.cppm
            src/animation/animation_keyframe.cppm
            src/animation/animation_track.cppm
    PRIVATE
        src/time/latency.cpp
        src/fs/fs.cpp
        src/compress/compress.cpp
        src/math/math.cpp
        src/math/transform.cpp
        src/spatial/spatial.cpp
        src/log/log.cpp
        src/json/json.cpp
        src/voxel/catalog.cpp
        src/voxel/materials.cpp
        src/voxel/colors.cpp
        src/tasks/task_executor.cpp
        src/model/model.cpp
        src/model/model_access.cpp
        src/model/model_content.cpp
        src/model/model_edit.cpp
        src/model/occupancy_bricks.cpp
        src/animation/animation.cpp
        src/animation/animation_track.cpp
)

target_compile_definitions(vw_core PRIVATE
    VW_LOG_MIN_LEVEL=${VW_LOG_MIN_LEVEL}
)
target_link_libraries(vw_core PRIVATE $<IF:$<TARGET_EXISTS:zstd::libzstd_shared>,zstd::libzstd_shared,zstd::libzstd_static>)
target_compile_features(vw_core PUBLIC cxx_std_23)
vw_use_std_module(vw_core)
vw_set_warnings(vw_core)

if(VW_BUILD_NET)
    add_library(vw_core_net STATIC)

    target_sources(vw_core_net
        PUBLIC
            FILE_SET CXX_MODULES BASE_DIRS src/net FILES
                src/net/net.cppm
                src/net/socket/endpoint.cppm
                src/net/socket/socket.cppm
                src/net/http/http.cppm
        PRIVATE
            src/net/socket/endpoint.cpp
            src/net/socket/socket.cpp
            src/net/http/message.cpp
            src/net/http/server.cpp
    )

    target_link_libraries(vw_core_net PUBLIC vw_core)

    if(WIN32)
        target_link_libraries(vw_core_net PRIVATE ws2_32)
    endif()

    target_compile_features(vw_core_net PUBLIC cxx_std_23)
    vw_use_std_module(vw_core_net)
    vw_set_warnings(vw_core_net)

endif()
