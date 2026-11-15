add_library(vw_runtime_jobs STATIC)
target_sources(vw_runtime_jobs
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/concurrency/jobs.cppm
    PRIVATE
        src/concurrency/jobs.cpp
)
target_link_libraries(vw_runtime_jobs PUBLIC vw_core)
target_compile_features(vw_runtime_jobs PUBLIC cxx_std_23)
vw_use_std_module(vw_runtime_jobs)
vw_set_warnings(vw_runtime_jobs)

add_library(vw_runtime STATIC)
target_sources(vw_runtime
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/runtime.cppm
            src/engine/app.cppm
            src/engine/engine.cppm
    PRIVATE
        src/engine/engine.cpp
)
target_link_libraries(vw_runtime PUBLIC vw_core vw_runtime_jobs vw_world)
target_compile_features(vw_runtime PUBLIC cxx_std_23)
vw_use_std_module(vw_runtime)
vw_set_warnings(vw_runtime)
