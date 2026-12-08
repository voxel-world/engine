find_package(Vulkan REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(Stb REQUIRED)

add_library(vw_gfx_window STATIC)

target_sources(vw_gfx_window
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/window.cppm
            src/input/devices.cppm
            src/input/input.cppm
            src/input/event.cppm
            src/window/window.cppm
    PRIVATE
        src/input/event.cpp
        src/window/window.cpp
)

target_include_directories(vw_gfx_window SYSTEM PRIVATE ${Vulkan_INCLUDE_DIRS})
target_link_libraries(vw_gfx_window PUBLIC vw_core PRIVATE glfw)
target_compile_features(vw_gfx_window PUBLIC cxx_std_23)
vw_use_std_module(vw_gfx_window)
vw_set_warnings(vw_gfx_window)

vw_add_vulkan_module()

add_library(vw_gfx STATIC)

target_sources(vw_gfx
    PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS src FILES
            src/gfx.cppm
            src/presentation/presentation.cppm
            src/presentation/lod.cppm
            src/presentation/particle.cppm
            src/ui/atlas/atlas.cppm
            src/ui/canvas/canvas.cppm
            src/ui/font/font.cppm
            src/ui/layout/layout.cppm
            src/ui/menu/menu.cppm
            src/ui/text/text.cppm
            src/ui/ui.cppm
            src/vk.cppm
            src/frames_in_flight.cppm
            src/camera/camera.cppm
            src/camera/controllers.cppm
            src/camera/fps_camera_controller.cppm
            src/camera/free_camera_controller.cppm
            src/resource/clusters.cppm
            src/resource/occupancy_layout.cppm
            src/resource/resource.cppm
            src/resource/meshing.cppm
            src/resource/mesh_pool.cppm
            src/resource/gpu_buffers.cppm
            src/resource/shader.cppm
            src/resource/memory_blocks.cppm
            src/resource/buffer.cppm
            src/resource/deletion_queue.cppm
            src/resource/staging_buffer.cppm
            src/resource/palette_buffer.cppm
            src/resource/light_buffer.cppm
            src/resource/light_grid.cppm
            src/resource/combined_buffer.cppm
            src/resource/motion_ledger.cppm
            src/resource/combined_buffer_pool.cppm
            src/resource/image.cppm
            src/resource/occupancy_clipmap.cppm
            src/resource/emitter_tree.cppm
            src/resource/light_source_pool.cppm
            src/resource/mirrored_array.cppm
            src/resource/light_tree.cppm
            src/resource/static_emitter_set.cppm
            src/resource/light_map.cppm
            src/resource/model_occupancy.cppm
            src/render/render.cppm
            src/render/vulkan_context.cppm
            src/render/gpu_timer.cppm
            src/render/frame_graph.cppm
            src/render/gbuffer.cppm
            src/render/lighting_pass.cppm
            src/render/light_candidates.cppm
            src/render/temporal_aa.cppm
            src/render/voxel_rays.cppm
            src/render/sun_shadow_map.cppm
            src/render/direct_rays.cppm
            src/render/model_ray_set.cppm
            src/render/point_light_set.cppm
            src/render/light_tiles.cppm
            src/render/light_shadow_maps.cppm
            src/render/point_lights.cppm
            src/render/frame_probe.cppm
            src/render/cull_pipeline.cppm
            src/render/occluder_pass.cppm
            src/render/lit_pass.cppm
            src/render/grass_renderer.cppm
            src/render/post_process.cppm
            src/render/sprite_renderer.cppm
            src/render/particle_renderer.cppm
            src/render/showcase_renderer.cppm
            src/render/occupancy_view.cppm
            src/render/render_settings.cppm
            src/render/render_uniforms.cppm
            src/render/renderer_stats.cppm
            src/render/renderer.cppm
            src/render/day_night.cppm
            src/debug/debug.cppm
            src/debug/debug_primitive.cppm
            src/debug/debug_window.cppm
            src/engine/app.cppm
            src/engine/engine.cppm
            src/engine/frame_recorder.cppm
            src/engine/report.cppm
            src/engine/stats.cppm
    PRIVATE
        src/ui/atlas/atlas.cpp
        src/ui/canvas/canvas.cpp
        src/ui/font/font.cpp
        src/ui/layout/layout.cpp
        src/ui/menu/menu.cpp
        src/ui/text/text.cpp

        src/presentation/lod.cpp
        src/presentation/particle.cpp
        src/camera/camera.cpp
        src/camera/fps_camera_controller.cpp
        src/camera/free_camera_controller.cpp
        src/resource/clusters.cpp
        src/resource/shader.cpp
        src/resource/memory_blocks.cpp
        src/resource/buffer.cpp
        src/resource/staging_buffer.cpp
        src/resource/deletion_queue.cpp
        src/resource/mesh.cpp
        src/resource/mesh_pool.cpp
        src/resource/palette_buffer.cpp
        src/resource/blob_buffer.cpp
        src/resource/light_grid.cpp
        src/resource/combined_buffer.cpp
        src/resource/combined_buffer_pool.cpp
        src/resource/image.cpp
        src/resource/occupancy_clipmap.cpp
        src/resource/emitter_tree.cpp
        src/resource/light_source_pool.cpp
        src/resource/light_tree.cpp
        src/resource/static_emitter_set.cpp
        src/resource/light_map.cpp
        src/resource/model_occupancy.cpp
        src/render/vulkan_context.cpp
        src/render/gpu_timer.cpp
        src/render/frame_graph.cpp
        src/render/gbuffer.cpp
        src/render/lighting_pass.cpp
        src/render/light_candidates.cpp
        src/render/temporal_aa.cpp
        src/render/voxel_rays.cpp
        src/render/sun_shadow_map.cpp
        src/render/direct_rays.cpp
        src/render/model_ray_set.cpp
        src/render/point_light_set.cpp
        src/render/light_tiles.cpp
        src/render/light_shadow_maps.cpp
        src/render/point_lights.cpp
        src/render/frame_probe.cpp
        src/render/cull_pipeline.cpp
        src/render/occluder_pass.cpp
        src/render/grass_renderer.cpp
        src/render/post_process.cpp
        src/render/sprite_renderer.cpp
        src/render/particle_renderer.cpp
        src/render/showcase_renderer.cpp
        src/render/occupancy_view.cpp
        src/render/renderer.cpp
        src/render/day_night.cpp
        src/debug/debug_primitive.cpp
        src/debug/debug_window.cpp
        src/debug/debug_panels_animation.cpp
        src/debug/debug_panels_settings.cpp
        src/debug/debug_panels_stats.cpp
        src/engine/engine.cpp
        src/engine/frame_recorder.cpp
        src/engine/report.cpp
)

target_link_libraries(vw_gfx
    PUBLIC vw_core vw_world vw_world_content vw_gfx_window VulkanHppModule
    PRIVATE glfw imgui::imgui)
target_compile_features(vw_gfx PUBLIC cxx_std_23)
target_include_directories(vw_gfx SYSTEM PRIVATE ${Stb_INCLUDE_DIR})
vw_use_std_module(vw_gfx)
vw_set_warnings(vw_gfx)
