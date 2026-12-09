module;

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world;
import vw.gfx.window;
import :vk;

namespace vw::gfx {
namespace {

constexpr access cull_output{
    .stages = vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eAllTransfer,
    .memory = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite |
        vk::AccessFlagBits2::eTransferRead | vk::AccessFlagBits2::eTransferWrite,
};

auto aspect_of_depth(
    vk::Format format
) -> vk::ImageAspectFlags {
    const bool stencil = format == vk::Format::eD32SfloatS8Uint ||
        format == vk::Format::eD24UnormS8Uint || format == vk::Format::eD16UnormS8Uint;
    return stencil ?
        vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil :
        vk::ImageAspectFlags{vk::ImageAspectFlagBits::eDepth};
}

}  // namespace

renderer::renderer(
    vulkan_context& context,
    window& window,
    const voxel_catalog& catalog,
    vw::task_executor& jobs,
    present_settings present
)
    : context_(&context)
    , window_(&window)
    , present_(present)
    , mesh_pool_(catalog, jobs)
    , catalog_(&catalog) {
    vertex_shader_ =
        std::make_unique<shader>(*context_, "shaders/voxel.vert.spv", shader_type::VERTEX);
    fragment_shader_ =
        std::make_unique<shader>(*context_, "shaders/voxel.frag.spv", shader_type::FRAGMENT);
    mark_fragment_shader_ =
        std::make_unique<shader>(*context_, "shaders/mark.frag.spv", shader_type::FRAGMENT);
    mark_forward_fragment_shader_ =
        std::make_unique<shader>(*context_, "shaders/mark_forward.frag.spv", shader_type::FRAGMENT);
    overdraw_fragment_shader_ =
        std::make_unique<shader>(*context_, "shaders/overdraw.frag.spv", shader_type::FRAGMENT);
    wireframe_fragment_shader_ =
        std::make_unique<shader>(*context_, "shaders/wireframe.frag.spv", shader_type::FRAGMENT);

    debug_vertex_shader_ =
        std::make_unique<shader>(*context_, "shaders/debug.vert.spv", shader_type::VERTEX);
    debug_fragment_shader_ =
        std::make_unique<shader>(*context_, "shaders/debug.frag.spv", shader_type::FRAGMENT);

    constexpr vk::DeviceSize initial_size = 512 * 2 * sizeof(debug_vertex);
    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        debug_vertex_buffers_[frame] = std::make_unique<vertex_buffer>(*context_, initial_size);
        debug_solid_vertex_buffers_[frame] =
            std::make_unique<vertex_buffer>(*context_, initial_size);
    }

    create_swapchain();
    create_image_views();
    create_color_resources();
    create_depth_resources();
    create_descriptor_set_layouts();
    create_point_lights_descriptor_set_layout();
    create_palette_descriptor_set_layout();
    create_descriptor_pool();
    taa_ = std::make_unique<temporal_aa>(
        *context_,
        descriptor_pool_,
        uniform_descriptor_set_layout_,
        swapchain_extent_,
        render_extent_
    );
    model_volumes_ = std::make_unique<model_occupancy_buffer>(*context_);
    occupancy_  = std::make_unique<occupancy_clipmap>(*context_, descriptor_pool_, *model_volumes_);
    light_map_  = std::make_unique<light_map>(*context_, descriptor_pool_);
    model_rays_ = std::make_unique<model_ray_set>(*context_, deletion_queue_, descriptor_pool_);
    sun_map_    = std::make_unique<sun_shadow_map>(
        *context_,
        descriptor_pool_,
        sun_map_layouts{
            .uniform   = uniform_descriptor_set_layout_,
            .occupancy = occupancy_->get_descriptor_set_layout(),
            .models    = model_rays_->get_layout(),
        }
    );
    rays_ = std::make_unique<voxel_rays>(
        *context_,
        descriptor_pool_,
        uniform_descriptor_set_layout_,
        occupancy_->get_descriptor_set_layout(),
        model_rays_->get_layout(),
        light_map_->get_layout(),
        render_extent_
    );
    create_graphics_pipeline();
    create_wireframe_pipeline();
    create_debug_pipeline();
    track_frame_resources_();
    create_command_buffers();
    create_sync_objects();
    create_uniform_buffers();
    create_descriptor_sets();
    create_vacant_descriptor_sets();

    create_imgui_descriptor_pool();
    init_imgui();

    gpu_timer_   = std::make_unique<gpu_timer>(*context_, get_frames_in_flight());
    frame_probe_ = std::make_unique<frame_probe>(*context_, get_frames_in_flight());

    occluders_ = std::make_unique<occluder_pass>(
        *context_, descriptor_pool_, occupancy_->get_descriptor_set_layout()
    );

    cull_pipeline_ = std::make_unique<cull_pipeline>(
        *context_, descriptor_pool_, occluders_->get_depths(), occluders_->get_depths_bytes()
    );

    combined_buffer_pool_ = std::make_unique<combined_buffer_pool_type>(
        *context_,
        deletion_queue_,
        descriptor_pool_,
        storage_descriptor_set_layout_,
        cull_pipeline_->get_buffer_descriptor_set_layout(),
        *model_volumes_
    );

    light_sources_ = std::make_unique<light_source_pool>(
        *context_, deletion_queue_, descriptor_pool_, point_lights_descriptor_set_layout_
    );
    point_light_set_ = std::make_unique<point_light_set>(*context_, deletion_queue_);
    static_emitters_ = std::make_unique<static_emitter_set>(
        *context_, deletion_queue_, jobs, catalog, descriptor_pool_
    );

    const std::span<const vk::DescriptorSet> light_sets = light_sources_->get_sets();

    blob_buffer_ = std::make_unique<blob_buffer>(*context_, deletion_queue_, light_sets);

    light_grid_ = std::make_unique<light_grid>(
        *context_,
        deletion_queue_,
        descriptor_pool_,
        point_lights_descriptor_set_layout_,
        light_sets
    );

    palette_buffer_ = std::make_unique<palette_buffer>(
        *context_, descriptor_pool_, palette_descriptor_set_layout_, *catalog_
    );

    grass_ = std::make_unique<grass_renderer>(
        *context_,
        descriptor_pool_,
        world_targets_(),
        lit_pass_layouts{
            .uniform   = uniform_descriptor_set_layout_,
            .vacant    = vacant_descriptor_set_layout_,
            .lights    = point_lights_descriptor_set_layout_,
            .palette   = palette_descriptor_set_layout_,
            .occupancy = occupancy_->get_descriptor_set_layout(),
            .light_map = light_map_->get_layout(),
        },
        fragment_shader_->get_stage_info(),
        *model_volumes_,
        *catalog_
    );

    particles_ = std::make_unique<particle_renderer>(
        *context_,
        descriptor_pool_,
        world_targets_(),
        lit_pass_layouts{
            .uniform   = uniform_descriptor_set_layout_,
            .vacant    = vacant_descriptor_set_layout_,
            .lights    = point_lights_descriptor_set_layout_,
            .palette   = palette_descriptor_set_layout_,
            .occupancy = occupancy_->get_descriptor_set_layout(),
            .light_map = light_map_->get_layout(),
        },
        fragment_shader_->get_stage_info()
    );

    post_process_ =
        std::make_unique<post_process>(*context_, descriptor_pool_, composite_targets_());
    post_process_->resize(swapchain_extent_, scene_image_view_);

    sprites_ = std::make_unique<sprite_renderer>(*context_, composite_targets_());

    showcase_       = std::make_unique<showcase_renderer>(*context_, *catalog_, swapchain_extent_);
    showcase_sheet_ = sprites_->add_view_sheet(showcase_->get_view());

    occupancy_view_ = std::make_unique<occupancy_view>(
        *context_, scene_targets_(), occupancy_->get_descriptor_set_layout()
    );

    light_candidates_ = std::make_unique<light_candidates>(
        *context_,
        descriptor_pool_,
        light_candidates_layouts{
            .uniform  = uniform_descriptor_set_layout_,
            .vacant   = vacant_descriptor_set_layout_,
            .lights   = point_lights_descriptor_set_layout_,
            .emitters = static_emitters_->get_layout(),
        }
    );
    direct_rays_ = std::make_unique<direct_rays>(
        *context_,
        deletion_queue_,
        descriptor_pool_,
        direct_rays_layouts{
            .uniform    = uniform_descriptor_set_layout_,
            .occupancy  = occupancy_->get_descriptor_set_layout(),
            .lights     = point_lights_descriptor_set_layout_,
            .emitters   = static_emitters_->get_layout(),
            .candidates = light_candidates_->get_read_layout(),
            .models     = model_rays_->get_layout(),
        },
        render_extent_
    );
    light_tiles_ = std::make_unique<light_tiles>(
        *context_,
        deletion_queue_,
        descriptor_pool_,
        uniform_descriptor_set_layout_,
        render_extent_
    );
    light_tiles_->bind_lights(point_light_set_->get_buffer());
    light_shadow_maps_ = std::make_unique<light_shadow_maps>(
        *context_,
        deletion_queue_,
        descriptor_pool_,
        light_shadow_layouts{
            .uniform   = uniform_descriptor_set_layout_,
            .tiles     = light_tiles_->get_data_layout(),
            .occupancy = occupancy_->get_descriptor_set_layout(),
            .models    = model_rays_->get_layout(),
        }
    );
    point_lights_ = std::make_unique<point_lights>(
        *context_,
        descriptor_pool_,
        point_lights_layouts{
            .uniform   = uniform_descriptor_set_layout_,
            .tiles     = light_tiles_->get_data_layout(),
            .occupancy = occupancy_->get_descriptor_set_layout(),
            .models    = model_rays_->get_layout(),
            .shadows   = light_shadow_maps_->get_layout(),
        },
        render_extent_
    );
    track_frame_resources_();
    lighting_ = std::make_unique<lighting_pass>(
        *context_,
        descriptor_pool_,
        lighting_layouts{
            .uniform    = uniform_descriptor_set_layout_,
            .occupancy  = occupancy_->get_descriptor_set_layout(),
            .lights     = point_lights_descriptor_set_layout_,
            .emitters   = static_emitters_->get_layout(),
            .candidates = light_candidates_->get_read_layout(),
            .light_map  = light_map_->get_layout(),
            .sun_map    = sun_map_->get_layout(),
        }
    );
    bind_lighting_inputs_();
}

auto renderer::bind_lighting_inputs_() -> void {
    lighting_->bind_inputs(
        lighting_inputs{
            .albedo  = gbuffer_->albedo().view,
            .normal  = gbuffer_->normal().view,
            .shading = gbuffer_->shading().view,
            .motion  = gbuffer_->motion().view,
            .depth   = depth_image_view_,
            .lit     = lit_.view,
            .rays    = rays_->light().view,
            .direct  = direct_rays_->light().view,
            .point   = point_lights_->light().view,
        }
    );
    light_tiles_->bind_inputs(depth_image_view_);
    point_lights_->bind_inputs(depth_image_view_, gbuffer_->normal().view);
    direct_rays_->bind_inputs(
        direct_rays_inputs{
            .depth  = depth_image_view_,
            .normal = gbuffer_->normal().view,
            .motion = gbuffer_->motion().view,
        }
    );
    light_candidates_->bind_inputs(
        light_candidates_inputs{.depth = depth_image_view_, .normal = gbuffer_->normal().view}
    );
    rays_->bind_inputs(
        voxel_rays_inputs{
            .depth  = depth_image_view_,
            .normal = gbuffer_->normal().view,
            .motion = gbuffer_->motion().view,
        }
    );
    taa_->bind_inputs(
        taa_inputs{
            .lit      = lit_.view,
            .depth    = depth_image_view_,
            .motion   = gbuffer_->motion().view,
            .resolved = scene_image_view_,
        }
    );
}

renderer::~renderer() {
    mesh_pool_.stop_gen_threads();
    if (static_emitters_ != nullptr) {
        static_emitters_->stop();
    }
    wait_idle();

    occupancy_view_.reset();
    lighting_.reset();
    point_lights_.reset();
    light_shadow_maps_.reset();
    light_tiles_.reset();
    point_light_set_.reset();
    direct_rays_.reset();
    light_candidates_.reset();
    rays_.reset();
    model_rays_.reset();
    taa_.reset();
    light_map_.reset();
    occupancy_.reset();
    model_volumes_.reset();
    sprites_.reset();
    showcase_.reset();
    post_process_.reset();
    grass_.reset();
    particles_.reset();
    combined_buffer_pool_.reset();
    cull_pipeline_.reset();
    occluders_.reset();
    frame_probe_.reset();
    gpu_timer_.reset();
    palette_buffer_.reset();
    light_grid_.reset();
    blob_buffer_.reset();
    light_sources_.reset();
    static_emitters_.reset();

    cleanup_imgui();

    cleanup_swapchain();
    cleanup_color_resources();
    cleanup_depth_resources();
    gbuffer_.reset();
    cleanup_pipelines();
    cleanup_debug_pipeline();
    cleanup_point_lights_resources();
    cleanup_palette_resources();
    cleanup_descriptor_set_layouts();
    cleanup_descriptor_pool();
}

auto renderer::begin_frame() -> bool {
    if (swapchain_stale_ || !has_drawable_surface()) {
        recreate_swapchain();
        if (swapchain_stale_) {
            return false;
        }
    }

    const vk::Device device = context_->get_device();
    vk_must(
        device.waitForFences(
            in_flight_fences_[current_frame_], vk::True, std::numeric_limits<uint64>::max()
        ),
        "wait for frame fence"
    );

    vk_must(device.resetFences(in_flight_fences_[current_frame_]), "reset frame fence");

    if (frame_counter_ >= frames_in_flight) {
        deletion_queue_.collect(frame_counter_ - frames_in_flight);
    }
    deletion_queue_.set_frame(frame_counter_);

    gpu_timer_->resolve(current_frame_);
    stats_.timing.gpu = gpu_timer_->get_stats();
    frame_probe_->resolve(current_frame_);

    uint32 image_index      = 0;
    const vk::Result result = device.acquireNextImageKHR(
        swapchain_,
        std::numeric_limits<uint64>::max(),
        image_available_semaphores_[current_frame_],
        nullptr,
        &image_index
    );

    if (result == vk::Result::eErrorOutOfDateKHR) {
        recreate_swapchain();
        return false;
    }
    if (result != vk::Result::eSuccess && result != vk::Result::eSuboptimalKHR) {
        throw std::runtime_error("Failed to acquire swap chain image!");
    }

    current_image_index_ = image_index;

    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();

    return true;
}

auto renderer::end_frame() -> void {
    vk::SubmitInfo submit_info{};

    vk::Semaphore wait_semaphores[]      = {image_available_semaphores_[current_frame_]};
    vk::PipelineStageFlags wait_stages[] = {vk::PipelineStageFlagBits::eColorAttachmentOutput};
    submit_info.waitSemaphoreCount       = 1;
    submit_info.pWaitSemaphores          = wait_semaphores;
    submit_info.pWaitDstStageMask        = wait_stages;
    submit_info.commandBufferCount       = 1;
    submit_info.pCommandBuffers          = &command_buffers_[current_frame_];

    vk::Semaphore signal_semaphores[] = {render_finished_semaphores_[current_image_index_]};
    submit_info.signalSemaphoreCount  = 1;
    submit_info.pSignalSemaphores     = signal_semaphores;

    vk_must(
        context_->get_graphics_queue().submit(submit_info, in_flight_fences_[current_frame_]),
        "submit draw command buffers"
    );

    vk::PresentInfoKHR present_info{};
    present_info.waitSemaphoreCount = 1;
    present_info.pWaitSemaphores    = signal_semaphores;

    vk::SwapchainKHR swapchains[] = {swapchain_};
    present_info.swapchainCount   = 1;
    present_info.pSwapchains      = swapchains;
    present_info.pImageIndices    = &current_image_index_;

    const vk::Result result = context_->get_present_queue().presentKHR(&present_info);

    resolve_capture_();

    if (result == vk::Result::eErrorOutOfDateKHR || result == vk::Result::eSuboptimalKHR ||
        framebuffer_resized_) {
        framebuffer_resized_ = false;
        recreate_swapchain();
    } else if (result != vk::Result::eSuccess) {
        throw std::runtime_error("Failed to present swap chain image!");
    }

    debug_primitives_.clear();
    sprites_->clear();
    showcase_->clear();

    stats_.draw_call_count = draw_call_count_;
    draw_call_count_       = 0;

    current_frame_ = (current_frame_ + 1) % frames_in_flight;
    ++frame_counter_;
}

auto renderer::set_present_settings(
    const present_settings& present
) -> void {
    if ((present.pace == present_pace::display) != (present_.pace == present_pace::display)) {
        swapchain_stale_ = true;
    }
    present_ = present;
}

auto renderer::get_present_mode_name() const -> std::string_view {
    switch (present_mode_) {
        case vk::PresentModeKHR::eImmediate:
            return "immediate";
        case vk::PresentModeKHR::eMailbox:
            return "mailbox";
        case vk::PresentModeKHR::eFifo:
            return "fifo";
        case vk::PresentModeKHR::eFifoRelaxed:
            return "fifo_relaxed";
        default:
            return "other";
    }
}

auto renderer::get_stats() const -> const renderer_stats& {
    stats_.combined_buffers = combined_buffer_pool_->get_stats();
    return stats_;
}

auto renderer::get_directional_light_settings() -> directional_light_settings& {
    return directional_light_settings_;
}

auto renderer::get_grass_settings() -> grass_settings& {
    return grass_settings_;
}

auto renderer::get_wind_settings() -> wind_settings& {
    return wind_settings_;
}

auto renderer::wind_push_() const -> vec4f {
    const vec2f dir    = wind_settings_.direction;
    const float32 len  = std::max(std::sqrt((dir.x * dir.x) + (dir.y * dir.y)), 0.0001F);
    const float32 sway = std::isfinite(wind_settings_.leaf_sway_voxels) ?
        std::clamp(wind_settings_.leaf_sway_voxels, -1.0F, 1.0F) :
        0.0F;
    return vec4f{
        dir.x / len,
        dir.y / len,
        sway,
        wind_time_ * wind_settings_.speed,
    };
}

auto renderer::get_particle_stats() const -> const particle_draw_stats& {
    return particles_->get_stats();
}

auto renderer::get_grass_stats() const -> const grass_stats& {
    return grass_->get_stats();
}

auto renderer::get_fog_settings() -> fog_settings& {
    return fog_settings_;
}

auto renderer::get_tonemap_settings() -> tonemap_settings& {
    return tonemap_settings_;
}

auto renderer::get_bloom_settings() -> bloom_settings& {
    return bloom_settings_;
}

auto renderer::grid_push_() const -> vec4f {
    constexpr auto chunk_voxels = static_cast<float32>(gfx::occupancy_clipmap_layout::chunk_voxels);

    const float32 units = occupancy_->world_units_per_voxel();
    const vec3i base    = occupancy_->centre_chunk();

    return {
        static_cast<float32>(base.x) * chunk_voxels * units,
        static_cast<float32>(base.y) * chunk_voxels * units,
        static_cast<float32>(base.z) * chunk_voxels * units,
        1.0f / units,
    };
}

auto renderer::tonemap_push_() const -> vec4f {
    return {tonemap_settings_.exposure, std::max(tonemap_settings_.white_point, 0.01f), 0.0f, 0.0f};
}

auto renderer::get_block_light_settings() -> block_light_settings& {
    return block_light_settings_;
}

auto renderer::get_cluster_settings() -> cluster_settings& {
    return cluster_settings_;
}

auto renderer::set_cluster_readback(
    cluster_readback_level level
) -> void {
    light_grid_->set_readback(level);
}

auto renderer::take_cluster_readback() -> std::optional<cluster_readback> {
    return light_grid_->take_readback();
}

auto renderer::get_cluster_grid(
    const camera& camera
) const -> gfx::cluster_grid {
    const mat4f projection = camera.get_projection_matrix();

    const float32 far_depth = fog_settings_.enabled ? fog_settings_.far_distance : camera.get_far();

    return gfx::cluster_grid{
        .screen_width  = render_extent_.width,
        .screen_height = render_extent_.height,
        .tile_size     = cluster_settings_.tile_size,
        .slices        = cluster_settings_.slices,
        .near_depth    = camera.get_near(),
        .far_depth     = std::max(far_depth, camera.get_near() * 2.0f),
        .proj_x        = projection[0, 0],
        .proj_y        = projection[1, 1],
        .orthographic  = camera.is_orthographic(),
    };
}

auto renderer::get_light_source_stats() const -> light_source_stats {
    return light_sources_ ? light_sources_->get_stats() : light_source_stats{};
}

auto renderer::get_gbuffer_extent() const -> vec2<uint32> {
    if (!gbuffer_) {
        return {0, 0};
    }
    const vk::Extent2D extent = gbuffer_->extent();
    return {extent.width, extent.height};
}

auto renderer::request_direct_verify() -> void {
    direct_verify_wanted_ = true;
}

auto renderer::take_direct_verify() -> std::optional<direct_verify_readback> {
    return std::exchange(direct_verified_, std::nullopt);
}

auto renderer::get_point_light_settings() -> point_light_settings& {
    return point_light_set_->get_settings();
}

auto renderer::get_point_light_stats() const -> point_light_stats {
    return point_light_set_ ? point_light_set_->get_stats() : point_light_stats{};
}

auto renderer::get_light_tile_stats() const -> light_tile_stats {
    return light_tiles_ ? light_tiles_->get_stats() : light_tile_stats{};
}

auto renderer::get_local_light_name() const -> std::string_view {
    return local_light_mode_names[static_cast<std::size_t>(point_light_set_->get_settings().mode)];
}

auto renderer::tiles_lit_() const -> bool {
    return point_light_set_->get_settings().mode == local_light_mode::tiles;
}

auto renderer::get_light_shadow_name() const -> std::string_view {
    return light_shadow_mode_names[static_cast<std::size_t>(
        point_light_set_->get_settings().shadows.mode
    )];
}

auto renderer::get_light_shadow_bytes() const -> uint64 {
    return light_shadow_maps_ ? static_cast<uint64>(light_shadow_maps_->get_bytes()) : 0U;
}

auto renderer::get_light_candidate_stats() const -> light_candidate_stats {
    return light_candidates_ ? light_candidates_->get_stats() : light_candidate_stats{};
}

auto renderer::get_static_emitter_stats() const -> static_emitter_stats {
    return static_emitters_ ? static_emitters_->get_stats() : static_emitter_stats{};
}

auto renderer::get_ambient_settings() -> ambient_settings& {
    return ambient_settings_;
}

auto renderer::set_debug_view(
    debug_view view
) -> void {
    debug_view_ = view;
}

auto renderer::get_debug_view() const -> debug_view {
    return debug_view_;
}

auto renderer::draw_colliders(
    ecs::world& w, color col
) -> void {
    for (auto [ent, collider, tc] : w.registry().view<collider_component, transform_component>()) {
        const auto* box = collider.body();
        if (box == nullptr) {
            continue;
        }
        auto pos  = shown_position_of(w, ent) + box->position;
        auto half = box->size * 0.5f;
        draw_box(pos - half, box->size, col);
    }
}

auto renderer::set_clear_color(
    float r, float g, float b, float a
) -> void {
    clear_color_ = {r, g, b, a};
}

auto renderer::set_clear_color(
    vec4f color
) -> void {
    clear_color_ = color;
}

auto renderer::wait_idle() const -> void {
    vk_must(context_->get_device().waitIdle(), "wait for device idle");
}

auto renderer::handle_resize() -> void {
    framebuffer_resized_ = true;
}

auto renderer::has_drawable_surface() const -> bool {
    const vec2i size = window_->framebuffer_size();
    return size.x > 0 && size.y > 0;
}

auto renderer::set_render_mode(
    render_mode mode
) -> void {
    current_render_mode_ = mode;
}

auto renderer::get_render_mode() const -> render_mode {
    return current_render_mode_;
}

auto renderer::track(
    world_type& world
) -> void {
    world.system<ecs::model_system>().refresh_bounds();
    const auto& changed = world.changed<model_component>();
    changed_model_entities_.insert(changed_model_entities_.end(), changed.begin(), changed.end());
    combined_buffer_pool_->track(world);
}

auto renderer::sync_meshes_(
    world_type& world
) -> void {
    mesh_pool_.process_completed(combined_buffer_pool_->mesh_write_budget());

    auto& registry = world.registry();

    const auto drop_pending = [this](std::size_t at) {
        const entity gone               = pending_mesh_entities_[at];
        const entity last               = pending_mesh_entities_.back();
        pending_mesh_entities_[at]      = last;
        pending_mesh_slots_[last.index] = static_cast<uint32>(at);
        pending_mesh_slots_[gone.index] = no_pending_slot;
        pending_mesh_entities_.pop_back();
    };
    for (std::size_t at = 0; at < pending_mesh_entities_.size();) {
        const entity ent = pending_mesh_entities_[at];
        const auto* held = registry.try_get<model_component>(ent);
        const auto view  = held && held->visible ? held->read() : ::vw::content::model_view{};
        if (!view.valid()) {
            drop_pending(at);
            continue;
        }
        const mesh_version version{held->handle.id(), view.revision()};
        if (const auto* grid = registry.try_get<world_grid_component>(ent);
            grid != nullptr && grid->volume != nullptr) {
            mesh_pool_.invalidate_boundary(version, grid->volume->boundary_revision());
        }
        if (mesh_pool_.has(version, entity_lod_step(world, ent, view))) {
            drop_pending(at);
            combined_buffer_pool_->mark_mesh_ready(ent);
        } else {
            ++at;
        }
    }

    std::sort(changed_model_entities_.begin(), changed_model_entities_.end());
    changed_model_entities_.erase(
        std::unique(changed_model_entities_.begin(), changed_model_entities_.end()),
        changed_model_entities_.end()
    );

    constexpr float32 request_ms = 0.1F;

    budget_slice slice{world.resource<frame_budget>(), request_ms};
    const std::shared_ptr<::vw::content::chunk_volume> no_grid;
    std::size_t handled = 0;
    for (; handled < changed_model_entities_.size(); ++handled) {
        const entity ent = changed_model_entities_[handled];
        const auto* held = registry.try_get<model_component>(ent);
        const auto view  = held && held->visible ? held->read() : ::vw::content::model_view{};
        if (!view.valid())
            continue;
        const auto& comp = *held;
        const mesh_version identity{comp.handle.id(), view.revision()};
        const int32 step = entity_lod_step(world, ent, view);
        const auto* grid = registry.try_get<world_grid_component>(ent);
        if (grid != nullptr && grid->volume != nullptr) {
            mesh_pool_.invalidate_boundary(identity, grid->volume->boundary_revision());
        }
        if (!mesh_pool_.has(identity, step) && !mesh_pool_.is_pending(identity, step)) {
            if (slice.exhausted()) {
                break;
            }
            slice.done_one();
            const bool submitted = mesh_pool_.request_mesh(
                comp.handle,
                grid != nullptr ? grid->volume : no_grid,
                mesh_options{
                    .build_links = combined_buffer_pool_->is_chunk_cull_enabled(),
                    .lod_step    = step,
                }
            );
            if (!submitted) {
                break;
            }
            if (ent.index >= pending_mesh_slots_.size()) {
                pending_mesh_slots_.resize(
                    static_cast<std::size_t>(ent.index) + 1, no_pending_slot
                );
            }
            uint32& slot = pending_mesh_slots_[ent.index];
            if (slot == no_pending_slot) {
                slot = static_cast<uint32>(pending_mesh_entities_.size());
                pending_mesh_entities_.push_back(ent);
            } else {
                pending_mesh_entities_[slot] = ent;
            }
        }
    }
    changed_model_entities_.erase(
        changed_model_entities_.begin(),
        changed_model_entities_.begin() + static_cast<std::ptrdiff_t>(handled)
    );
}

auto renderer::render(
    world_type& world, camera& camera
) -> void {
    vk::CommandBufferBeginInfo begin_info{};
    begin_info.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;

    vk_must(command_buffers_[current_frame_].begin(begin_info), "begin recording command buffer");

    auto cmd = command_buffers_[current_frame_];
    gpu_timer_->reset(cmd, current_frame_);
    frame_probe_->reset(cmd, current_frame_);
    gpu_timer_->begin(cmd, gpu_stage::frame);
    graph_.assume(shown_targets_[current_image_index_], accesses::acquired);

    stats_.timing.mesh_sync_ms = measure_ms([&] { sync_meshes_(world); });

    model_volumes_->next_frame();

    stats_.timing.occupancy_update_ms = measure_ms([&] {
        occupancy_->update(world, camera.get_position(), current_frame_);
        occupancy_->record_uploads(cmd, current_frame_);
    });
    sprites_->record_uploads(cmd);
    showcase_->record(cmd, current_frame_);
    stats_.occupancy     = occupancy_->get_stats();
    stats_.model_volumes = model_volumes_->get_stats();

    stats_.timing.light_map_ms = measure_ms([&] {
        light_map_->update(
            world.system<ecs::world_grid_system>().grid(),
            occupancy_->centre_voxel(),
            current_frame_
        );
        light_map_->record_uploads(cmd, current_frame_);
    });
    stats_.light_map           = light_map_->get_stats();

    stats_.timing.buffer_pool_update_ms = measure_ms([&] {
        gpu_timer_->begin(cmd, gpu_stage::buffer_upload);
        const std::array uploaded{
            buffer_use{.buffer = mesh_data_, .how = accesses::buffer_transfer_write},
        };
        graph_.run(cmd, frame_pass{.name = "buffer upload", .buffers = uploaded}, [&] {
            combined_buffer_pool_->update(world, camera, cmd, mesh_pool_);
        });
        gpu_timer_->end(cmd, gpu_stage::buffer_upload);
    });

    stats_.timing.model_rays_ms = measure_ms([&] {
        const vec4f grid = grid_push_();
        const vec3f eye  = (camera.get_position() - vec3f{grid.x, grid.y, grid.z}) * grid.w;
        combined_buffer_pool_->collect_model_volumes(world, model_volume_instances_);
        model_rays_->update(model_volume_instances_, grid, eye, current_frame_);
    });
    stats_.model_rays           = model_rays_->get_stats();

    stats_.timing.light_gather_ms = measure_ms([&] {
        static_emitters_->update(world, occupancy_->centre_voxel(), occupancy_->packed_changes());
        static_emitters_->record_uploads(cmd, current_frame_);
        light_sources_->update(world);
        light_sources_->record_uploads(cmd, current_frame_);
        point_light_set_->update(world, camera.get_frustum(), camera.get_position());
        point_light_set_->record_uploads(cmd, current_frame_);
        if (shading_parts_.blob_shadows) {
            blob_buffer_->update(world, current_frame_);
        } else {
            blob_buffer_->clear();
        }
    });

    stats_.timing.grass_prepare_ms = measure_ms([&] {
        wind_time_ =
            std::chrono::duration<float32>(std::chrono::steady_clock::now() - wind_start_).count();
        grass_->prepare(world, camera, grass_settings_, wind_settings_, wind_time_, current_frame_);
    });
    particles_->prepare(world.system<gfx::particle_system>().pool(), current_frame_);

    const bool blobs_seen = shading_parts_.blob_shadows || debug_view_ == debug_view::blob_shadow ||
        debug_view_ == debug_view::blob_complexity;
    stats_.timing.light_cull_ms = measure_ms([&] {
        if (!blobs_seen) {
            return;
        }
        gpu_timer_->begin(cmd, gpu_stage::light_cull);

        light_grid_->set_grid(get_cluster_grid(camera), cluster_settings_.blob_cap);
        light_grid_->dispatch(
            cmd,
            light_sources_->get_descriptor_set(current_frame_),
            camera.get_view_matrix(),
            blob_buffer_->get_blobs(),
            current_frame_
        );

        gpu_timer_->end(cmd, gpu_stage::light_cull);
    });
    build_light_shadows_(cmd);

    stats_.timing.compute_cull_ms = measure_ms([&] {
        gpu_timer_->begin(cmd, gpu_stage::compute_cull);
        const std::array culled{
            buffer_use{.buffer = mesh_data_, .how = accesses::compute_read},
            buffer_use{.buffer = draw_lists_, .how = cull_output},
        };
        graph_.record(cmd, graph_.plan(frame_pass{.name = "cull", .buffers = culled}));

        const bool world_known =
            world.system<ecs::world_grid_system>().grid() != nullptr && !camera.is_orthographic();
        const occlusion_mode occlusion =
            world_known ? occlusion_settings_.mode : occlusion_mode::off;
        frame_probe_->set_watching_hidden(occlusion == occlusion_mode::check);
        checks_occlusion_ = occlusion == occlusion_mode::check;

        const float32 span_high = std::tan(math::radians(camera.get_fov() * 0.5f));
        const float32 span_wide = span_high * camera.get_aspect_ratio();
        const vec3f ahead       = camera.get_forward();
        const vec3f aside       = camera.get_right();
        const vec3f above       = camera.get_up();

        if (occlusion != occlusion_mode::off) {
            const float32 units = occupancy_->world_units_per_voxel();
            const vec4f grid    = grid_push_();
            const vec3f eye     = camera.get_position();

            occluders_->dispatch(
                cmd,
                occupancy_->get_descriptor_set(current_frame_),
                occluder_view{
                    .eye_voxels =
                        {(eye.x - grid.x) / units,
                         (eye.y - grid.y) / units,
                         (eye.z - grid.z) / units},
                    .world_units_per_voxel = units,
                    .forward               = ahead,
                    .right                 = aside * span_wide,
                    .up                    = above * span_high,
                    .base_chunk            = occupancy_->centre_chunk(),
                    .thickness_voxels      = occlusion_settings_.thickness_voxels,
                    .most_steps            = occlusion_settings_.most_steps,
                },
                current_frame_
            );
        }

        const vw::spatial::frustum& view_frustum = camera.get_frustum();

        constexpr auto chunk_voxels =
            static_cast<float32>(gfx::occupancy_clipmap_layout::chunk_voxels);
        const float32 first_ring = chunk_voxels * occupancy_->world_units_per_voxel();

        float32 farthest = 0.0f;
        for (const vec3f& corner : camera.frustum_corners(camera.get_near(), camera.get_far())) {
            farthest = std::max(farthest, math::length(corner - camera.get_position()));
        }
        drawn_rings_ = cull_pipeline::rings_reaching(farthest, first_ring);

        cull_pipeline_->update_frustums(
            current_frame_,
            view_frustum,
            camera.culling_eye(),
            cull_rings{
                .origin      = camera.get_position(),
                .first_width = first_ring,
                .drawn       = drawn_rings_,
            },
            cull_occlusion{
                .mode            = occlusion,
                .eye             = camera.get_position(),
                .forward         = ahead,
                .right_over_span = aside * (1.0f / span_wide),
                .up_over_span    = above * (1.0f / span_high),
                .nearest_depth   = camera.get_near(),
            }
        );

        cull_pipeline_->dispatch(
            command_buffers_[current_frame_], combined_buffer_pool_->get_buffers(), current_frame_
        );
        frame_probe_->copy_cull_counts(cmd, combined_buffer_pool_->get_buffers(), current_frame_);

        gpu_timer_->end(cmd, gpu_stage::compute_cull);
    });

    stats_.timing.world_pass_ms = measure_ms([&] {
        gpu_timer_->begin(cmd, gpu_stage::world_pass);
        render_world_pass(world, camera);
        gpu_timer_->end(cmd, gpu_stage::world_pass);
    });

    render_post_();

    gpu_timer_->end(cmd, gpu_stage::frame);

    record_capture_();
    hand_to_present_();

    vk_must(command_buffers_[current_frame_].end(), "record command buffer");
}

auto renderer::has_pending_meshes() const -> bool {
    return !pending_mesh_entities_.empty() || mesh_pool_.get_pending_count() > 0;
}

auto renderer::request_capture(
    const frame_capture_request& request
) -> bool {
    if (!capture_supported_ || !has_drawable_surface()) {
        return false;
    }

    capture_request_ = request;
    captured_.reset();
    return true;
}

auto renderer::take_capture() -> std::optional<image_rgba> {
    return std::exchange(captured_, std::nullopt);
}

auto renderer::draws_interface_() const -> bool {
    return !capture_request_ || capture_request_->with_interface;
}

auto renderer::draws_overlays_() const -> bool {
    return !capture_request_ || capture_request_->with_overlays;
}

auto renderer::record_capture_() -> void {
    if (!capture_request_) {
        return;
    }

    const auto cmd             = command_buffers_[current_frame_];
    const vk::Image shown      = swapchain_images_[current_image_index_];
    const vk::DeviceSize bytes = static_cast<vk::DeviceSize>(swapchain_extent_.width) *
        swapchain_extent_.height * image_rgba::channels;

    if (!capture_buffer_ || capture_buffer_->get_size() < bytes) {
        capture_buffer_ = std::make_unique<buffer>(
            *context_,
            bytes,
            vk::BufferUsageFlagBits::eTransferDst,
            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
        );
    }

    const std::array copied{
        image_use{.image = shown_targets_[current_image_index_], .how = accesses::transfer_read},
    };
    graph_.record(cmd, graph_.plan(frame_pass{.name = "capture", .images = copied}));

    vk::BufferImageCopy region{};
    region.imageSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = vk::Extent3D{swapchain_extent_.width, swapchain_extent_.height, 1};

    cmd.copyImageToBuffer(
        shown, vk::ImageLayout::eTransferSrcOptimal, capture_buffer_->get_buffer(), region
    );

    capture_extent_   = swapchain_extent_;
    capture_recorded_ = true;
}

auto renderer::resolve_capture_() -> void {
    if (!capture_recorded_) {
        return;
    }
    capture_recorded_ = false;
    capture_request_.reset();

    vk_must(
        context_->get_device().waitForFences(
            in_flight_fences_[current_frame_], vk::True, std::numeric_limits<uint64>::max()
        ),
        "wait for the captured frame"
    );

    image_rgba frame{
        .width  = capture_extent_.width,
        .height = capture_extent_.height,
        .pixels = {},
    };
    frame.pixels.resize(
        static_cast<std::size_t>(frame.width) * frame.height * image_rgba::channels
    );
    capture_buffer_->copy_to(frame.pixels.data(), frame.pixels.size());

    const bool blue_first = swapchain_image_format_ == vk::Format::eB8G8R8A8Srgb ||
        swapchain_image_format_ == vk::Format::eB8G8R8A8Unorm;

    for (std::size_t at = 0; at < frame.pixels.size(); at += image_rgba::channels) {
        if (blue_first) {
            std::swap(frame.pixels[at], frame.pixels[at + 2]);
        }
        frame.pixels[at + 3] = 255;
    }

    captured_ = std::move(frame);
}

auto renderer::draw_line(
    const vec3f& a, const vec3f& b, color col
) -> void {
    debug_primitives_.add_line(a, b, col);
}

auto renderer::draw_triangle(
    const vec3f& a, const vec3f& b, const vec3f& c, color col
) -> void {
    debug_primitives_.add_triangle(a, b, c, col);
}

auto renderer::draw_quad(
    const vec3f& a, const vec3f& b, const vec3f& c, const vec3f& d, color col
) -> void {
    debug_primitives_.add_quad(a, b, c, d, col);
}

auto renderer::draw_box(
    const mat4f& matrix, const vec3f& size, const color col
) -> void {
    debug_primitives_.add_box(matrix, size, col);
}

auto renderer::draw_box(
    const transform& transform, const vec3f& size, color col
) -> void {
    debug_primitives_.add_box(transform, size, col);
}

auto renderer::draw_box(
    const vec3f& position, const vec3f& size, color col
) -> void {
    debug_primitives_.add_box(position, size, col);
}

auto renderer::draw_grid(
    const mat4f& matrix, float cell_size, int cols, int rows, color clr
) -> void {
    debug_primitives_.add_grid(matrix, cell_size, cols, rows, clr);
}

auto renderer::draw_grid(
    const transform& transform, float cell_size, int cols, int rows, color clr
) -> void {
    debug_primitives_.add_grid(transform, cell_size, cols, rows, clr);
}

auto renderer::draw_grid(
    const vec3f& position, float cell_size, int cols, int rows, color clr
) -> void {
    debug_primitives_.add_grid(position, cell_size, cols, rows, clr);
}

auto renderer::create_swapchain() -> void {
    auto swapchain_support = context_->query_swapchain_support_();

    vk::SurfaceFormatKHR surface_format = choose_swap_surface_format(swapchain_support.formats);
    vk::Extent2D extent                 = choose_swap_extent(swapchain_support.capabilities);

    present_mode_ = present_.pace == gfx::present_pace::display ?
        vk::PresentModeKHR::eFifo :
        choose_swap_present_mode(swapchain_support.present_modes);

    uint32 image_count = swapchain_support.capabilities.minImageCount + 1;
    if (swapchain_support.capabilities.maxImageCount > 0 &&
        image_count > swapchain_support.capabilities.maxImageCount) {
        image_count = swapchain_support.capabilities.maxImageCount;
    }

    vk::SwapchainCreateInfoKHR create_info{};
    create_info.surface          = context_->get_surface();
    create_info.minImageCount    = image_count;
    create_info.imageFormat      = surface_format.format;
    create_info.imageColorSpace  = surface_format.colorSpace;
    create_info.imageExtent      = extent;
    create_info.imageArrayLayers = 1;
    create_info.imageUsage       = vk::ImageUsageFlagBits::eColorAttachment;

    const bool can_copy_out = static_cast<bool>(
        swapchain_support.capabilities.supportedUsageFlags & vk::ImageUsageFlagBits::eTransferSrc
    );
    const bool known_layout = surface_format.format == vk::Format::eB8G8R8A8Srgb ||
        surface_format.format == vk::Format::eB8G8R8A8Unorm ||
        surface_format.format == vk::Format::eR8G8B8A8Srgb ||
        surface_format.format == vk::Format::eR8G8B8A8Unorm;

    capture_supported_ = can_copy_out && known_layout;
    if (capture_supported_) {
        create_info.imageUsage |= vk::ImageUsageFlagBits::eTransferSrc;
    }
    create_info.imageSharingMode = vk::SharingMode::eExclusive;
    create_info.preTransform     = swapchain_support.capabilities.currentTransform;
    create_info.compositeAlpha   = vk::CompositeAlphaFlagBitsKHR::eOpaque;
    create_info.presentMode      = present_mode_;
    create_info.clipped          = vk::True;
    create_info.oldSwapchain     = nullptr;

    auto queue_families = context_->get_queue_families();
    if (queue_families.graphics_family != queue_families.present_family) {
        uint32 queue_family_indices[] = {
            queue_families.graphics_family.value(), queue_families.present_family.value()
        };
        create_info.imageSharingMode      = vk::SharingMode::eConcurrent;
        create_info.queueFamilyIndexCount = 2;
        create_info.pQueueFamilyIndices   = queue_family_indices;
    }

    swapchain_ = vk_must(
        context_->get_device().createSwapchainKHR(create_info), "failed to create swap chain"
    );

    swapchain_images_ =
        vk_must(context_->get_device().getSwapchainImagesKHR(swapchain_), "get swapchain images");

    swapchain_image_format_ = surface_format.format;
    swapchain_extent_       = extent;
    render_extent_          = vk::Extent2D{
        std::max(static_cast<uint32>(std::lround(static_cast<float32>(extent.width) * render_scale_)), 1U),
        std::max(static_cast<uint32>(std::lround(static_cast<float32>(extent.height) * render_scale_)), 1U),
    };
}

auto renderer::set_render_scale(
    float32 scale
) -> void {
    const float32 wanted = std::clamp(scale, least_render_scale, 1.0F);
    if (wanted == render_scale_) {
        return;
    }
    render_scale_ = wanted;
    recreate_swapchain();
}

auto renderer::upscales_() const -> bool {
    return render_extent_ != swapchain_extent_;
}

auto renderer::create_image_views() -> void {
    swapchain_image_views_.resize(swapchain_images_.size());

    for (std::size_t i = 0; i < swapchain_images_.size(); i++) {
        vk::ImageViewCreateInfo view_info{};
        view_info.image                           = swapchain_images_[i];
        view_info.viewType                        = vk::ImageViewType::e2D;
        view_info.format                          = swapchain_image_format_;
        view_info.components.r                    = vk::ComponentSwizzle::eIdentity;
        view_info.components.g                    = vk::ComponentSwizzle::eIdentity;
        view_info.components.b                    = vk::ComponentSwizzle::eIdentity;
        view_info.components.a                    = vk::ComponentSwizzle::eIdentity;
        view_info.subresourceRange.aspectMask     = vk::ImageAspectFlagBits::eColor;
        view_info.subresourceRange.baseMipLevel   = 0;
        view_info.subresourceRange.levelCount     = 1;
        view_info.subresourceRange.baseArrayLayer = 0;
        view_info.subresourceRange.layerCount     = 1;

        swapchain_image_views_[i] = vk_must(
            context_->get_device().createImageView(view_info), "failed to create image views"
        );
    }
}

auto renderer::create_color_resources() -> void {
    create_image(
        scene_image_,
        scene_image_memory_,
        swapchain_extent_,
        post_process::scene_format,
        vk::ImageTiling::eOptimal,
        vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled |
            vk::ImageUsageFlagBits::eStorage,
        vk::MemoryPropertyFlagBits::eDeviceLocal
    );
    scene_image_view_ = create_image_view(
        scene_image_, post_process::scene_format, vk::ImageAspectFlagBits::eColor
    );

    lit_ = make_render_target(
        *context_,
        render_extent_,
        post_process::scene_format,
        vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
            vk::ImageUsageFlagBits::eColorAttachment,
        vk::ImageAspectFlagBits::eColor
    );

    if (gbuffer_ == nullptr) {
        gbuffer_ = std::make_unique<gbuffer>(*context_, render_extent_);
    } else {
        gbuffer_->resize(render_extent_);
    }
    if (taa_ != nullptr) {
        taa_->resize(swapchain_extent_, render_extent_);
    }
    if (rays_ != nullptr) {
        rays_->resize(render_extent_);
    }
    if (direct_rays_ != nullptr) {
        direct_rays_->resize(render_extent_);
    }
    if (light_tiles_ != nullptr) {
        light_tiles_->resize(render_extent_);
    }
    if (point_lights_ != nullptr) {
        point_lights_->resize(render_extent_);
    }
    taa_fresh_    = true;
    rays_fresh_   = true;
    direct_fresh_ = true;
}

auto renderer::create_depth_resources() -> void {
    const vk::Format depth_format = find_depth_format();
    depth_format_                 = depth_format;

    create_image(
        depth_image_,
        depth_image_memory_,
        render_extent_,
        depth_format,
        vk::ImageTiling::eOptimal,
        vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled,
        vk::MemoryPropertyFlagBits::eDeviceLocal
    );
    depth_image_view_ =
        create_image_view(depth_image_, depth_format, vk::ImageAspectFlagBits::eDepth);
}

auto renderer::create_descriptor_set_layouts() -> void {
    vk::DescriptorSetLayoutBinding ubo_layout_binding{};
    ubo_layout_binding.binding         = 0;
    ubo_layout_binding.descriptorType  = vk::DescriptorType::eUniformBuffer;
    ubo_layout_binding.descriptorCount = 1;
    ubo_layout_binding.stageFlags      = vk::ShaderStageFlagBits::eVertex |
        vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute;
    ubo_layout_binding.pImmutableSamplers = nullptr;

    vk::DescriptorSetLayoutCreateInfo ubo_layout_info{};
    ubo_layout_info.bindingCount = 1;
    ubo_layout_info.pBindings    = &ubo_layout_binding;

    uniform_descriptor_set_layout_ = vk_must(
        context_->get_device().createDescriptorSetLayout(ubo_layout_info),
        "failed to create uniform descriptor set layout"
    );

    std::array<vk::DescriptorSetLayoutBinding, combined_buffer::set_bindings>
        storage_layout_bindings{};
    for (uint32 binding = 0; binding < combined_buffer::set_bindings; ++binding) {
        storage_layout_bindings[binding] = {
            .binding         = binding,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eVertex,
        };
    }

    vk::DescriptorSetLayoutCreateInfo storage_layout_info{};
    storage_layout_info.bindingCount = static_cast<uint32>(storage_layout_bindings.size());
    storage_layout_info.pBindings    = storage_layout_bindings.data();

    storage_descriptor_set_layout_ = vk_must(
        context_->get_device().createDescriptorSetLayout(storage_layout_info),
        "failed to create storage descriptor set layout"
    );

    vacant_descriptor_set_layout_ = vk_must(
        context_->get_device().createDescriptorSetLayout(vk::DescriptorSetLayoutCreateInfo{}),
        "failed to create vacant descriptor set layout"
    );
}

auto renderer::create_graphics_pipeline() -> void {
    vk::PipelineShaderStageCreateInfo shader_stages[] = {
        vertex_shader_->get_stage_info(), fragment_shader_->get_stage_info()
    };

    auto binding_description    = quad::get_binding_descriptions();
    auto attribute_descriptions = quad::get_attribute_descriptions();

    vk::PipelineVertexInputStateCreateInfo vertex_input_info{};
    vertex_input_info.vertexBindingDescriptionCount =
        static_cast<uint32>(binding_description.size());
    vertex_input_info.pVertexBindingDescriptions = binding_description.data();
    vertex_input_info.vertexAttributeDescriptionCount =
        static_cast<uint32>(attribute_descriptions.size());
    vertex_input_info.pVertexAttributeDescriptions = attribute_descriptions.data();

    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology               = vk::PrimitiveTopology::eTriangleList;
    input_assembly.primitiveRestartEnable = vk::False;

    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.pViewports    = nullptr;
    viewport_state.scissorCount  = 1;
    viewport_state.pScissors     = nullptr;

    vk::DynamicState dynamic_states[] = {
        vk::DynamicState::eViewport,
        vk::DynamicState::eScissor,
    };

    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.dynamicStateCount = 2;
    dynamic_state.pDynamicStates    = dynamic_states;

    vk::PipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.depthClampEnable        = vk::False;
    rasterizer.rasterizerDiscardEnable = vk::False;
    rasterizer.polygonMode             = vk::PolygonMode::eFill;
    rasterizer.lineWidth               = 1.0f;
    rasterizer.cullMode                = vk::CullModeFlagBits::eBack;
    rasterizer.frontFace               = vk::FrontFace::eCounterClockwise;
    rasterizer.depthBiasEnable         = vk::False;

    vk::PipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sampleShadingEnable  = vk::False;
    multisampling.rasterizationSamples = vk::SampleCountFlagBits::e1;

    const std::array color_blend_attachments = target_formats::opaque_blends();

    vk::PipelineColorBlendStateCreateInfo color_blending{};
    color_blending.logicOpEnable   = vk::False;
    color_blending.attachmentCount = gbuffer_formats::color_count;
    color_blending.pAttachments    = color_blend_attachments.data();

    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable       = vk::True;
    depth_stencil.depthWriteEnable      = vk::True;
    depth_stencil.depthCompareOp        = vk::CompareOp::eGreater;
    depth_stencil.depthBoundsTestEnable = vk::False;
    depth_stencil.stencilTestEnable     = vk::False;

    std::array<vk::DescriptorSetLayout, 7> descriptor_set_layouts = {
        uniform_descriptor_set_layout_,
        storage_descriptor_set_layout_,
        vacant_descriptor_set_layout_,
        point_lights_descriptor_set_layout_,
        palette_descriptor_set_layout_,
        occupancy_->get_descriptor_set_layout(),
        light_map_->get_layout()
    };

    vk::PipelineLayoutCreateInfo pipeline_layout_info{};
    vk::PushConstantRange world_push_range{};
    world_push_range.offset     = 0;
    world_push_range.size       = sizeof(world_push_constant_data);
    world_push_range.stageFlags = vk::ShaderStageFlagBits::eVertex;

    pipeline_layout_info.setLayoutCount = static_cast<uint32>(descriptor_set_layouts.size());
    pipeline_layout_info.pSetLayouts    = descriptor_set_layouts.data();
    pipeline_layout_info.pushConstantRangeCount = 1;
    pipeline_layout_info.pPushConstantRanges    = &world_push_range;

    pipeline_layout_ = vk_must(
        context_->get_device().createPipelineLayout(pipeline_layout_info),
        "failed to create pipeline layout"
    );

    const target_formats targets                    = world_targets_();
    const vk::PipelineRenderingCreateInfo rendering = targets.rendering_info();
    vk::GraphicsPipelineCreateInfo pipeline_info{};

    pipeline_info.stageCount          = 2;
    pipeline_info.pStages             = shader_stages;
    pipeline_info.pVertexInputState   = &vertex_input_info;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState      = &viewport_state;
    pipeline_info.pRasterizationState = &rasterizer;
    pipeline_info.pMultisampleState   = &multisampling;
    pipeline_info.pColorBlendState    = &color_blending;
    pipeline_info.pDepthStencilState  = &depth_stencil;
    pipeline_info.pDynamicState       = &dynamic_state;
    pipeline_info.layout              = pipeline_layout_;
    pipeline_info.pNext               = &rendering;
    pipeline_info.basePipelineHandle  = nullptr;

    graphics_pipeline_ = vk_must(
        context_->get_device().createGraphicsPipeline(nullptr, pipeline_info),
        "create graphics pipeline"
    );

    shader_stages[1] = mark_fragment_shader_->get_stage_info();
    marked_pipeline_ = vk_must(
        context_->get_device().createGraphicsPipeline(nullptr, pipeline_info),
        "create marked pipeline"
    );

    const target_formats forward_targets                    = scene_targets_();
    const vk::PipelineRenderingCreateInfo forward_rendering = forward_targets.rendering_info();
    color_blending.attachmentCount                          = 1;
    pipeline_info.pNext                                     = &forward_rendering;
    shader_stages[1]         = mark_forward_fragment_shader_->get_stage_info();
    marked_forward_pipeline_ = vk_must(
        context_->get_device().createGraphicsPipeline(nullptr, pipeline_info),
        "create forward marked pipeline"
    );
    pipeline_info.pNext = &rendering;

    vk::PipelineColorBlendAttachmentState color_blend_attachment = color_blend_attachments.front();
    color_blend_attachment.blendEnable                           = vk::True;
    color_blend_attachment.srcColorBlendFactor                   = vk::BlendFactor::eOne;
    color_blend_attachment.dstColorBlendFactor                   = vk::BlendFactor::eOne;
    color_blend_attachment.colorBlendOp                          = vk::BlendOp::eAdd;
    color_blend_attachment.srcAlphaBlendFactor                   = vk::BlendFactor::eZero;
    color_blend_attachment.dstAlphaBlendFactor                   = vk::BlendFactor::eOne;
    color_blend_attachment.alphaBlendOp                          = vk::BlendOp::eAdd;
    color_blending.attachmentCount                               = 1;
    color_blending.pAttachments                                  = &color_blend_attachment;

    const target_formats scene_targets                    = scene_targets_();
    const vk::PipelineRenderingCreateInfo scene_rendering = scene_targets.rendering_info();
    pipeline_info.pNext                                   = &scene_rendering;
    shader_stages[1] = overdraw_fragment_shader_->get_stage_info();

    overdraw_pipeline_ = vk_must(
        context_->get_device().createGraphicsPipeline(nullptr, pipeline_info),
        "create overdraw pipeline"
    );
    shader_stages[1] = fragment_shader_->get_stage_info();
}
auto renderer::create_wireframe_pipeline() -> void {
    vk::PipelineShaderStageCreateInfo shader_stages[] = {
        vertex_shader_->get_stage_info(), wireframe_fragment_shader_->get_stage_info()
    };

    auto binding_description    = quad::get_binding_descriptions();
    auto attribute_descriptions = quad::get_attribute_descriptions();

    vk::PipelineVertexInputStateCreateInfo vertex_input_info{};
    vertex_input_info.vertexBindingDescriptionCount =
        static_cast<uint32>(binding_description.size());
    vertex_input_info.pVertexBindingDescriptions = binding_description.data();
    vertex_input_info.vertexAttributeDescriptionCount =
        static_cast<uint32>(attribute_descriptions.size());
    vertex_input_info.pVertexAttributeDescriptions = attribute_descriptions.data();

    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology               = vk::PrimitiveTopology::eTriangleList;
    input_assembly.primitiveRestartEnable = vk::False;

    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.pViewports    = nullptr;
    viewport_state.scissorCount  = 1;
    viewport_state.pScissors     = nullptr;

    vk::DynamicState dynamic_states[] = {
        vk::DynamicState::eViewport,
        vk::DynamicState::eScissor,
    };

    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.dynamicStateCount = 2;
    dynamic_state.pDynamicStates    = dynamic_states;

    vk::PipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.depthClampEnable        = vk::False;
    rasterizer.rasterizerDiscardEnable = vk::False;
    rasterizer.polygonMode             = vk::PolygonMode::eLine;
    rasterizer.lineWidth               = 1.0f;
    rasterizer.cullMode                = vk::CullModeFlagBits::eNone;
    rasterizer.frontFace               = vk::FrontFace::eCounterClockwise;
    rasterizer.depthBiasEnable         = vk::False;

    vk::PipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sampleShadingEnable  = vk::False;
    multisampling.rasterizationSamples = vk::SampleCountFlagBits::e1;

    const std::array color_blend_attachments = target_formats::opaque_blends();

    vk::PipelineColorBlendStateCreateInfo color_blending{};
    color_blending.logicOpEnable   = vk::False;
    color_blending.attachmentCount = 1;
    color_blending.pAttachments    = color_blend_attachments.data();

    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable       = vk::True;
    depth_stencil.depthWriteEnable      = vk::True;
    depth_stencil.depthCompareOp        = vk::CompareOp::eGreater;
    depth_stencil.depthBoundsTestEnable = vk::False;
    depth_stencil.stencilTestEnable     = vk::False;

    const target_formats targets                    = scene_targets_();
    const vk::PipelineRenderingCreateInfo rendering = targets.rendering_info();
    vk::GraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.stageCount          = 2;
    pipeline_info.pStages             = shader_stages;
    pipeline_info.pVertexInputState   = &vertex_input_info;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState      = &viewport_state;
    pipeline_info.pRasterizationState = &rasterizer;
    pipeline_info.pMultisampleState   = &multisampling;
    pipeline_info.pColorBlendState    = &color_blending;
    pipeline_info.pDepthStencilState  = &depth_stencil;
    pipeline_info.pDynamicState       = &dynamic_state;
    pipeline_info.layout              = pipeline_layout_;
    pipeline_info.pNext               = &rendering;
    pipeline_info.basePipelineHandle  = nullptr;

    wireframe_pipeline_ = vk_must(
        context_->get_device().createGraphicsPipeline(nullptr, pipeline_info),
        "create wireframe pipeline"
    );
}

auto renderer::create_debug_pipeline() -> void {
    vk::PipelineShaderStageCreateInfo shader_stages[] = {
        debug_vertex_shader_->get_stage_info(), debug_fragment_shader_->get_stage_info()
    };

    auto binding_description    = debug_vertex::get_binding_descriptions();
    auto attribute_descriptions = debug_vertex::get_attribute_descriptions();

    vk::PipelineVertexInputStateCreateInfo vertex_input_info{};
    vertex_input_info.vertexBindingDescriptionCount =
        static_cast<uint32>(binding_description.size());
    vertex_input_info.pVertexBindingDescriptions = binding_description.data();
    vertex_input_info.vertexAttributeDescriptionCount =
        static_cast<uint32>(attribute_descriptions.size());
    vertex_input_info.pVertexAttributeDescriptions = attribute_descriptions.data();

    vk::PipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.topology               = vk::PrimitiveTopology::eLineList;
    input_assembly.primitiveRestartEnable = vk::False;

    vk::PipelineViewportStateCreateInfo viewport_state{};
    viewport_state.viewportCount = 1;
    viewport_state.pViewports    = nullptr;
    viewport_state.scissorCount  = 1;
    viewport_state.pScissors     = nullptr;

    vk::DynamicState dynamic_states[] = {
        vk::DynamicState::eViewport,
        vk::DynamicState::eScissor,
    };

    vk::PipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.dynamicStateCount = 2;
    dynamic_state.pDynamicStates    = dynamic_states;

    vk::PipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.depthClampEnable        = vk::False;
    rasterizer.rasterizerDiscardEnable = vk::False;
    rasterizer.polygonMode             = vk::PolygonMode::eFill;
    rasterizer.lineWidth               = 1.0f;
    rasterizer.cullMode                = vk::CullModeFlagBits::eBack;
    rasterizer.frontFace               = vk::FrontFace::eCounterClockwise;
    rasterizer.depthBiasEnable         = vk::False;

    vk::PipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sampleShadingEnable  = vk::False;
    multisampling.rasterizationSamples = vk::SampleCountFlagBits::e1;

    vk::PipelineColorBlendAttachmentState color_blend_attachment{};
    color_blend_attachment.colorWriteMask = vk::ColorComponentFlagBits::eR |
        vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB;
    color_blend_attachment.blendEnable = vk::False;

    vk::PipelineColorBlendStateCreateInfo color_blending{};
    color_blending.logicOpEnable   = vk::False;
    color_blending.attachmentCount = 1;
    color_blending.pAttachments    = &color_blend_attachment;

    vk::PipelineDepthStencilStateCreateInfo depth_stencil{};
    depth_stencil.depthTestEnable       = vk::True;
    depth_stencil.depthWriteEnable      = vk::False;
    depth_stencil.depthCompareOp        = vk::CompareOp::eGreater;
    depth_stencil.depthBoundsTestEnable = vk::False;
    depth_stencil.stencilTestEnable     = vk::False;

    vk::PipelineLayoutCreateInfo pipeline_layout_info{};
    pipeline_layout_info.setLayoutCount = 1;
    vk::PushConstantRange tonemap_range{};
    tonemap_range.offset     = 0;
    tonemap_range.size       = sizeof(vec4f);
    tonemap_range.stageFlags = vk::ShaderStageFlagBits::eFragment;

    pipeline_layout_info.pSetLayouts            = &uniform_descriptor_set_layout_;
    pipeline_layout_info.pushConstantRangeCount = 1;
    pipeline_layout_info.pPushConstantRanges    = &tonemap_range;

    debug_pipeline_layout_ = vk_must(
        context_->get_device().createPipelineLayout(pipeline_layout_info),
        "failed to create debug pipeline layout"
    );

    const target_formats targets                    = scene_targets_();
    const vk::PipelineRenderingCreateInfo rendering = targets.rendering_info();
    vk::GraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.stageCount          = 2;
    pipeline_info.pStages             = shader_stages;
    pipeline_info.pVertexInputState   = &vertex_input_info;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState      = &viewport_state;
    pipeline_info.pRasterizationState = &rasterizer;
    pipeline_info.pMultisampleState   = &multisampling;
    pipeline_info.pColorBlendState    = &color_blending;
    pipeline_info.pDepthStencilState  = &depth_stencil;
    pipeline_info.pDynamicState       = &dynamic_state;
    pipeline_info.layout              = debug_pipeline_layout_;
    pipeline_info.pNext               = &rendering;
    pipeline_info.basePipelineHandle  = nullptr;

    debug_pipeline_ = vk_must(
        context_->get_device().createGraphicsPipeline(nullptr, pipeline_info),
        "create debug pipeline"
    );

    input_assembly.topology = vk::PrimitiveTopology::eTriangleList;
    rasterizer.cullMode     = vk::CullModeFlagBits::eNone;

    depth_stencil.depthTestEnable = vk::False;

    color_blend_attachment.blendEnable         = vk::True;
    color_blend_attachment.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
    color_blend_attachment.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
    color_blend_attachment.colorBlendOp        = vk::BlendOp::eAdd;
    color_blend_attachment.srcAlphaBlendFactor = vk::BlendFactor::eOne;
    color_blend_attachment.dstAlphaBlendFactor = vk::BlendFactor::eZero;
    color_blend_attachment.alphaBlendOp        = vk::BlendOp::eAdd;

    debug_solid_pipeline_ = vk_must(
        context_->get_device().createGraphicsPipeline(nullptr, pipeline_info),
        "create debug solid pipeline"
    );
}

auto renderer::create_command_buffers() -> void {
    command_buffers_.resize(frames_in_flight);

    vk::CommandBufferAllocateInfo alloc_info{};
    alloc_info.commandPool        = context_->get_command_pool();
    alloc_info.level              = vk::CommandBufferLevel::ePrimary;
    alloc_info.commandBufferCount = static_cast<uint32>(command_buffers_.size());

    command_buffers_ = vk_must(
        context_->get_device().allocateCommandBuffers(alloc_info), "allocate command buffers"
    );
}

auto renderer::create_sync_objects() -> void {
    image_available_semaphores_.resize(frames_in_flight);
    render_finished_semaphores_.resize(swapchain_images_.size());
    in_flight_fences_.resize(frames_in_flight);

    vk::SemaphoreCreateInfo semaphore_info{};

    vk::FenceCreateInfo fence_info{};
    fence_info.flags = vk::FenceCreateFlagBits::eSignaled;

    for (std::size_t i = 0; i < frames_in_flight; i++) {
        image_available_semaphores_[i] = vk_must(
            context_->get_device().createSemaphore(semaphore_info),
            "failed to create synchronization objects for a frame"
        );
    }

    for (std::size_t i = 0; i < swapchain_images_.size(); i++) {
        render_finished_semaphores_[i] = vk_must(
            context_->get_device().createSemaphore(semaphore_info),
            "failed to create synchronization objects for a frame"
        );
    }

    for (std::size_t i = 0; i < frames_in_flight; i++) {
        in_flight_fences_[i] = vk_must(
            context_->get_device().createFence(fence_info),
            "failed to create synchronization objects for a frame"
        );
    }
}

auto renderer::create_uniform_buffers() -> void {
    vk::DeviceSize buffer_size = sizeof(uniform_buffer_object);
    uniform_buffers_.resize(frames_in_flight);

    for (std::size_t i = 0; i < frames_in_flight; i++) {
        uniform_buffers_[i] = std::make_unique<uniform_buffer>(*context_, buffer_size);
    }
}

auto renderer::create_descriptor_pool() -> void {
    constexpr uint32 MAX_DESCRIPTOR_SETS  = 512;
    constexpr uint32 STORAGE_BUFFER_COUNT = 1024;

    std::array pool_sizes = {
        vk::DescriptorPoolSize{
            vk::DescriptorType::eUniformBuffer, static_cast<uint32>(frames_in_flight * 11)
        },
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, STORAGE_BUFFER_COUNT},
        vk::DescriptorPoolSize{
            vk::DescriptorType::eCombinedImageSampler,
            static_cast<uint32>(frames_in_flight) + post_process::sampled_image_count +
                static_cast<uint32>(frames_in_flight * occupancy_clipmap::layout::level_count) +
                light_map::sampled_bindings + lighting_pass::sampled_inputs +
                lighting_pass::ray_inputs +
                (temporal_aa::sampled_inputs * temporal_aa::history_count) +
                (voxel_rays::sampled_bindings * voxel_rays::history_count) +
                light_candidates::sampled_inputs +
                (direct_rays::sampled_bindings * direct_rays::history_count) + 1 +
                point_lights::sampled_bindings + static_cast<uint32>(frames_in_flight)
        },
        vk::DescriptorPoolSize{
            vk::DescriptorType::eStorageImage,
            lighting_pass::storage_inputs +
                (temporal_aa::storage_outputs * temporal_aa::history_count) +
                (voxel_rays::storage_bindings * voxel_rays::history_count) +
                (direct_rays::image_bindings * direct_rays::history_count) +
                point_lights::storage_bindings + static_cast<uint32>(frames_in_flight)
        }
    };

    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags         = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.poolSizeCount = static_cast<uint32>(pool_sizes.size());
    pool_info.pPoolSizes    = pool_sizes.data();
    pool_info.maxSets       = MAX_DESCRIPTOR_SETS;

    descriptor_pool_ = vk_must(
        context_->get_device().createDescriptorPool(pool_info), "failed to create descriptor pool"
    );
}

auto renderer::create_vacant_descriptor_sets() -> void {
    std::vector layouts(frames_in_flight, vacant_descriptor_set_layout_);
    vacant_descriptor_sets_ = vk_must(
        context_->get_device().allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = static_cast<uint32>(frames_in_flight),
            .pSetLayouts        = layouts.data(),
        }),
        "allocate vacant descriptor sets"
    );
}

auto renderer::create_descriptor_sets() -> void {
    std::vector layouts(frames_in_flight, uniform_descriptor_set_layout_);
    vk::DescriptorSetAllocateInfo alloc_info{};
    alloc_info.descriptorPool     = descriptor_pool_;
    alloc_info.descriptorSetCount = static_cast<uint32>(frames_in_flight);
    alloc_info.pSetLayouts        = layouts.data();

    descriptor_sets_ = vk_must(
        context_->get_device().allocateDescriptorSets(alloc_info), "allocate descriptor sets"
    );

    for (std::size_t i = 0; i < frames_in_flight; i++) {
        vk::DescriptorBufferInfo ubo_buffer_info{};
        ubo_buffer_info.buffer = uniform_buffers_[i]->get_buffer();
        ubo_buffer_info.offset = 0;
        ubo_buffer_info.range  = sizeof(uniform_buffer_object);

        vk::WriteDescriptorSet descriptor_write{};
        descriptor_write.dstSet          = descriptor_sets_[i];
        descriptor_write.dstBinding      = 0;
        descriptor_write.dstArrayElement = 0;
        descriptor_write.descriptorType  = vk::DescriptorType::eUniformBuffer;
        descriptor_write.descriptorCount = 1;
        descriptor_write.pBufferInfo     = &ubo_buffer_info;

        context_->get_device().updateDescriptorSets(descriptor_write, nullptr);
    }
}

auto renderer::init_imgui() -> void {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io    = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    setup_imgui_style();

    constexpr bool install_callbacks = true;
    ImGui_ImplGlfw_InitForVulkan(
        static_cast<GLFWwindow*>(window_->native_handle()), install_callbacks
    );

    ImGui_ImplVulkan_InitInfo init_info = {};
    init_info.ApiVersion                = VK_API_VERSION_1_3;
    init_info.Instance                  = context_->get_instance();
    init_info.PhysicalDevice            = context_->get_physical_device();
    init_info.Device                    = context_->get_device();
    init_info.QueueFamily               = context_->get_queue_families().graphics_family.value();
    init_info.Queue                     = context_->get_graphics_queue();
    init_info.DescriptorPool            = imgui_descriptor_pool_;
    init_info.MinImageCount             = 2;
    init_info.ImageCount                = static_cast<uint32>(swapchain_images_.size());
    init_info.Allocator                 = nullptr;
    init_info.CheckVkResultFn           = nullptr;

    init_info.UseDynamicRendering                          = true;
    init_info.PipelineInfoMain.MSAASamples                 = VK_SAMPLE_COUNT_1_BIT;
    init_info.PipelineInfoMain.PipelineRenderingCreateInfo = VkPipelineRenderingCreateInfo{
        .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount    = 1,
        .pColorAttachmentFormats = reinterpret_cast<const VkFormat*>(&swapchain_image_format_),
    };

    if (!ImGui_ImplVulkan_Init(&init_info)) {
        throw std::runtime_error("failed to initialize imgui");
    }
}

auto renderer::setup_imgui_style() -> void {}

auto renderer::create_imgui_descriptor_pool() -> void {
    std::array pool_sizes = {
        vk::DescriptorPoolSize{vk::DescriptorType::eSampler, 1000},
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, 1000},
        vk::DescriptorPoolSize{vk::DescriptorType::eSampledImage, 1000},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageImage, 1000},
        vk::DescriptorPoolSize{vk::DescriptorType::eUniformTexelBuffer, 1000},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageTexelBuffer, 1000},
        vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, 1000},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, 1000},
        vk::DescriptorPoolSize{vk::DescriptorType::eUniformBufferDynamic, 1000},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBufferDynamic, 1000},
        vk::DescriptorPoolSize{vk::DescriptorType::eInputAttachment, 1000}
    };

    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags         = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.poolSizeCount = static_cast<uint32>(pool_sizes.size());
    pool_info.pPoolSizes    = pool_sizes.data();
    pool_info.maxSets       = 1000;

    imgui_descriptor_pool_ = vk_must(
        context_->get_device().createDescriptorPool(pool_info),
        "failed to create imgui descriptor pool"
    );
}

auto renderer::cleanup_imgui() -> void {
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    if (imgui_descriptor_pool_ != nullptr) {
        context_->get_device().destroyDescriptorPool(imgui_descriptor_pool_);
        imgui_descriptor_pool_ = nullptr;
    }
}

auto renderer::cleanup_descriptor_pool() -> void {
    if (descriptor_pool_ != nullptr) {
        context_->get_device().destroyDescriptorPool(descriptor_pool_);
        descriptor_pool_ = nullptr;
    }
}

auto renderer::cleanup_descriptor_set_layouts() -> void {
    if (storage_descriptor_set_layout_ != nullptr) {
        context_->get_device().destroyDescriptorSetLayout(storage_descriptor_set_layout_);
        storage_descriptor_set_layout_ = nullptr;
    }
    if (vacant_descriptor_set_layout_ != nullptr) {
        context_->get_device().destroyDescriptorSetLayout(vacant_descriptor_set_layout_);
        vacant_descriptor_set_layout_ = nullptr;
    }
    if (uniform_descriptor_set_layout_ != nullptr) {
        context_->get_device().destroyDescriptorSetLayout(uniform_descriptor_set_layout_);
        uniform_descriptor_set_layout_ = nullptr;
    }
}

auto renderer::cleanup_pipelines() -> void {
    if (marked_pipeline_ != nullptr) {
        context_->get_device().destroyPipeline(marked_pipeline_);
        marked_pipeline_ = nullptr;
    }
    if (marked_forward_pipeline_ != nullptr) {
        context_->get_device().destroyPipeline(marked_forward_pipeline_);
        marked_forward_pipeline_ = nullptr;
    }
    if (graphics_pipeline_ != nullptr) {
        context_->get_device().destroyPipeline(graphics_pipeline_);
        graphics_pipeline_ = nullptr;
    }
    if (wireframe_pipeline_ != nullptr) {
        context_->get_device().destroyPipeline(wireframe_pipeline_);
        wireframe_pipeline_ = nullptr;
    }
    if (overdraw_pipeline_ != nullptr) {
        context_->get_device().destroyPipeline(overdraw_pipeline_);
        overdraw_pipeline_ = nullptr;
    }
    if (pipeline_layout_ != nullptr) {
        context_->get_device().destroyPipelineLayout(pipeline_layout_);
        pipeline_layout_ = nullptr;
    }
}

auto renderer::cleanup_debug_pipeline() -> void {
    if (debug_solid_pipeline_ != nullptr) {
        context_->get_device().destroyPipeline(debug_solid_pipeline_);
        debug_solid_pipeline_ = nullptr;
    }
    if (debug_pipeline_ != nullptr) {
        context_->get_device().destroyPipeline(debug_pipeline_);
        debug_pipeline_ = nullptr;
    }
    if (debug_pipeline_layout_ != nullptr) {
        context_->get_device().destroyPipelineLayout(debug_pipeline_layout_);
        debug_pipeline_layout_ = nullptr;
    }
}

auto renderer::cleanup_swapchain() -> void {
    for (auto image_view : swapchain_image_views_) {
        context_->get_device().destroyImageView(image_view);
    }

    context_->get_device().destroySwapchainKHR(swapchain_);

    for (auto semaphore : image_available_semaphores_) {
        context_->get_device().destroySemaphore(semaphore);
    }
    for (auto semaphore : render_finished_semaphores_) {
        context_->get_device().destroySemaphore(semaphore);
    }

    for (auto fence : in_flight_fences_) {
        context_->get_device().destroyFence(fence);
    }
}

auto renderer::cleanup_color_resources() -> void {
    destroy_render_target(*context_, lit_);
    if (scene_image_view_ != nullptr) {
        context_->get_device().destroyImageView(scene_image_view_);
        scene_image_view_ = nullptr;
    }
    if (scene_image_ != nullptr) {
        context_->get_device().destroyImage(scene_image_);
        scene_image_ = nullptr;
    }
    if (scene_image_memory_ != nullptr) {
        context_->get_device().freeMemory(scene_image_memory_);
        scene_image_memory_ = nullptr;
    }
}

auto renderer::cleanup_depth_resources() -> void {
    if (depth_image_view_ != nullptr) {
        context_->get_device().destroyImageView(depth_image_view_);
        depth_image_view_ = nullptr;
    }
    if (depth_image_ != nullptr) {
        context_->get_device().destroyImage(depth_image_);
        depth_image_ = nullptr;
    }
    if (depth_image_memory_ != nullptr) {
        context_->get_device().freeMemory(depth_image_memory_);
        depth_image_memory_ = nullptr;
    }
}

auto renderer::recreate_swapchain() -> void {
    swapchain_stale_ = !has_drawable_surface();
    if (swapchain_stale_) {
        return;
    }

    wait_idle();

    cleanup_swapchain();
    cleanup_color_resources();
    cleanup_depth_resources();

    create_swapchain();
    create_image_views();
    create_color_resources();
    create_depth_resources();
    track_frame_resources_();
    create_sync_objects();

    post_process_->resize(swapchain_extent_, scene_image_view_);
    bind_lighting_inputs_();
    showcase_->resize(swapchain_extent_);
    sprites_->point_sheet(showcase_sheet_, showcase_->get_view());

    current_frame_       = 0;
    current_image_index_ = 0;
}

auto renderer::render_world_pass(
    world_type& world, const camera& camera
) -> void {
    const bool resolves = taa_active_(camera);
    if (resolves) {
        const vec2f offset = halton_jitter(jitter_frame_++);
        jitter_            = vec2f{
            2.0F * offset.x / static_cast<float32>(render_extent_.width),
            2.0F * offset.y / static_cast<float32>(render_extent_.height),
        };
    } else {
        jitter_ = vec2f{0.0F, 0.0F};
    }

    const mat4f view_projection = camera.get_projection_matrix() * camera.get_view_matrix();
    if (!motion_primed_) {
        previous_view_projection_ = view_projection;
        previous_wind_            = wind_push_();
        motion_primed_            = true;
    }

    stats_.timing.world_pass_uniform_ms = measure_ms([&] { update_uniform_buffer(world, camera); });

    const vec3f sky = scene_from_display(
        vec3f{clear_color_.x, clear_color_.y, clear_color_.z}, tonemap_settings_
    );
    const vec4f sky_clear{sky.x, sky.y, sky.z, 0.0f};

    if (draws_forward_(camera)) {
        const vec4f scene_clear =
            debug_view_ == debug_view::overdraw ? vec4f{0.0f, 0.0f, 0.0f, 0.0f} : sky_clear;
        render_forward_(world, camera, scene_clear);
        stats_.timing.world_pass_debug_ms = measure_ms([&] { render_overlay_(false); });
        resolve_taa_(false);
        taa_fresh_  = true;
        rays_fresh_ = true;
    } else {
        render_deferred_(world, camera, sky_clear);
        const bool onto_scene             = !upscales_();
        stats_.timing.world_pass_debug_ms = measure_ms([&] {
            if (!onto_scene) {
                render_overlay_(false);
            }
        });
        resolve_taa_(resolves);
        if (onto_scene) {
            stats_.timing.world_pass_debug_ms = measure_ms([&] { render_overlay_(true); });
        }
    }

    previous_view_projection_ = view_projection;
    previous_wind_            = wind_push_();
}

auto renderer::taa_active_(
    const camera& camera
) const -> bool {
    return taa_settings_.enabled && debug_view_ == debug_view::off && !draws_forward_(camera);
}

auto renderer::resolve_taa_(
    bool active
) -> void {
    taa_->advance();
    const std::array images{
        image_use{.image = lit_target_, .how = accesses::compute_sampled},
        image_use{.image = depth_target_, .how = accesses::compute_sampled},
        image_use{.image = motion_target_, .how = accesses::compute_sampled},
        image_use{.image = history_targets_[taa_->read_slot()], .how = accesses::compute_sampled},
        image_use{
            .image    = history_targets_[taa_->written_slot()],
            .how      = accesses::compute_storage_write,
            .discards = true,
        },
        image_use{.image = scene_target_, .how = accesses::compute_storage_write, .discards = true},
    };

    auto cmd = command_buffers_[current_frame_];
    graph_.run(cmd, frame_pass{.name = "taa", .images = images}, [&] {
        gpu_timer_->begin(cmd, gpu_stage::taa);
        taa_->dispatch(cmd, descriptor_sets_[current_frame_], taa_settings_, !active || taa_fresh_);
        gpu_timer_->end(cmd, gpu_stage::taa);
    });
    taa_fresh_ = !active;
}

auto renderer::draws_forward_(
    const camera& camera
) const -> bool {
    return current_render_mode_ != render_mode::lit || debug_view_ == debug_view::overdraw ||
        (debug_view_ == debug_view::occupancy && !camera.is_orthographic());
}

auto renderer::render_forward_(
    world_type& world, const camera& camera, vec4f scene_clear
) -> void {
    vk::RenderingAttachmentInfo color{};
    color.imageView   = lit_.view;
    color.imageLayout = accesses::color_target.layout;
    color.loadOp      = vk::AttachmentLoadOp::eClear;
    color.storeOp     = vk::AttachmentStoreOp::eStore;
    color.clearValue.color =
        vk::ClearColorValue{std::array{scene_clear.x, scene_clear.y, scene_clear.z, scene_clear.w}};

    vk::RenderingAttachmentInfo depth{};
    depth.imageView               = depth_image_view_;
    depth.imageLayout             = accesses::depth_target.layout;
    depth.loadOp                  = vk::AttachmentLoadOp::eClear;
    depth.storeOp                 = vk::AttachmentStoreOp::eStore;
    depth.clearValue.depthStencil = vk::ClearDepthStencilValue{0.0f, 0};

    vk::RenderingInfo rendering{};
    rendering.renderArea           = vk::Rect2D{{0, 0}, render_extent_};
    rendering.layerCount           = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments    = &color;
    rendering.pDepthAttachment     = &depth;

    const std::array images{
        image_use{.image = depth_target_, .how = accesses::depth_target, .discards = true},
        image_use{.image = lit_target_, .how = accesses::color_target, .discards = true},
    };
    const std::array buffers{
        buffer_use{.buffer = mesh_data_, .how = accesses::geometry_read},
        buffer_use{.buffer = draw_lists_, .how = accesses::indirect_read},
    };

    auto cmd = command_buffers_[current_frame_];
    graph_.run(cmd, frame_pass{.name = "forward", .images = images, .buffers = buffers}, [&] {
        cmd.beginRendering(rendering);
        cover_(render_extent_);

        stats_.timing.world_pass_geometry_ms = measure_ms([&] {
            gpu_timer_->begin(cmd, gpu_stage::world_geometry);
            frame_probe_->begin(cmd);
            render_world(world, camera);
            frame_probe_->end(cmd);
            gpu_timer_->end(cmd, gpu_stage::world_geometry);
        });

        cmd.endRendering();
    });
}

auto renderer::render_deferred_(
    world_type& world, const camera& camera, vec4f sky
) -> void {
    const std::array<vk::ImageView, gbuffer_formats::color_count> views{
        gbuffer_->albedo().view,
        gbuffer_->normal().view,
        gbuffer_->shading().view,
        gbuffer_->motion().view,
    };
    std::array<vk::RenderingAttachmentInfo, gbuffer_formats::color_count> colors{};
    for (uint32 i = 0; i < gbuffer_formats::color_count; ++i) {
        colors[i].imageView        = views[i];
        colors[i].imageLayout      = accesses::color_target.layout;
        colors[i].loadOp           = vk::AttachmentLoadOp::eClear;
        colors[i].storeOp          = vk::AttachmentStoreOp::eStore;
        colors[i].clearValue.color = vk::ClearColorValue{std::array{0.0f, 0.0f, 0.0f, 0.0f}};
    }

    vk::RenderingAttachmentInfo depth{};
    depth.imageView               = depth_image_view_;
    depth.imageLayout             = accesses::depth_target.layout;
    depth.loadOp                  = vk::AttachmentLoadOp::eClear;
    depth.storeOp                 = vk::AttachmentStoreOp::eStore;
    depth.clearValue.depthStencil = vk::ClearDepthStencilValue{0.0f, 0};

    vk::RenderingInfo rendering{};
    rendering.renderArea           = vk::Rect2D{{0, 0}, render_extent_};
    rendering.layerCount           = 1;
    rendering.colorAttachmentCount = gbuffer_formats::color_count;
    rendering.pColorAttachments    = colors.data();
    rendering.pDepthAttachment     = &depth;

    const std::array written{
        image_use{.image = depth_target_, .how = accesses::depth_target, .discards = true},
        image_use{.image = albedo_target_, .how = accesses::color_target, .discards = true},
        image_use{.image = normal_target_, .how = accesses::color_target, .discards = true},
        image_use{.image = shading_target_, .how = accesses::color_target, .discards = true},
        image_use{.image = motion_target_, .how = accesses::color_target, .discards = true},
    };
    const std::array buffers{
        buffer_use{.buffer = mesh_data_, .how = accesses::geometry_read},
        buffer_use{.buffer = draw_lists_, .how = accesses::indirect_read},
    };

    auto cmd = command_buffers_[current_frame_];
    graph_.run(cmd, frame_pass{.name = "geometry", .images = written, .buffers = buffers}, [&] {
        cmd.beginRendering(rendering);
        cover_(render_extent_);

        stats_.timing.world_pass_geometry_ms = measure_ms([&] {
            gpu_timer_->begin(cmd, gpu_stage::world_geometry);
            frame_probe_->begin(cmd);
            render_world(world, camera);
            frame_probe_->end(cmd);
            gpu_timer_->end(cmd, gpu_stage::world_geometry);
        });

        cmd.endRendering();
    });

    const bool tiled = tiles_lit_();
    if (!tiled) {
        gather_light_candidates_();
    }
    const uint32 traced    = trace_rays_();
    const bool points_live = tiled && trace_point_lights_();
    if (!tiled) {
        trace_direct_();
    }

    const std::array lit{
        image_use{.image = ray_light_target_, .how = accesses::compute_storage_read},
        image_use{.image = direct_light_target_, .how = accesses::compute_storage_read},
        image_use{.image = point_light_target_, .how = accesses::compute_storage_read},
        image_use{.image = depth_target_, .how = accesses::compute_sampled},
        image_use{.image = albedo_target_, .how = accesses::compute_sampled},
        image_use{.image = normal_target_, .how = accesses::compute_sampled},
        image_use{.image = shading_target_, .how = accesses::compute_sampled},
        image_use{.image = motion_target_, .how = accesses::compute_sampled},
        image_use{.image = lit_target_, .how = accesses::compute_storage_write, .discards = true},
    };
    graph_.run(cmd, frame_pass{.name = "lighting", .images = lit}, [&] {
        gpu_timer_->begin(cmd, gpu_stage::lighting);
        lighting_->dispatch(
            cmd,
            lighting_sets{
                .uniform    = descriptor_sets_[current_frame_],
                .occupancy  = occupancy_->get_descriptor_set(current_frame_),
                .lights     = light_sources_->get_descriptor_set(current_frame_),
                .emitters   = static_emitters_->get_set(current_frame_),
                .candidates = light_candidates_->get_read_set(),
                .light_map  = light_map_->get_set(),
                .sun_map    = sun_map_->get_set(current_frame_),
            },
            lighting_push{
                .sky = sky,
                .extent =
                    vec4<uint32>{render_extent_.width, render_extent_.height, traced, 0},
                .rays = vec4f{
                    std::clamp(ray_settings_.ao_strength, 0.0F, 1.0F),
                    direct_bounce,
                    tiled ? 1.0F : 0.0F,
                    points_live ? 1.0F : 0.0F
                },
            }
        );
        gpu_timer_->end(cmd, gpu_stage::lighting);
    });
}

auto renderer::gather_light_candidates_() -> void {
    const std::array read{
        image_use{.image = depth_target_, .how = accesses::compute_sampled},
        image_use{.image = normal_target_, .how = accesses::compute_sampled},
    };
    auto cmd = command_buffers_[current_frame_];
    graph_.run(cmd, frame_pass{.name = "light candidates", .images = read}, [&] {
        gpu_timer_->begin(cmd, gpu_stage::light_candidates);
        light_candidates_->record(
            cmd,
            light_candidates_sets{
                .uniform  = descriptor_sets_[current_frame_],
                .lights   = light_sources_->get_descriptor_set(current_frame_),
                .emitters = static_emitters_->get_set(current_frame_),
            },
            light_candidates_push{
                .frame =
                    vec4<uint32>{
                        render_extent_.width,
                        render_extent_.height,
                        static_cast<uint32>(frame_counter_),
                        0
                    },
            },
            current_frame_
        );
        gpu_timer_->end(cmd, gpu_stage::light_candidates);
    });
}

auto renderer::build_light_shadows_(
    vk::CommandBuffer cmd
) -> void {
    constexpr int32 chunk_voxels         = occupancy_clipmap_layout::chunk_voxels;
    const point_light_settings& settings = point_light_set_->get_settings();
    const std::span<const model_ray_entry> models = model_rays_->get_entries();
    light_shadow_side_                   = 0;
    light_shadow_builds_                 = 0;
    if (!tiles_lit_() || settings.shadows.mode == light_shadow_mode::rays ||
        point_light_set_->count() == 0) {
        light_shadow_cache_.forget();
        light_shadow_models_.assign(models.begin(), models.end());
        return;
    }

    float32 widest = 0.0F;
    light_shadow_keys_.clear();
    for (const gpu_point_light& light : point_light_set_->mirror()) {
        widest = std::max(widest, light.range);
        light_shadow_keys_.push_back(
            {.position = light.position, .range = light.range, .skip_model = light.skip_model}
        );
    }
    light_shadow_side_ = light_shadow_side(widest, settings.shadows);

    const vec3i base   = occupancy_->centre_chunk();
    const vec3f offset = vec3f{base * chunk_voxels};
    light_shadow_dirty_.clear();
    for (const packed_change& packed : occupancy_->packed_changes()) {
        const vec3f low = vec3f{packed.change.chunk * chunk_voxels};
        light_shadow_box box{.low = low, .high = low + vec3f{static_cast<float32>(chunk_voxels)}};
        if (packed.change.whole_column) {
            box.low.y  = -std::numeric_limits<float32>::max();
            box.high.y = std::numeric_limits<float32>::max();
        }
        light_shadow_dirty_.push_back(box);
    }
    light_shadow_moved_models(light_shadow_models_, models, offset, light_shadow_dirty_);
    light_shadow_models_.assign(models.begin(), models.end());

    const light_shadow_plan* plan =
        &light_shadow_cache_.plan(light_shadow_keys_, light_shadow_side_, base, light_shadow_dirty_);
    if (light_shadow_maps_->grow(plan->capacity, light_shadow_side_)) {
        light_shadow_cache_.forget();
        plan = &light_shadow_cache_.plan(
            light_shadow_keys_, light_shadow_side_, base, light_shadow_dirty_
        );
    }
    light_shadow_builds_ = static_cast<uint32>(plan->builds.size());

    gpu_timer_->begin(cmd, gpu_stage::light_shadows);
    light_shadow_maps_->record(
        cmd,
        light_shadow_sets{
            .uniform   = descriptor_sets_[current_frame_],
            .tiles     = light_tiles_->get_data_set(),
            .occupancy = occupancy_->get_descriptor_set(current_frame_),
            .models    = model_rays_->get_set(current_frame_),
        },
        *plan,
        light_shadow_side_,
        current_frame_
    );
    gpu_timer_->end(cmd, gpu_stage::light_shadows);
}

auto renderer::trace_point_lights_() -> bool {
    auto cmd = command_buffers_[current_frame_];
    light_tiles_->collect_stats(current_frame_);
    if (point_light_set_->count() == 0) {
        light_tiles_->mark_idle();
        return false;
    }

    const point_light_settings& settings = point_light_set_->get_settings();
    light_tiles_push push                = light_tiles_push_of(
        extent_of(render_extent_),
        point_light_set_->mask_words(),
        point_light_set_->count(),
        settings.max_rays,
        settings.half_resolution ? point_lights::visibility_scale : 1U,
        settings.min_contribution
    );
    push.shadow = vec4<uint32>{
        light_shadow_side_ == 0 ? 0U : static_cast<uint32>(settings.shadows.mode),
        light_shadow_side_,
        0,
        0,
    };

    const std::array tiled{
        image_use{.image = depth_target_, .how = accesses::compute_sampled},
    };
    const std::array shaded{
        image_use{.image = depth_target_, .how = accesses::compute_sampled},
        image_use{.image = normal_target_, .how = accesses::compute_sampled},
        image_use{
            .image = point_light_target_, .how = accesses::compute_storage_write, .discards = true
        },
        image_use{
            .image    = point_visibility_target_,
            .how      = accesses::compute_storage_write,
            .discards = true
        },
    };

    gpu_timer_->begin(cmd, gpu_stage::light_tiles);
    graph_.run(cmd, frame_pass{.name = "light tiles", .images = tiled}, [&] {
        light_tiles_->clear_counters(cmd);
        light_tiles_->record(cmd, descriptor_sets_[current_frame_], push);
    });
    gpu_timer_->end(cmd, gpu_stage::light_tiles);

    const point_lights_sets sets{
        .uniform   = descriptor_sets_[current_frame_],
        .tiles     = light_tiles_->get_data_set(),
        .occupancy = occupancy_->get_descriptor_set(current_frame_),
        .models    = model_rays_->get_set(current_frame_),
        .shadows   = light_shadow_maps_->get_set(current_frame_),
    };
    gpu_timer_->begin(cmd, gpu_stage::point_lights);
    graph_.run(cmd, frame_pass{.name = "point lights", .images = shaded}, [&] {
        point_lights_->record_trace(cmd, sets, push);
    });
    gpu_timer_->end(cmd, gpu_stage::point_lights);
    gpu_timer_->begin(cmd, gpu_stage::point_resolve);
    point_lights_->record_resolve(cmd, sets, push);
    gpu_timer_->end(cmd, gpu_stage::point_resolve);

    light_tiles_->record_readback(cmd, current_frame_);
    return true;
}

auto renderer::trace_direct_() -> void {
    const uint32 flags = (direct_fresh_ ? direct_flags::fresh : 0U) |
        (debug_view_ == debug_view::direct_raw ? direct_flags::raw : 0U);
    const direct_rays_push push =
        direct_rays_push_of(extent_of(render_extent_), direct_frame_, flags);

    if (auto verified = direct_rays_->take_verified(current_frame_)) {
        direct_verified_ = std::move(verified);
    }

    direct_rays_->advance();
    const direct_rays_sets sets{
        .uniform    = descriptor_sets_[current_frame_],
        .occupancy  = occupancy_->get_descriptor_set(current_frame_),
        .lights     = light_sources_->get_descriptor_set(current_frame_),
        .emitters   = static_emitters_->get_set(current_frame_),
        .candidates = light_candidates_->get_read_set(),
        .models     = model_rays_->get_set(current_frame_),
    };
    auto cmd = command_buffers_[current_frame_];

    const uint32 written = direct_rays_->written_slot();
    const uint32 read    = direct_rays_->read_slot();
    const std::array sampled{
        image_use{.image = depth_target_, .how = accesses::compute_sampled},
        image_use{.image = normal_target_, .how = accesses::compute_sampled},
        image_use{.image = motion_target_, .how = accesses::compute_sampled},
    };
    const std::array shaded{
        image_use{.image = depth_target_, .how = accesses::compute_sampled},
        image_use{.image = normal_target_, .how = accesses::compute_sampled},
        image_use{.image = direct_raw_target_, .how = accesses::compute_storage_write},
    };
    const std::array gathered{
        image_use{.image = depth_target_, .how = accesses::compute_sampled},
        image_use{.image = normal_target_, .how = accesses::compute_sampled},
        image_use{.image = motion_target_, .how = accesses::compute_sampled},
        image_use{.image = direct_raw_target_, .how = accesses::compute_storage_read},
        image_use{.image = direct_history_targets_[read], .how = accesses::compute_storage_read},
        image_use{.image = direct_depth_targets_[read], .how = accesses::compute_storage_read},
        image_use{
            .image = direct_history_targets_[written], .how = accesses::compute_storage_write
        },
        image_use{.image = direct_depth_targets_[written], .how = accesses::compute_storage_write},
        image_use{.image = direct_light_target_, .how = accesses::compute_storage_write},
    };
    const std::array settled{
        image_use{.image = normal_target_, .how = accesses::compute_sampled},
        image_use{.image = direct_history_targets_[written], .how = accesses::compute_storage_read},
        image_use{.image = direct_depth_targets_[written], .how = accesses::compute_storage_read},
        image_use{.image = direct_light_target_, .how = accesses::compute_storage_write},
    };

    gpu_timer_->begin(cmd, gpu_stage::direct_rays);
    graph_.run(cmd, frame_pass{.name = "direct_sample", .images = sampled}, [&] {
        direct_rays_->sample(cmd, sets, push);
    });
    graph_.run(cmd, frame_pass{.name = "direct_shade", .images = shaded}, [&] {
        direct_rays_->shade(cmd, sets, push);
    });
    gpu_timer_->end(cmd, gpu_stage::direct_rays);

    gpu_timer_->begin(cmd, gpu_stage::direct_denoise);
    graph_.run(cmd, frame_pass{.name = "direct_accumulate", .images = gathered}, [&] {
        direct_rays_->accumulate(cmd, sets, push);
    });
    graph_.run(cmd, frame_pass{.name = "direct_settle", .images = settled}, [&] {
        direct_rays_->settle(cmd, sets, push);
    });
    gpu_timer_->end(cmd, gpu_stage::direct_denoise);

    if (direct_verify_wanted_) {
        const std::array verified{
            image_use{.image = depth_target_, .how = accesses::compute_sampled},
            image_use{.image = normal_target_, .how = accesses::compute_sampled},
            image_use{
                .image = direct_history_targets_[written], .how = accesses::compute_storage_read
            },
        };
        graph_.run(cmd, frame_pass{.name = "direct_reference", .images = verified}, [&] {
            direct_rays_->verify(cmd, sets, push, current_frame_);
        });
        direct_verify_wanted_ = false;
    }

    ++direct_frame_;
    direct_fresh_ = false;
}

auto renderer::trace_rays_() -> uint32 {
    const vec3f radiance = directional_radiance(directional_light_settings_);
    const vec3f toward   = -directional_light_settings_.direction;

    const vec3f toward_light =
        math::length(toward) > 0.0F ? math::normalize(toward) : vec3f{0.0F, 1.0F, 0.0F};

    const ray_frame frame{
        .toward_light  = toward_light,
        .key_light_lit = std::max({radiance.x, radiance.y, radiance.z}) > key_light_dark,
        .fresh         = rays_fresh_,
        .sun_turned    = key_light_jumped(sun_traced_toward_, toward_light),
        .frame         = ray_frame_,
    };
    voxel_rays_push push = voxel_rays_push_of(ray_settings_, frame, extent_of(render_extent_));

    const uint32 flags = push.extent.w;
    const bool sun     = (flags & ray_flags::sun) != 0;
    const bool lit     = sun && (flags & ray_flags::sun_idle) == 0;
    const bool ambient = (flags & ray_flags::ambient) != 0;
    if (!sun) {
        sun_traced_toward_.reset();
    } else if (lit) {
        sun_traced_toward_ = toward_light;
    }
    const bool mapped = sun && !ambient && ray_settings_.sun_map;
    if (!mapped) {
        sun_map_->forget();
    }
    if ((!sun && !ambient) || (mapped && !lit)) {
        rays_fresh_ = true;
        return 0;
    }

    const voxel_rays_sets sets{
        .uniform   = descriptor_sets_[current_frame_],
        .occupancy = occupancy_->get_descriptor_set(current_frame_),
        .models    = model_rays_->get_set(current_frame_),
        .light_map = light_map_->get_set(),
    };
    auto cmd = command_buffers_[current_frame_];

    constexpr uint32 light_sun_rays = 1U << 0U;
    constexpr uint32 light_ao_rays  = 1U << 1U;
    constexpr uint32 light_sun_map  = 1U << 2U;

    if (mapped) {
        constexpr int32 chunk_voxels = occupancy_clipmap_layout::chunk_voxels;
        const vec3i base_chunk       = occupancy_->centre_chunk();
        const bool world_changed     = std::ranges::any_of(
            occupancy_->packed_changes(), [&](const packed_change& packed) {
                return sun_map_reaches(
                    sun_map_eye_, packed.change.chunk, packed.change.whole_column
                );
            }
        );
        sun_map_->plan(
            sun_map_view{
                .eye    = sun_map_eye_,
                .base   = base_chunk * chunk_voxels,
                .toward = toward_light,
                .fresh  = rays_fresh_ || frame.sun_turned,
                .world_changed = world_changed,
                .tick   = ray_frame_,
                .models = model_rays_->get_entries(),
            },
            sun_map_settings_,
            penumbra_spread(ray_settings_.sun_disc_radius),
            current_frame_
        );
        gpu_timer_->begin(cmd, gpu_stage::sun_map);
        sun_map_->record(
            cmd,
            sun_map_sets{
                .uniform   = sets.uniform,
                .occupancy = sets.occupancy,
                .models    = sets.models,
            },
            current_frame_
        );
        gpu_timer_->end(cmd, gpu_stage::sun_map);

        ++ray_frame_;
        rays_fresh_ = false;
        return light_sun_map;
    }

    rays_->advance();
    const uint32 written = rays_->written_slot();
    const uint32 read    = rays_->read_slot();
    const std::array traced{
        image_use{.image = depth_target_, .how = accesses::compute_sampled},
        image_use{.image = normal_target_, .how = accesses::compute_sampled},
        image_use{.image = motion_target_, .how = accesses::compute_sampled},
        image_use{.image = ray_history_targets_[read], .how = accesses::compute_storage_read},
        image_use{.image = ray_depth_targets_[read], .how = accesses::compute_storage_read},
        image_use{.image = traced_sun_target_, .how = accesses::compute_storage_write},
        image_use{.image = traced_ambient_target_, .how = accesses::compute_storage_write},
    };
    graph_.run(cmd, frame_pass{.name = "trace_rays", .images = traced}, [&] {
        if (lit) {
            gpu_timer_->begin(cmd, gpu_stage::sun_rays);
            rays_->trace_sun(cmd, sets, push);
            gpu_timer_->end(cmd, gpu_stage::sun_rays);
        }
        if (ambient) {
            gpu_timer_->begin(cmd, gpu_stage::ao_rays);
            rays_->trace_ambient(cmd, sets, push);
            gpu_timer_->end(cmd, gpu_stage::ao_rays);
        }
    });

    const std::array gathered{
        image_use{.image = depth_target_, .how = accesses::compute_sampled},
        image_use{.image = normal_target_, .how = accesses::compute_sampled},
        image_use{.image = motion_target_, .how = accesses::compute_sampled},
        image_use{.image = traced_sun_target_, .how = accesses::compute_storage_read},
        image_use{.image = traced_ambient_target_, .how = accesses::compute_storage_read},
        image_use{.image = ray_history_targets_[read], .how = accesses::compute_storage_read},
        image_use{.image = ray_depth_targets_[read], .how = accesses::compute_storage_read},
        image_use{.image = ray_history_targets_[written], .how = accesses::compute_storage_write},
        image_use{.image = ray_depth_targets_[written], .how = accesses::compute_storage_write},
        image_use{.image = ray_light_target_, .how = accesses::compute_storage_write},
    };
    const std::array settled{
        image_use{.image = depth_target_, .how = accesses::compute_sampled},
        image_use{.image = normal_target_, .how = accesses::compute_sampled},
        image_use{.image = motion_target_, .how = accesses::compute_sampled},
        image_use{.image = traced_sun_target_, .how = accesses::compute_storage_read},
        image_use{.image = traced_ambient_target_, .how = accesses::compute_storage_read},
        image_use{.image = ray_history_targets_[read], .how = accesses::compute_storage_read},
        image_use{.image = ray_depth_targets_[read], .how = accesses::compute_storage_read},
        image_use{.image = ray_history_targets_[written], .how = accesses::compute_storage_read},
        image_use{.image = ray_depth_targets_[written], .how = accesses::compute_storage_read},
        image_use{.image = ray_light_target_, .how = accesses::compute_storage_write},
    };

    gpu_timer_->begin(cmd, gpu_stage::ray_denoise);
    graph_.run(cmd, frame_pass{.name = "ray_accumulate", .images = gathered}, [&] {
        rays_->accumulate(cmd, sets, push);
    });
    gpu_timer_->end(cmd, gpu_stage::ray_denoise);
    gpu_timer_->begin(cmd, gpu_stage::ray_settle);
    graph_.run(cmd, frame_pass{.name = "ray_settle", .images = settled}, [&] {
        rays_->settle(cmd, sets, push);
    });
    gpu_timer_->end(cmd, gpu_stage::ray_settle);

    ++ray_frame_;
    rays_fresh_ = false;

    return (sun ? light_sun_rays : 0U) | (ambient ? light_ao_rays : 0U);
}

auto renderer::render_overlay_(
    bool onto_scene
) -> void {
    if (!draws_overlays_()) {
        return;
    }

    vk::RenderingAttachmentInfo color{};
    color.imageView   = onto_scene ? scene_image_view_ : lit_.view;
    color.imageLayout = accesses::color_target.layout;
    color.loadOp      = vk::AttachmentLoadOp::eLoad;
    color.storeOp     = vk::AttachmentStoreOp::eStore;

    vk::RenderingAttachmentInfo depth{};
    depth.imageView   = depth_image_view_;
    depth.imageLayout = accesses::depth_target.layout;
    depth.loadOp      = vk::AttachmentLoadOp::eLoad;
    depth.storeOp     = vk::AttachmentStoreOp::eStore;

    vk::RenderingInfo rendering{};
    rendering.renderArea           = vk::Rect2D{{0, 0}, render_extent_};
    rendering.layerCount           = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments    = &color;
    rendering.pDepthAttachment     = &depth;

    const std::array images{
        image_use{.image = depth_target_, .how = accesses::depth_target},
        image_use{.image = onto_scene ? scene_target_ : lit_target_, .how = accesses::color_target},
    };

    auto cmd = command_buffers_[current_frame_];
    graph_.run(cmd, frame_pass{.name = "overlay", .images = images}, [&] {
        cmd.beginRendering(rendering);
        cover_(render_extent_);

        gpu_timer_->begin(cmd, gpu_stage::overlay);
        render_debug_primitives();
        render_debug_solids();
        gpu_timer_->end(cmd, gpu_stage::overlay);

        cmd.endRendering();
    });
}

auto renderer::cover_(
    vk::Extent2D extent
) -> void {
    vk::Viewport viewport{};
    viewport.x        = 0.0f;
    viewport.y        = 0.0f;
    viewport.width    = static_cast<float>(extent.width);
    viewport.height   = static_cast<float>(extent.height);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;

    command_buffers_[current_frame_].setViewport(0, viewport);

    vk::Rect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = extent;

    command_buffers_[current_frame_].setScissor(0, scissor);
}

auto renderer::render_post_() -> void {
    const auto cmd = command_buffers_[current_frame_];

    const std::array scene_read{
        image_use{.image = scene_target_, .how = accesses::fragment_sampled},
    };
    gpu_timer_->begin(cmd, gpu_stage::bloom);
    graph_.run(cmd, frame_pass{.name = "bloom", .images = scene_read}, [&] {
        if (bloom_settings_.enabled) {
            post_process_->record_bloom(cmd);
        }
    });
    gpu_timer_->end(cmd, gpu_stage::bloom);

    vk::RenderingAttachmentInfo shown{};
    shown.imageView   = swapchain_image_views_[current_image_index_];
    shown.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    shown.loadOp      = vk::AttachmentLoadOp::eDontCare;
    shown.storeOp     = vk::AttachmentStoreOp::eStore;

    vk::RenderingInfo rendering{};
    rendering.renderArea           = vk::Rect2D{{0, 0}, swapchain_extent_};
    rendering.layerCount           = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments    = &shown;

    const std::array composed{
        image_use{.image = scene_target_, .how = accesses::fragment_sampled},
        image_use{
            .image    = shown_targets_[current_image_index_],
            .how      = accesses::color_target,
            .discards = true,
        },
    };
    graph_.run(cmd, frame_pass{.name = "composite", .images = composed}, [&] {
        cmd.beginRendering(rendering);
        cover_(swapchain_extent_);

        gpu_timer_->begin(cmd, gpu_stage::composite);
        post_process_->draw_composite(
            cmd,
            tonemap_settings_,
            bloom_settings_,
            debug_view_ == debug_view::overdraw ? overdraw_view_full_scale : 0.0f
        );
        gpu_timer_->end(cmd, gpu_stage::composite);

        if (draws_interface_()) {
            sprites_->draw(cmd, current_frame_, swapchain_extent_);
        }

        stats_.timing.world_pass_imgui_ms = measure_ms([&] {
            gpu_timer_->begin(cmd, gpu_stage::world_imgui);
            render_imgui();
            gpu_timer_->end(cmd, gpu_stage::world_imgui);
        });

        cmd.endRendering();
    });
}

auto renderer::hand_to_present_() -> void {
    const std::array shown{
        image_use{.image = shown_targets_[current_image_index_], .how = accesses::present},
    };
    graph_.record(
        command_buffers_[current_frame_],
        graph_.plan(frame_pass{.name = "present", .images = shown})
    );
}

auto renderer::world_targets_() const -> target_formats {
    return gbuffer::targets(depth_format_);
}

auto renderer::scene_targets_() const -> target_formats {
    return target_formats{
        .colors      = {post_process::scene_format},
        .color_count = 1,
        .depth       = depth_format_,
    };
}

auto renderer::composite_targets_() const -> target_formats {
    return target_formats{
        .colors      = {swapchain_image_format_},
        .color_count = 1,
    };
}

auto renderer::track_frame_resources_() -> void {
    graph_          = frame_graph{};
    scene_target_   = graph_.add_image(scene_image_, vk::ImageAspectFlagBits::eColor);
    depth_target_   = graph_.add_image(depth_image_, aspect_of_depth(depth_format_));
    albedo_target_  = graph_.add_image(gbuffer_->albedo().image, vk::ImageAspectFlagBits::eColor);
    normal_target_  = graph_.add_image(gbuffer_->normal().image, vk::ImageAspectFlagBits::eColor);
    shading_target_ = graph_.add_image(gbuffer_->shading().image, vk::ImageAspectFlagBits::eColor);
    motion_target_  = graph_.add_image(gbuffer_->motion().image, vk::ImageAspectFlagBits::eColor);
    lit_target_     = graph_.add_image(lit_.image, vk::ImageAspectFlagBits::eColor);
    traced_sun_target_ =
        graph_.add_image(rays_->traced_sun().image, vk::ImageAspectFlagBits::eColor);
    traced_ambient_target_ =
        graph_.add_image(rays_->traced_ambient().image, vk::ImageAspectFlagBits::eColor);
    for (uint32 slot = 0; slot < voxel_rays::history_count; ++slot) {
        ray_history_targets_[slot] =
            graph_.add_image(rays_->history(slot).image, vk::ImageAspectFlagBits::eColor);
        ray_depth_targets_[slot] =
            graph_.add_image(rays_->history_depth(slot).image, vk::ImageAspectFlagBits::eColor);
    }
    ray_light_target_ = graph_.add_image(rays_->light().image, vk::ImageAspectFlagBits::eColor);
    if (direct_rays_ != nullptr) {
        direct_raw_target_ =
            graph_.add_image(direct_rays_->raw().image, vk::ImageAspectFlagBits::eColor);
        for (uint32 slot = 0; slot < direct_rays::history_count; ++slot) {
            direct_history_targets_[slot] = graph_.add_image(
                direct_rays_->history(slot).image, vk::ImageAspectFlagBits::eColor
            );
            direct_depth_targets_[slot] = graph_.add_image(
                direct_rays_->history_depth(slot).image, vk::ImageAspectFlagBits::eColor
            );
        }
        direct_light_target_ =
            graph_.add_image(direct_rays_->light().image, vk::ImageAspectFlagBits::eColor);
    }
    if (point_lights_ != nullptr) {
        point_light_target_ =
            graph_.add_image(point_lights_->light().image, vk::ImageAspectFlagBits::eColor);
        point_visibility_target_ =
            graph_.add_image(point_lights_->visibility().image, vk::ImageAspectFlagBits::eColor);
    }
    for (uint32 slot = 0; slot < temporal_aa::history_count; ++slot) {
        history_targets_[slot] =
            graph_.add_image(taa_->history(slot).image, vk::ImageAspectFlagBits::eColor);
    }

    shown_targets_.clear();
    for (const vk::Image shown : swapchain_images_) {
        shown_targets_.push_back(graph_.add_image(shown, vk::ImageAspectFlagBits::eColor));
    }

    mesh_data_  = graph_.add_buffer();
    draw_lists_ = graph_.add_buffer();
}

auto renderer::render_world(
    [[maybe_unused]] world_type& world, [[maybe_unused]] const camera& camera
) -> void {
    if (debug_view_ == debug_view::occupancy && !camera.is_orthographic()) {
        occupancy_view_->draw(
            command_buffers_[current_frame_], *occupancy_, current_frame_, camera, tonemap_push_()
        );
        ++draw_call_count_;
        return;
    }

    const bool counts_overdraw = debug_view_ == debug_view::overdraw;

    vk::Pipeline current_pipeline = counts_overdraw ?
        overdraw_pipeline_ :
        ((current_render_mode_ == render_mode::lit) ? graphics_pipeline_ : wireframe_pipeline_);
    command_buffers_[current_frame_].bindPipeline(
        vk::PipelineBindPoint::eGraphics, current_pipeline
    );

    const world_push_constant_data world_push{
        .wind = wind_push_(), .grid = grid_push_(), .previous_wind = previous_wind_
    };
    command_buffers_[current_frame_].pushConstants<world_push_constant_data>(
        pipeline_layout_, vk::ShaderStageFlagBits::eVertex, 0, world_push
    );

    command_buffers_[current_frame_].bindDescriptorSets(
        vk::PipelineBindPoint::eGraphics,
        pipeline_layout_,
        0,
        descriptor_sets_[current_frame_],
        nullptr
    );

    command_buffers_[current_frame_].bindDescriptorSets(
        vk::PipelineBindPoint::eGraphics,
        pipeline_layout_,
        2,
        1,
        &vacant_descriptor_sets_[current_frame_],
        0,
        nullptr
    );

    vk::DescriptorSet point_lights_descriptor_set =
        light_sources_->get_descriptor_set(current_frame_);
    command_buffers_[current_frame_].bindDescriptorSets(
        vk::PipelineBindPoint::eGraphics,
        pipeline_layout_,
        3,
        1,
        &point_lights_descriptor_set,
        0,
        nullptr
    );

    vk::DescriptorSet palette_ds = palette_buffer_->get_descriptor_set();
    command_buffers_[current_frame_].bindDescriptorSets(
        vk::PipelineBindPoint::eGraphics, pipeline_layout_, 4, 1, &palette_ds, 0, nullptr
    );

    const vk::DescriptorSet occupancy_ds = occupancy_->get_descriptor_set(current_frame_);
    command_buffers_[current_frame_].bindDescriptorSets(
        vk::PipelineBindPoint::eGraphics, pipeline_layout_, 5, occupancy_ds, nullptr
    );

    const vk::DescriptorSet light_map_ds = light_map_->get_set();
    command_buffers_[current_frame_].bindDescriptorSets(
        vk::PipelineBindPoint::eGraphics, pipeline_layout_, 6, light_map_ds, nullptr
    );

    const auto& buffers = combined_buffer_pool_->get_buffers();

    bool index_bound = false;

    for (uint32 ring = 0; ring < drawn_rings_; ++ring) {
        for (const auto& buffer : buffers) {
            const uint32 max_draws = buffer->is_empty() ? 0 : buffer->get_draw_command_count();
            if (max_draws == 0) {
                continue;
            }

            if (!index_bound) {
                command_buffers_[current_frame_].bindIndexBuffer(
                    combined_buffer_pool_->get_index_buffer(), 0, vk::IndexType::eUint32
                );
                index_bound = true;
            }

            vk::Buffer instance_index_buffer = buffer->get_instance_index_buffer();

            vk::DescriptorSet buffer_descriptor_set = buffer->get_descriptor_set(current_frame_);
            command_buffers_[current_frame_].bindDescriptorSets(
                vk::PipelineBindPoint::eGraphics,
                pipeline_layout_,
                1,
                1,
                &buffer_descriptor_set,
                0,
                nullptr
            );

            constexpr vk::DeviceSize instance_offset = 0;
            command_buffers_[current_frame_].bindVertexBuffers(
                0, instance_index_buffer, instance_offset
            );

            command_buffers_[current_frame_].drawIndexedIndirectCount(
                buffer->get_culled_indirect_buffer(),
                static_cast<vk::DeviceSize>(ring) * max_draws * sizeof(draw_command),
                buffer->get_count_buffer(),
                ring * sizeof(uint32),
                max_draws,
                sizeof(draw_command)
            );
            draw_call_count_++;
        }
    }

    if (checks_occlusion_ && index_bound) {
        command_buffers_[current_frame_].bindPipeline(
            vk::PipelineBindPoint::eGraphics,
            draws_forward_(camera) ? marked_forward_pipeline_ : marked_pipeline_
        );

        frame_probe_->begin_hidden(command_buffers_[current_frame_]);
        for (const auto& buffer : buffers) {
            const uint32 max_draws = buffer->is_empty() ? 0 : buffer->get_draw_command_count();
            if (max_draws == 0) {
                continue;
            }

            const vk::DescriptorSet buffer_descriptor_set =
                buffer->get_descriptor_set(current_frame_);
            command_buffers_[current_frame_].bindDescriptorSets(
                vk::PipelineBindPoint::eGraphics,
                pipeline_layout_,
                1,
                buffer_descriptor_set,
                nullptr
            );
            command_buffers_[current_frame_].bindVertexBuffers(
                0, buffer->get_instance_index_buffer(), vk::DeviceSize{0}
            );
            command_buffers_[current_frame_].drawIndexedIndirectCount(
                buffer->get_culled_indirect_buffer(),
                vk::DeviceSize{combined_buffer::cull_hidden_region} * max_draws *
                    sizeof(draw_command),
                buffer->get_count_buffer(),
                combined_buffer::cull_hidden_region * sizeof(uint32),
                max_draws,
                sizeof(draw_command)
            );
            draw_call_count_++;
        }
        frame_probe_->end_hidden(command_buffers_[current_frame_]);
    }

    if (current_render_mode_ == render_mode::lit && !counts_overdraw) {
        grass_->draw(
            command_buffers_[current_frame_],
            current_frame_,
            lit_pass_sets{
                .uniform   = descriptor_sets_[current_frame_],
                .vacant    = vacant_descriptor_sets_[current_frame_],
                .lights    = point_lights_descriptor_set,
                .palette   = palette_ds,
                .occupancy = occupancy_ds,
                .light_map = light_map_ds,
            }
        );
        draw_call_count_ += grass_->get_stats().draws != 0 ? 1U : 0U;

        particles_->draw(
            command_buffers_[current_frame_],
            current_frame_,
            lit_pass_sets{
                .uniform   = descriptor_sets_[current_frame_],
                .vacant    = vacant_descriptor_sets_[current_frame_],
                .lights    = point_lights_descriptor_set,
                .palette   = palette_ds,
                .occupancy = occupancy_ds,
                .light_map = light_map_ds,
            }
        );
        draw_call_count_ += particles_->get_stats().instances > 0 ? 1 : 0;
    }
}

auto renderer::update_uniform_buffer(
    [[maybe_unused]] world_type& world, const camera& camera
) const -> void {
    uniform_buffer_object ubo{};

    const mat4f& view_matrix = camera.get_view_matrix();
    memcpy(ubo.view, view_matrix.cptr(), sizeof(mat4f));

    const mat4f& projection_matrix = camera.get_projection_matrix();
    memcpy(ubo.projection, projection_matrix.cptr(), sizeof(mat4f));

    const mat4f inverse_projection =
        math::inverse_matrix(projection_matrix).value_or(math::identity_matrix());
    memcpy(ubo.inverse_projection, inverse_projection.cptr(), sizeof(mat4f));

    const mat4f inverse_view = math::inverse_matrix(view_matrix).value_or(math::identity_matrix());
    memcpy(ubo.inverse_view, inverse_view.cptr(), sizeof(mat4f));
    memcpy(ubo.previous_view_projection, previous_view_projection_.cptr(), sizeof(mat4f));
    ubo.jitter = vec4f{jitter_.x, jitter_.y, 0.0F, 0.0F};

    ubo.view_pos = camera.get_position();

    ubo.directional_light.direction = directional_light_settings_.direction;
    ubo.directional_light.color     = directional_radiance(directional_light_settings_);
    ubo.directional_light.intensity = 1.0f;
    ubo.directional_light.wrap      = directional_light_settings_.wrap;

    const float32 ambient_strength = ambient_settings_.strength;
    ubo.ambient_sky                = vec4f{
        ambient_settings_.sky.x * ambient_strength,
        ambient_settings_.sky.y * ambient_strength,
        ambient_settings_.sky.z * ambient_strength,
        0.0f
    };
    ubo.ambient_ground = vec4f{
        ambient_settings_.ground.x * ambient_strength,
        ambient_settings_.ground.y * ambient_strength,
        ambient_settings_.ground.z * ambient_strength,
        0.0f
    };

    ubo.corner_shading = corner_shading_data{
        .ao_strength     = ambient_settings_.ao_strength,
        .ao_curve        = ambient_settings_.ao_curve,
        .convex_strength = ambient_settings_.convex_strength,
        .convex_curve    = ambient_settings_.convex_curve,
    };

    ubo.cave_ambient =
        vec4f{ambient_settings_.cave.x, ambient_settings_.cave.y, ambient_settings_.cave.z, 0.0f};

    ubo.sky_params = vec4f{ambient_settings_.sky_curve, ambient_settings_.sun_curve, 0.0f, 0.0f};

    const vec3f lamp = block_light_settings_.color * block_light_settings_.intensity;
    ubo.lamp_params  = vec4f{lamp.x, lamp.y, lamp.z, block_light_settings_.curve};

    ubo.glow_params = vec4f{block_light_settings_.glow, 0.0f, 0.0f, 0.0f};

    ubo.tonemap_params = tonemap_push_();

    ubo.debug_view = static_cast<uint32>(debug_view_);

    ubo.point_lights_count = light_sources_->span();
    ubo.blob_strength      = blob_strength_;
    ubo.blob_dims = vec4<uint32>{cluster_settings_.blob_cap, blob_buffer_->get_count(), 0, 0};

    const gfx::cluster_grid grid = get_cluster_grid(camera);

    ubo.clusters = cluster_data{
        .z_scale   = grid.z_scale(),
        .z_bias    = grid.z_bias(),
        .tile_size = static_cast<float32>(grid.tile_size),
        .slices    = static_cast<float32>(grid.slices),
        .tiles_x   = grid.tiles_x(),
        .tiles_y   = grid.tiles_y(),
        .enabled   = cluster_settings_.enabled ? 1u : 0u,
    };

    ubo.fog.color = scene_from_display(fog_settings_.color, tonemap_settings_);

    const vec4f voxel_grid = grid_push_();
    const vec3f eye        = camera.get_position();
    const vec3i base_chunk = occupancy_->centre_chunk();

    ubo.occupancy_eye = vec4f{
        (eye.x - voxel_grid.x) * voxel_grid.w,
        (eye.y - voxel_grid.y) * voxel_grid.w,
        (eye.z - voxel_grid.z) * voxel_grid.w,
        0.0f,
    };
    ubo.occupancy_base = vec4<int32>{base_chunk.x, base_chunk.y, base_chunk.z, 0};
    constexpr int32 chunk_voxels = occupancy_clipmap_layout::chunk_voxels;
    sun_map_eye_                 = vec3i{
        (base_chunk.x * chunk_voxels) + static_cast<int32>(std::floor(ubo.occupancy_eye.x)),
        (base_chunk.y * chunk_voxels) + static_cast<int32>(std::floor(ubo.occupancy_eye.y)),
        (base_chunk.z * chunk_voxels) + static_cast<int32>(std::floor(ubo.occupancy_eye.z)),
    };

    ubo.light_grid         = voxel_grid;
    const vec3i sky_window = light_map_->window_origin();
    ubo.sky_window         = vec4<int32>{sky_window.x, sky_window.y, sky_window.z, 0};
    ubo.fog.near_distance  = fog_settings_.near_distance;
    ubo.fog.far_distance   = fog_settings_.far_distance;
    ubo.fog.enabled        = fog_settings_.enabled ? 1u : 0u;
    ubo.shading_skips      = vec4<uint32>{
        shading_parts_.skips(), ray_settings_.ambient_rays ? 1U : 0U, 0, 0
    };

    uniform_buffers_[current_frame_]->copy_from_struct(ubo);
}

auto renderer::render_debug_primitives() -> void {
    if (debug_primitives_.is_empty()) {
        return;
    }

    update_debug_vertex_buffer();

    command_buffers_[current_frame_].bindPipeline(
        vk::PipelineBindPoint::eGraphics, debug_pipeline_
    );
    command_buffers_[current_frame_].pushConstants<vec4f>(
        debug_pipeline_layout_, vk::ShaderStageFlagBits::eFragment, 0, tonemap_push_()
    );

    command_buffers_[current_frame_].bindDescriptorSets(
        vk::PipelineBindPoint::eGraphics,
        debug_pipeline_layout_,
        0,
        descriptor_sets_[current_frame_],
        nullptr
    );

    vk::Buffer vertex_buffer        = debug_vertex_buffers_[current_frame_]->get_buffer();
    constexpr vk::DeviceSize offset = 0;
    command_buffers_[current_frame_].bindVertexBuffers(0, vertex_buffer, offset);

    command_buffers_[current_frame_].draw(
        static_cast<uint32>(debug_primitives_.get_vertices().size()), 1, 0, 0
    );
}

auto renderer::update_debug_vertex_buffer() -> void {
    const auto& debug_vertices = debug_primitives_.get_vertices();

    auto& target = debug_vertex_buffers_[current_frame_];

    const vk::DeviceSize required_size = sizeof(debug_vertex) * debug_vertices.size();
    if (required_size > target->get_size()) {
        target = std::make_unique<vertex_buffer>(*context_, required_size);
    }

    target->copy_from_vector(debug_vertices);
}

auto renderer::render_debug_solids() -> void {
    if (debug_primitives_.is_solid_empty()) {
        return;
    }

    update_debug_solid_vertex_buffer();

    auto cmd = command_buffers_[current_frame_];

    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, debug_solid_pipeline_);
    cmd.pushConstants<vec4f>(
        debug_pipeline_layout_, vk::ShaderStageFlagBits::eFragment, 0, tonemap_push_()
    );
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eGraphics,
        debug_pipeline_layout_,
        0,
        descriptor_sets_[current_frame_],
        nullptr
    );

    vk::Buffer vertex_buffer        = debug_solid_vertex_buffers_[current_frame_]->get_buffer();
    constexpr vk::DeviceSize offset = 0;
    cmd.bindVertexBuffers(0, vertex_buffer, offset);

    cmd.draw(static_cast<uint32>(debug_primitives_.get_solid_vertices().size()), 1, 0, 0);
}

auto renderer::update_debug_solid_vertex_buffer() -> void {
    const auto& solid_vertices = debug_primitives_.get_solid_vertices();

    auto& target = debug_solid_vertex_buffers_[current_frame_];

    const vk::DeviceSize required_size = sizeof(debug_vertex) * solid_vertices.size();
    if (required_size > target->get_size()) {
        target = std::make_unique<vertex_buffer>(*context_, required_size);
    }

    target->copy_from_vector(solid_vertices);
}

auto renderer::render_imgui() const -> void {
    ImGui::Render();
    if (draws_interface_()) {
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), command_buffers_[current_frame_]);
    }
}

auto renderer::find_depth_format() -> vk::Format {
    return find_supported_format(
        {
            vk::Format::eD32Sfloat,
            vk::Format::eD32SfloatS8Uint,
            vk::Format::eD24UnormS8Uint,
        },
        vk::ImageTiling::eOptimal,
        vk::FormatFeatureFlagBits::eDepthStencilAttachment |
            vk::FormatFeatureFlagBits::eSampledImage
    );
}

auto renderer::find_supported_format(
    const std::vector<vk::Format>& candidates,
    vk::ImageTiling tiling,
    vk::FormatFeatureFlags features
) -> vk::Format {
    for (vk::Format format : candidates) {
        const vk::FormatProperties props =
            context_->get_physical_device().getFormatProperties(format);
        if (tiling == vk::ImageTiling::eLinear &&
            (props.linearTilingFeatures & features) == features) {
            return format;
        }
        if (tiling == vk::ImageTiling::eOptimal &&
            (props.optimalTilingFeatures & features) == features) {
            return format;
        }
    }
    throw std::runtime_error("failed to find supported format for physical device");
}

auto renderer::create_image(
    vk::Image& image,
    vk::DeviceMemory& image_memory,
    vk::Extent2D extent,
    vk::Format format,
    vk::ImageTiling tiling,
    vk::ImageUsageFlags usage,
    vk::MemoryPropertyFlags properties,
    vk::SampleCountFlagBits samples
) -> void {
    vk::ImageCreateInfo image_info{};
    image_info.imageType     = vk::ImageType::e2D;
    image_info.extent.width  = extent.width;
    image_info.extent.height = extent.height;
    image_info.extent.depth  = 1;
    image_info.mipLevels     = 1;
    image_info.arrayLayers   = 1;
    image_info.format        = format;
    image_info.tiling        = tiling;
    image_info.initialLayout = vk::ImageLayout::eUndefined;
    image_info.usage         = usage;
    image_info.samples       = samples;
    image_info.sharingMode   = vk::SharingMode::eExclusive;

    image = vk_must(context_->get_device().createImage(image_info), "failed to create image");

    const vk::MemoryRequirements mem_requirements =
        context_->get_device().getImageMemoryRequirements(image);

    vk::MemoryAllocateInfo alloc_info{};
    alloc_info.allocationSize  = mem_requirements.size;
    alloc_info.memoryTypeIndex = find_memory_type(mem_requirements.memoryTypeBits, properties);

    image_memory = vk_must(
        context_->get_device().allocateMemory(alloc_info), "failed to allocate image memory"
    );

    vk_must(context_->get_device().bindImageMemory(image, image_memory, 0), "bind image memory");
}

auto renderer::create_image_view(
    vk::Image image, vk::Format format, vk::ImageAspectFlags aspect_flags
) -> vk::ImageView {
    vk::ImageViewCreateInfo view_info{};
    view_info.image                           = image;
    view_info.viewType                        = vk::ImageViewType::e2D;
    view_info.format                          = format;
    view_info.subresourceRange.aspectMask     = aspect_flags;
    view_info.subresourceRange.baseMipLevel   = 0;
    view_info.subresourceRange.levelCount     = 1;
    view_info.subresourceRange.baseArrayLayer = 0;
    view_info.subresourceRange.layerCount     = 1;

    vk::ImageView image_view;
    image_view =
        vk_must(context_->get_device().createImageView(view_info), "failed to create image view");

    return image_view;
}

auto renderer::find_memory_type(
    uint32 typeFilter, vk::MemoryPropertyFlags properties
) -> uint32 {
    const vk::PhysicalDeviceMemoryProperties mem_properties =
        context_->get_physical_device().getMemoryProperties();

    for (uint32 i = 0; i < mem_properties.memoryTypeCount; i++) {
        if ((typeFilter & (1 << i)) &&
            (mem_properties.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }

    throw std::runtime_error("Failed to find suitable memory type");
}

auto renderer::choose_swap_surface_format(
    const std::vector<vk::SurfaceFormatKHR>& available_formats
) -> vk::SurfaceFormatKHR {
    for (const auto& available_format : available_formats) {
        if (available_format.format == vk::Format::eB8G8R8A8Srgb &&
            available_format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear) {
            return available_format;
        }
    }
    return available_formats[0];
}

auto renderer::choose_swap_present_mode(
    const std::vector<vk::PresentModeKHR>& available_present_modes
) -> vk::PresentModeKHR {
    for (const auto& available_present_mode : available_present_modes) {
        if (available_present_mode == vk::PresentModeKHR::eMailbox) {
            return available_present_mode;
        }
    }
    return vk::PresentModeKHR::eFifo;
}

auto renderer::choose_swap_extent(
    const vk::SurfaceCapabilitiesKHR& capabilities
) -> vk::Extent2D {
    if (capabilities.currentExtent.width != std::numeric_limits<uint32>::max()) {
        return capabilities.currentExtent;
    }

    const vec2i size = window_->framebuffer_size();

    vk::Extent2D actual_extent = {static_cast<uint32>(size.x), static_cast<uint32>(size.y)};

    actual_extent.width = std::clamp(
        actual_extent.width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width
    );
    actual_extent.height = std::clamp(
        actual_extent.height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height
    );

    return actual_extent;
}

}  // namespace vw::gfx

namespace vw::gfx {

auto renderer::create_palette_descriptor_set_layout() -> void {
    const std::array palette_layout_bindings{
        vk::DescriptorSetLayoutBinding{
            .binding         = 0,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eVertex,
        },
        vk::DescriptorSetLayoutBinding{
            .binding         = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eVertex,
        },
    };

    vk::DescriptorSetLayoutCreateInfo palette_layout_info{};
    palette_layout_info.bindingCount = static_cast<uint32>(palette_layout_bindings.size());
    palette_layout_info.pBindings    = palette_layout_bindings.data();

    palette_descriptor_set_layout_ = vk_must(
        context_->get_device().createDescriptorSetLayout(palette_layout_info),
        "failed to create palette descriptor set layout"
    );
}

auto renderer::cleanup_palette_resources() -> void {
    if (palette_descriptor_set_layout_ != nullptr) {
        context_->get_device().destroyDescriptorSetLayout(palette_descriptor_set_layout_);
        palette_descriptor_set_layout_ = nullptr;
    }
}

}  // namespace vw::gfx

namespace vw::gfx {

auto renderer::create_point_lights_descriptor_set_layout() -> void {
    std::array<vk::DescriptorSetLayoutBinding, 4> bindings{};

    for (uint32 i = 0; i < bindings.size(); ++i) {
        bindings[i] = {
            .binding         = i,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute,
        };
    }

    point_lights_descriptor_set_layout_ = vk_must(
        context_->get_device().createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "failed to create point lights descriptor set layout"
    );
}

auto renderer::cleanup_point_lights_resources() -> void {
    if (point_lights_descriptor_set_layout_ != nullptr) {
        context_->get_device().destroyDescriptorSetLayout(point_lights_descriptor_set_layout_);
        point_lights_descriptor_set_layout_ = nullptr;
    }
}

}  // namespace vw::gfx
