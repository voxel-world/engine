module;

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
// clang-format off
#include <Windows.h>
#include <Psapi.h>
// clang-format on
#endif

module vw.gfx;

import std;
import vw.core;
import vw.gfx.window;
import vw.world.content;
import vw.world;
import :engine;
import :engine.frame_recorder;

namespace vw::gfx {

namespace {
constexpr log::log_category lc_bench_{"bench"};
constexpr uint64 report_version = 2;

constexpr std::chrono::milliseconds hidden_window_tick{16};

}  // namespace

engine::engine(
    ecs::world& world, task_executor& executor, engine_config settings
)
    : executor_{&executor}, world_{&world} {
    initialize_(std::move(settings));
}

engine::engine(
    ecs::world& world, engine_config settings
)
    : engine{world, std::make_unique<task_executor>(), std::move(settings)} {}

engine::engine(
    ecs::world& world, std::unique_ptr<task_executor> executor, engine_config settings
)
    : owned_executor_{std::move(executor)}, executor_{owned_executor_.get()}, world_{&world} {
    initialize_(std::move(settings));
}

auto engine::initialize_(
    engine_config settings
) -> void {
    bench_ = std::move(settings.bench);
    log::info("{}", build_info::to_string());
    if (bench_.enabled()) {
        recorder_ = std::make_unique<frame_recorder>(bench_.measure_frames);
    }

    if (!bench_.trace_path.empty()) {
        if (!trace_.open(bench_.trace_path)) {
            log::error(lc_bench_, "cannot write frame trace to {}", bench_.trace_path);
        }
    }

    window_ = std::make_unique<window>(
        settings.width, settings.height, settings.title, settings.decorated
    );
    vulkan_context_ = std::make_unique<vulkan_context>(*window_);
    renderer_       = std::make_unique<renderer_type>(
        *vulkan_context_, *window_, get_catalog(), *executor_, bench_.present
    );
    camera_ = std::make_unique<camera>(
        45.0f, static_cast<float32>(settings.width) / static_cast<float32>(settings.height)
    );
    debug_tool_ = std::make_unique<debug_window_type>(*this);

    install_presentation(get_world());

    window_resize_sub_ =
        window_->sub<window_resize_event>([this](const window_resize_event& event) -> bool {
            if (event.width > 0 && event.height > 0) {
                const float aspect =
                    static_cast<float>(event.width) / static_cast<float>(event.height);
                camera_->set_aspect_ratio(aspect);
                renderer_->handle_resize();
            }
            return false;
        });

    key_press_sub_ = window_->sub<key_press_event>([this](const key_press_event& event) -> bool {
        using keys = keyboard::keys;
        using mods = keyboard::mods;

        if (event.key == keys::F12 && event.with(mods::CTRL)) {
            debug_tool_->toggle_visibility();
        }
        return false;
    });

    last_memory_update_time_ = std::chrono::high_resolution_clock::now();
    display_hz_              = window_->refresh_rate();
}

engine::~engine() {
    shutdown();
#ifdef _WIN32
    if (pace_timer_ != nullptr) {
        CloseHandle(pace_timer_);
    }
#endif
}

auto engine::shutdown() -> void {
    running_ = false;
    if (std::exchange(shut_down_, true)) {
        return;
    }
    renderer_->get_mesh_pool().stop_gen_threads();
    renderer_->wait_idle();
}

auto engine::get_window() const -> window& {
    return *window_;
}

auto engine::get_vulkan_context() const -> vulkan_context& {
    return *vulkan_context_;
}

auto engine::get_renderer() const -> renderer_type& {
    return *renderer_;
}

auto engine::get_camera() const -> camera& {
    return *camera_;
}

auto engine::get_world() const -> world_type& {
    return *world_;
}

auto engine::get_catalog() const -> const voxel_catalog& {
    return world_->catalog();
}

auto engine::get_debug_tool() const -> debug_window_type& {
    return *debug_tool_;
}

auto engine::begin_frame() -> std::optional<float32> {
    if (!running_ || window_->should_close()) {
        return std::nullopt;
    }
    if (!started_) {
        window_->show();
        last_frame_time_ = std::chrono::high_resolution_clock::now();
        started_         = true;
    }
    pace_frame_();
    frame_start_time_ = std::chrono::high_resolution_clock::now();
    if (frame_index_ > 0) {
        stats_.between_frames_ms =
            std::chrono::duration<float32, std::milli>(frame_start_time_ - frame_end_time_).count();
    }
    const auto current_time = std::chrono::high_resolution_clock::now();
    auto delta_time = std::chrono::duration<float32>(current_time - last_frame_time_).count();
    constexpr float32 pace_follow = 0.2F;
    const float32 wanted_pace     = streaming_pace(delta_time * 1000.0F);
    streaming_pace_ += (wanted_pace - streaming_pace_) * pace_follow;
    delta_time = std::min(delta_time, 0.1F);
    if (bench_.fixed_delta_seconds > 0.0F) {
        delta_time = bench_.fixed_delta_seconds;
    }
    last_frame_time_      = current_time;
    stats_.poll_events_ms = measure_ms([&] { window_->poll_events(); });
    get_world().resource<frame_budget>().start(loading_budget_ms_(), streaming_pace_);
    renderer_->set_loading(world_loading_);
    return delta_time;
}

auto engine::near_meshes_pending_() -> bool {
    const auto& system = get_world().system<ecs::world_grid_system>();
    const auto* grid   = system.grid();
    if (grid == nullptr) {
        return false;
    }
    unmeshed_near_.clear();
    system.planner().for_each_guarded([&](vec3i coord) {
        const auto* held = grid->find_chunk(coord);
        if (held != nullptr && held->is_drawn() && held->has_loaded_terrain() &&
            !renderer_->holds_mesh(held->get_entity())) {
            unmeshed_near_.push_back(held->get_entity());
        }
    });
    if (unmeshed_near_.empty()) {
        return false;
    }
    const auto backlog = renderer_->get_mesh_backlog();
    return std::ranges::any_of(unmeshed_near_, [&](entity ent) {
        return std::ranges::contains(backlog.waiting, ent) ||
            std::ranges::contains(backlog.meshing, ent) ||
            std::ranges::contains(backlog.writing, ent);
    });
}

// см. docs/architecture/world.md#резидентность
auto engine::loading_budget_ms_() -> float32 {
    constexpr float32 streaming_ms = 0.2F;
    constexpr float32 loading_ms   = 2.0F;
    constexpr auto settle_limit    = std::chrono::seconds{1};
    const auto& residency          = get_world().system<ecs::world_grid_system>().status();
    if (!residency.has_viewers) {
        world_loading_ = false;
        return streaming_ms;
    }
    if (residency.loading || near_meshes_pending_()) {
        world_loading_ = true;
        visible_since_.reset();
        return loading_ms;
    }
    if (!world_loading_) {
        return streaming_ms;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!visible_since_) {
        visible_since_ = now;
    }
    const auto backlog = renderer_->get_mesh_backlog();
    if ((backlog.waiting.empty() && backlog.meshing.empty() && backlog.writing.empty()) ||
        now - *visible_since_ > settle_limit) {
        world_loading_ = false;
        return streaming_ms;
    }
    return loading_ms;
}

auto engine::render_frame(
    app& application, float32 delta_time, frame_update_stats updates
) -> void {
    stats_.world_update_ms = updates.world_ms;
    stats_.app_update_ms   = updates.app_ms;
    const bool presented   = render_(application, delta_time);
    update_stats();
    ++frame_index_;
    note_hitch_();
    if (bench_.enabled() && presented) {
        bench_tick_(application);
    }
    if (trace_.is_open() && presented) {
        trace_tick_();
    }
    if (!presented && !renderer_->has_drawable_surface()) {
        std::this_thread::sleep_for(hidden_window_tick);
    }
}

auto engine::pace_frame_() -> void {
    const auto& present = renderer_->get_present_settings();
    const float32 hz    = present.pace == present_pace::capped ?
           present.capped_hz :
           present.pace == present_pace::matched ?
           static_cast<float32>(display_hz_) :
           0.0f;
    if (hz <= 0.0f) {
        next_frame_at_ = {};
        return;
    }

    const auto interval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<float64>(1.0 / static_cast<float64>(hz))
    );
    const auto now = std::chrono::steady_clock::now();
    if (next_frame_at_ == std::chrono::steady_clock::time_point{} ||
        now - next_frame_at_ > interval) {
        next_frame_at_ = now;
    }
    sleep_until_(next_frame_at_);
    next_frame_at_ += interval;
}

auto engine::sleep_until_(
    std::chrono::steady_clock::time_point wake
) -> void {
    constexpr auto spun = std::chrono::microseconds{600};

#ifdef _WIN32
    if (pace_timer_ == nullptr) {
        pace_timer_ = CreateWaitableTimerExW(
            nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS
        );
    }
    if (const auto left = wake - std::chrono::steady_clock::now();
        pace_timer_ != nullptr && left > spun) {
        LARGE_INTEGER due{};
        due.QuadPart =
            -std::chrono::duration_cast<std::chrono::nanoseconds>(left - spun).count() / 100;
        if (SetWaitableTimer(pace_timer_, &due, 0, nullptr, nullptr, FALSE) != 0) {
            WaitForSingleObject(pace_timer_, INFINITE);
        }
    }
#else
    std::this_thread::sleep_until(wake - spun);
#endif

    while (std::chrono::steady_clock::now() < wake) {
        std::this_thread::yield();
    }
}

auto engine::note_hitch_() const -> void {
    constexpr float32 hitch_ms       = 25.0f;
    constexpr uint64 settling_frames = 30;
    if (frame_index_ < settling_frames ||
        (stats_.frame_ms < hitch_ms && stats_.between_frames_ms < hitch_ms)) {
        return;
    }
    const auto& render = renderer_->get_stats().timing;
    log::warn(
        lc_bench_,
        "hitch at {:.2f} s, frame {}: frame {:.1f} ms, before it {:.1f} | events {:.1f}, world "
        "{:.1f}, "
        "app update {:.1f}, track {:.1f}, begin {:.1f}, app render {:.1f}, debug {:.1f}, renderer "
        "{:.1f} "
        "(mesh sync {:.1f}, pool {:.1f}, grass {:.1f}, sky light {:.1f}), end {:.1f}",
        std::chrono::duration<float32>(std::chrono::high_resolution_clock::now() - start_time_)
            .count(),
        frame_index_,
        stats_.frame_ms,
        stats_.between_frames_ms,
        stats_.poll_events_ms,
        stats_.world_update_ms,
        stats_.app_update_ms,
        stats_.track_ms,
        stats_.begin_frame_ms,
        stats_.app_render_ms,
        stats_.debug_tool_ms,
        stats_.renderer_ms,
        render.mesh_sync_ms,
        render.buffer_pool_update_ms,
        render.grass_prepare_ms,
        render.light_map_ms,
        stats_.end_frame_ms
    );
}

auto engine::bench_tick_(
    app& application
) -> void {
    if (!application.is_bench_ready()) {
        bench_start_frame_ = frame_index_;
        return;
    }

    if (!ready_recorded_) {
        ready_recorded_ = true;
        ready_frames_   = frame_index_;
        ready_ms_ =
            std::chrono::duration<float32, std::milli>(
                std::chrono::high_resolution_clock::now() - start_time_
            )
                .count();
    }

    if (frame_index_ - bench_start_frame_ <= bench_.warmup_frames) {
        return;
    }

    recorder_->record(sample_frame_(), get_world().get_system_timings());
    application.on_bench_sample();

    if (recorder_->sample_count() >= bench_.measure_frames) {
        update_memory_stats_();
        write_bench_report_(application);
        shutdown();
    }
}

auto engine::sample_frame_() const -> frame_sample {
    const auto& render = renderer_->get_stats();
    const auto& grid   = get_world().system<ecs::world_grid_system>().get_stats();
    const auto backlog = renderer_->get_mesh_backlog();

    return {
        .engine = stats_,
        .render = render.timing,
        .grid   = grid,

        .sky_uploads      = render.light_map.uploaded,
        .sky_waiting      = grid.light_backlog + grid.light_waiting,
        .occupancy_packed = render.occupancy.packed_frame,
        .occupancy_queued = render.occupancy.queued,
        .meshes_waiting   = static_cast<uint32>(backlog.waiting.size()),
        .meshes_meshing   = static_cast<uint32>(backlog.meshing.size()),
        .meshes_writing   = static_cast<uint32>(backlog.writing.size()),
    };
}

auto engine::trace_tick_() -> void {
    constexpr uint64 frames_between_flushes = 120;

    const frame_sample sample = sample_frame_();
    const auto& pool          = renderer_->get_stats().combined_buffers.timing;

    const float32 elapsed_ms =
        std::chrono::duration<float32, std::milli>(
            std::chrono::high_resolution_clock::now() - start_time_
        )
            .count();

    trace_extras_.clear();
    trace_extras_.push_back({"elapsed_ms", elapsed_ms});
    trace_extras_.push_back({"since_last_ms", elapsed_ms - trace_last_ms_});
    trace_last_ms_ = elapsed_ms;
    trace_extras_.push_back({"between_frames", stats_.between_frames_ms});
    trace_extras_.push_back({"pool_destroyed", pool.destroyed_ms});
    trace_extras_.push_back({"pool_meshes", pool.meshes_ms});
    trace_extras_.push_back({"pool_transforms", pool.transforms_ms});
    trace_extras_.push_back({"pool_staging_flush", pool.staging_flush_ms});
    trace_extras_.push_back({"occupancy_pack", renderer_->get_stats().occupancy.pack_ms});
    trace_extras_.push_back(
        {"jobs_mesh", static_cast<float32>(renderer_->get_mesh_pool().get_task_stats().queued)}
    );
    for (const auto& timing : get_world().get_system_timings()) {
        trace_extras_.push_back({timing.name, timing.ms});
    }

    const bool timed = sample.render.gpu.supported;
    if (!trace_headed_) {
        trace_headed_ = true;
        write_trace_header(trace_.rows(), timed, trace_extras_);
    }
    write_trace_row(trace_.rows(), frame_index_, sample, timed, trace_extras_);

    if (frame_index_ % frames_between_flushes == 0) {
        trace_.hand_over();
    }
}

auto engine::write_bench_report_(
    const app& application
) const -> void {
    const auto props    = vulkan_context_->get_physical_device().getProperties();
    const auto& present = renderer_->get_present_settings();
    const auto pace     = present_pace_names[static_cast<std::size_t>(present.pace)];

    std::string report_text = std::format(
        "report version: {}\ngpu: {}\nbuild: {}\npresent mode: {}\npresent pace: {}\n"
        "antialiasing: {}\nframes in flight: {}\nwarmup frames: {}\n{}",
        report_version,
        static_cast<const char*>(props.deviceName),
        build_info::build_type,
        renderer_->get_present_mode_name(),
        pace,
        renderer_->get_antialiasing_name(),
        renderer_type::get_frames_in_flight(),
        bench_.warmup_frames,
        recorder_->report()
    );

    const auto meshing = renderer_->get_mesh_pool().get_gen_stats();
    std::format_to(
        std::back_inserter(report_text),
        "\nmeshing: {} chunks, {} quads, {:.1f} ms total\n"
        "  per chunk (us): mean {:.0f}  p50 {:.0f}  p99 {:.0f}  max {:.0f}\n"
        "  queue: {} left, {} peak; held {}, {} peak\n"
        "  neighbours: {} built blind, {} partial; missing +x {} -x {} +y {} -y {} +z {} -z {}\n",
        meshing.chunks,
        meshing.quads,
        meshing.total_ms,
        meshing.mean_us,
        meshing.p50_us,
        meshing.p99_us,
        meshing.max_us,
        meshing.queue_depth,
        meshing.queue_peak,
        meshing.held,
        meshing.held_peak,
        meshing.blind,
        meshing.partial,
        meshing.missing[0],
        meshing.missing[1],
        meshing.missing[2],
        meshing.missing[3],
        meshing.missing[4],
        meshing.missing[5]
    );

    const auto tiles = get_world().system<ecs::world_grid_system>().get_generator_stats();
    const auto reads = get_world().system<ecs::world_grid_system>().get_reader_stats();
    std::format_to(
        std::back_inserter(report_text),
        "\nterrain: {} tiles generated, {} tiles read, {} columns; last tile {:.1f} ms, max {:.1f} "
        "ms\n"
        "  chunks read: {}, read failures: {}, tile failures: {}\n"
        "  worker ms: probe {:.0f}, regions {:.0f}, columns {:.0f}, encode {:.0f}, "
        "seal {:.0f}; "
        "generator {:.0f} for {} chunks\n",
        tiles.tiles_generated,
        tiles.tiles_read,
        tiles.columns_generated,
        tiles.last_tile_ms,
        tiles.max_tile_ms,
        reads.chunks_read,
        reads.failures,
        tiles.failures,
        tiles.stage_ms[0],
        tiles.stage_ms[1],
        tiles.stage_ms[2],
        tiles.stage_ms[3],
        tiles.stage_ms[4],
        tiles.generator_ms,
        tiles.generated_chunks
    );

    const auto world_memory    = get_world().system<ecs::world_grid_system>().memory_stats();
    constexpr float64 megabyte = 1024.0 * 1024.0;
    std::format_to(
        std::back_inserter(report_text),
        "world memory: {} resident and {} staged chunks, light {:.0f} MiB; {} stored tiles {:.0f} "
        "MiB\n",
        world_memory.resident_chunks,
        world_memory.staged_chunks,
        static_cast<float64>(world_memory.light_bytes) / megabyte,
        world_memory.stored_tiles,
        static_cast<float64>(world_memory.stored_bytes) / megabyte
    );

    std::format_to(
        std::back_inserter(report_text),
        "\nscene ready after {} frames, {:.0f} ms\n",
        ready_frames_,
        ready_ms_
    );

    const auto grid = get_world().system<ecs::world_grid_system>().get_stats();
    std::format_to(
        std::back_inserter(report_text),
        "\ngrid: {} chunks loaded, {} drawn, {} buried in rock or open air\n",
        grid.loaded_count,
        grid.drawn_count,
        grid.loaded_count - grid.drawn_count
    );

    const auto lod = get_world().system<gfx::lod_system>().get_stats();
    std::format_to(
        std::back_inserter(report_text),
        "lod: {} entities levelled, {} at step 1, {} at 2, {} at 4, {} at 8; "
        "{} raised and {} lowered on the last frame, pick {:.3f} ms\n",
        lod.entities,
        lod.at_level[0],
        lod.at_level[1],
        lod.at_level[2],
        lod.at_level[3],
        lod.raised,
        lod.lowered,
        static_cast<float64>(lod.pick_ms)
    );

    const auto pool =
        ::vw::content::model_diagnostics::pages(get_world().system<ecs::model_system>().store());
    const auto in_use = pool.dense;

    constexpr auto to_mb = 1.0F / (1024.0F * 1024.0F);

    const auto fullest = [](uint32 used, uint32 capacity) -> float32 {
        return 100.0F * static_cast<float32>(used) / static_cast<float32>(capacity);
    };

    std::format_to(
        std::back_inserter(report_text),
        "\npages: {} in use, {} free, {:.0f} MiB slot highwater, {:.0f} MiB blocks\n"
        "  dense {} of {} ({:.1f}%)\n"
        "memory: ram {:.0f} MiB now, {:.0f} MiB peak; commit {:.0f} MiB now, {:.0f} MiB peak; "
        "vram {:.0f} MiB now, {:.0f} MiB peak\n",
        in_use,
        pool.free,
        static_cast<float32>(pool.highwater_bytes) * to_mb,
        static_cast<float32>(pool.allocated_bytes) * to_mb,
        pool.dense,
        pool.capacity,
        fullest(pool.dense, pool.capacity),
        static_cast<float32>(stats_.ram_usage_bytes) * to_mb,
        static_cast<float32>(stats_.ram_peak_bytes) * to_mb,
        static_cast<float32>(stats_.commit_bytes) * to_mb,
        static_cast<float32>(stats_.commit_peak_bytes) * to_mb,
        static_cast<float32>(stats_.vram_usage_bytes) * to_mb,
        static_cast<float32>(stats_.vram_peak_bytes) * to_mb
    );

    const auto blocks = vulkan_context_->get_memory_blocks().get_stats();
    std::format_to(
        std::back_inserter(report_text),
        "memory blocks: {}, {:.0f} MiB reserved, {:.0f} MiB of it in buffers\n",
        blocks.blocks,
        static_cast<float32>(blocks.reserved) * to_mb,
        static_cast<float32>(blocks.handed_out) * to_mb
    );

    const auto& registry = get_world().registry();
    std::format_to(
        std::back_inserter(report_text),
        "ecs: {} pools, {:.1f} MiB in pools\n",
        registry.pool_count(),
        static_cast<float32>(registry.memory_bytes()) * to_mb
    );

    const auto& buffers = renderer_->get_stats().combined_buffers;

    float32 slot_mb = 0.0F;
    float32 used_mb = 0.0F;

    report_text += "\nbuffers by size class (quads): slots, load, MiB\n";

    for (const auto& b : buffers.buffers) {
        const auto slot_bytes = static_cast<float32>(b.chunk_size.quad_count) * sizeof(quad);

        const auto held = static_cast<float32>(b.mesh_capacity) * slot_bytes * to_mb;
        const auto full = static_cast<float32>(b.mesh_count) * slot_bytes * to_mb;

        slot_mb += held;
        used_mb += full * b.quad_load_avg;

        std::format_to(
            std::back_inserter(report_text),
            "  {:>8}  {:>5} of {:<6}  peak {:<6}  water {:<6}  load {:.2f}  {:.1f} MiB\n",
            b.chunk_size.quad_count,
            b.mesh_count,
            b.mesh_capacity,
            b.mesh_peak,
            b.mesh_high_water,
            b.quad_load_avg,
            held
        );
    }

    std::format_to(
        std::back_inserter(report_text),
        "  total {:.0f} MiB of slots, about {:.0f} MiB of it geometry\n",
        slot_mb,
        used_mb
    );

    const auto& occupancy = renderer_->get_stats().occupancy;
    std::format_to(
        std::back_inserter(report_text),
        "\noccupancy: {} of {} slots known, {} queued; {} chunks packed, {:.1f} MiB sent\n"
        "  packing peak {:.3f} ms in a frame\n"
        "  model volumes: {}, {:.1f} KiB, {} refused\n",
        occupancy.valid_slots,
        occupancy.slot_count,
        occupancy.queued,
        occupancy.packed_total,
        static_cast<float32>(occupancy.uploaded_bytes) / (1024.0F * 1024.0F),
        occupancy.pack_peak_ms,
        renderer_->get_stats().model_volumes.volumes,
        static_cast<float32>(renderer_->get_stats().model_volumes.words_used) * 4.0F / 1024.0F,
        renderer_->get_stats().model_volumes.refused
    );

    const auto& lit      = renderer_->get_stats().light_map;
    const auto& lit_grid = get_world().system<ecs::world_grid_system>().get_stats();
    const auto sky       = get_world().system<ecs::world_grid_system>().get_light_stats();
    std::format_to(
        std::back_inserter(report_text),
        "light map: {} of {} chunks lit, {} of {} pages, {} chunks uploaded, {} pages overflowed\n"
        "  {} chunks queued for sky, {} lit without a neighbour; {} built, {:.3f} ms mean, {:.2f} "
        "ms "
        "max\n",
        lit.lit_chunks,
        lit.chunks,
        lit.pages,
        lit.page_limit,
        lit.uploaded_all,
        lit.overflowed,
        lit_grid.light_backlog,
        lit_grid.light_waiting,
        sky.built,
        sky.work_ms / static_cast<float64>(std::max<uint64>(sky.built, 1)),
        sky.max_ms
    );

    const auto& model_rays = renderer_->get_stats().model_rays;
    std::format_to(
        std::back_inserter(report_text),
        "model rays: {} models, {} nodes, depth {}, {:.3f} ms\n",
        model_rays.models,
        model_rays.nodes,
        model_rays.depth,
        renderer_->get_stats().timing.model_rays_ms
    );

    const point_light_stats points = renderer_->get_point_light_stats();
    std::format_to(
        std::back_inserter(report_text),
        "point lights: {} placed, {} merged, {} in view, {} chosen, {} over, {} reserved\n",
        points.considered + points.merged,
        points.merged,
        points.visible,
        points.selected,
        points.overflow,
        points.reserved
    );
    const auto& cull = renderer_->get_stats().combined_buffers.chunk_cull;
    std::format_to(
        std::back_inserter(report_text),
        "\nchunk cull: {} of {} chunks visible ({:.1f}% hidden), walk {:.3f} ms\n"
        "  walked {} cells, {} of them empty; {} chunks with links, {} sealed, "
        "{} merged, {} pockets at most\n",
        cull.visible,
        cull.chunks,
        cull.chunks > 0 ?
            100.0F * static_cast<float32>(cull.chunks - cull.visible) /
                static_cast<float32>(cull.chunks) :
            0.0F,
        cull.walk_ms,
        cull.visited,
        cull.visited_empty,
        cull.known_links,
        cull.sealed,
        cull.merged,
        cull.max_pockets
    );

    report extra;
    application.collect_report(extra);
    report_text += extra.to_text();

    log::info(lc_bench_, "benchmark report\n{}", report_text);

    if (!bench_.report_path.empty()) {
        if (const auto saved = fs::write_text(bench_.report_path, report_text); !saved) {
            log::error(lc_bench_, "cannot write bench report: {}", saved.error().describe());
        }
    }

    if (!bench_.series_path.empty()) {
        auto series = fs::file_writer::open(bench_.series_path);
        if (!series) {
            log::error(lc_bench_, "cannot open bench series: {}", series.error().describe());
        } else {
            const auto written = recorder_->write_series(*series);
            const auto closed  = series->close();
            if (!written) {
                log::error(lc_bench_, "cannot write bench series: {}", written.error().describe());
            } else if (!closed) {
                log::error(lc_bench_, "cannot close bench series: {}", closed.error().describe());
            }
        }
    }

    if (bench_.json_path.empty()) {
        return;
    }

    const vec2<uint32> extent    = renderer_->get_render_extent();
    const std::string resolution = std::format("{}x{}", extent.x, extent.y);
    const vec2<uint32> targets   = renderer_->get_gbuffer_extent();
    const std::string gbuffer    = std::format("{}x{}", targets.x, targets.y);

    report structured;
    auto& run = structured.section("run");
    run.value("report_version", report_version)
        .value("gpu", std::string_view{static_cast<const char*>(props.deviceName)})
        .value("build", build_info::build_type)
        .value("present_mode", std::string_view{renderer_->get_present_mode_name()})
        .value("present_pace", pace)
        .value("resolution", std::string_view{resolution})
        .value("gbuffer", std::string_view{gbuffer})
        .value("antialiasing", renderer_->get_antialiasing_name())
        .value("rays", renderer_->get_rays_name())
        .value("frames_in_flight", static_cast<uint64>(renderer_type::get_frames_in_flight()))
        .value("warmup_frames", static_cast<uint64>(bench_.warmup_frames))
        .value("measured_frames", static_cast<uint64>(recorder_->sample_count()))
        .value("ready_frames", static_cast<uint64>(ready_frames_))
        .value("ready_ms", static_cast<float64>(ready_ms_), 1);
    if (present.pace == present_pace::capped) {
        run.value("capped_hz", static_cast<float64>(present.capped_hz));
    }

    recorder_->collect(structured);

    structured.section("terrain")
        .value("tiles_generated", tiles.tiles_generated)
        .value("tiles_read", tiles.tiles_read)
        .value("tile_failures", tiles.failures)
        .value("last_tile_ms", static_cast<float64>(tiles.last_tile_ms))
        .value("max_tile_ms", static_cast<float64>(tiles.max_tile_ms))
        .value("regions_planned", tiles.regions_planned)
        .value("regions_read", tiles.regions_read)
        .value("columns_generated", tiles.columns_generated)
        .value("chunks_generated", tiles.generated_chunks)
        .value("chunks_dropped", tiles.dropped_chunks)
        .value("columns_read", reads.columns_read)
        .value("chunks_read", reads.chunks_read)
        .value("read_failures", reads.failures)
        .value("last_read_us", static_cast<float64>(reads.last_read_us))
        .value("worker_probe_ms", tiles.stage_ms[0])
        .value("worker_regions_ms", tiles.stage_ms[1])
        .value("worker_columns_ms", tiles.stage_ms[2])
        .value("worker_encode_ms", tiles.stage_ms[3])
        .value("worker_seal_ms", tiles.stage_ms[4])
        .value("generator_ms", tiles.generator_ms);

    structured.section("memory")
        .value("ram_bytes", stats_.ram_usage_bytes)
        .value("ram_peak_bytes", stats_.ram_peak_bytes)
        .value("commit_bytes", stats_.commit_bytes)
        .value("commit_peak_bytes", stats_.commit_peak_bytes)
        .value("vram_bytes", stats_.vram_usage_bytes)
        .value("vram_peak_bytes", stats_.vram_peak_bytes)
        .value("resident_chunks", world_memory.resident_chunks)
        .value("staged_chunks", world_memory.staged_chunks)
        .value("known_columns", world_memory.known_columns)
        .value("known_tiles", world_memory.known_tiles)
        .value("stored_tiles", world_memory.stored_tiles)
        .value("stored_bytes", world_memory.stored_bytes)
        .value("light_bytes", world_memory.light_bytes)
        .value("model_highwater_bytes", static_cast<uint64>(pool.highwater_bytes))
        .value("model_allocated_bytes", static_cast<uint64>(pool.allocated_bytes))
        .value("ecs_pool_bytes", static_cast<uint64>(registry.memory_bytes()))
        .value("buffer_reserved_bytes", static_cast<uint64>(blocks.reserved))
        .value("buffer_used_bytes", static_cast<uint64>(blocks.handed_out));

    const surface_light_stats surfaces = renderer_->get_surface_light_stats();
    structured.section("surface light")
        .value("emitters", static_cast<uint64>(surfaces.emitters))
        .value("dropped", static_cast<uint64>(surfaces.dropped))
        .value("cells", static_cast<uint64>(surfaces.cells))
        .value("rays", static_cast<uint64>(surfaces.rays))
        .value("refused", static_cast<uint64>(surfaces.refused));

    auto& lights = structured.section("lights");
    lights.value("capacity", static_cast<uint64>(renderer_->get_point_light_settings().capacity))
        .value("placed", static_cast<uint64>(points.considered + points.merged))
        .value("merged", static_cast<uint64>(points.merged))
        .value("in_view", static_cast<uint64>(points.visible))
        .value("chosen", static_cast<uint64>(points.selected))
        .value("overflow", static_cast<uint64>(points.overflow))
        .value("reserved", static_cast<uint64>(points.reserved));
    structured.section("meshing")
        .value("chunks", meshing.chunks)
        .value("quads", meshing.quads)
        .value("total_ms", static_cast<float64>(meshing.total_ms), 1)
        .value("mean_us", static_cast<float64>(meshing.mean_us), 0)
        .value("p50_us", static_cast<float64>(meshing.p50_us), 0)
        .value("p99_us", static_cast<float64>(meshing.p99_us), 0)
        .value("max_us", static_cast<float64>(meshing.max_us), 0)
        .value("queue_peak", static_cast<uint64>(meshing.queue_peak));

    application.collect_report(structured);

    if (const auto saved = fs::write_text(bench_.json_path, structured.to_json()); !saved) {
        log::error(lc_bench_, "cannot write bench json: {}", saved.error().describe());
    }
}

auto engine::render_(
    app& application, float32 delta_time
) -> bool {
    auto& world            = get_world();
    stats_.track_ms        = measure_ms([&] { renderer_->track(world); });
    bool opened            = false;
    stats_.world_render_ms = measure_ms([&] {
        stats_.begin_frame_ms = measure_ms([&] { opened = renderer_->begin_frame(); });
        if (!opened) {
            return;
        }
        stats_.app_render_ms = measure_ms([&] { application.render(delta_time); });
        stats_.debug_tool_ms = measure_ms([&] { debug_tool_->render(delta_time); });
        stats_.renderer_ms   = measure_ms([&] { renderer_->render(world, *camera_); });
        stats_.end_frame_ms  = measure_ms([&] { renderer_->end_frame(); });
    });
    return opened;
}

auto engine::get_stats() const -> const engine_stats& {
    return stats_;
}

auto engine::update_stats() -> void {
    const auto current_time = std::chrono::high_resolution_clock::now();
    frame_end_time_         = current_time;
    stats_.frame_ms =
        std::chrono::duration<float32>(current_time - frame_start_time_).count() * 1000.0f;

    if (stats_.frame_ms > 0.0f) {
        stats_.fps = 1000.0f / stats_.frame_ms;
    }

    const auto time_since_last_memory_update =
        std::chrono::duration<float32>(current_time - last_memory_update_time_).count();
    if (time_since_last_memory_update >= memory_update_interval_sec_) {
        update_memory_stats_();
        last_memory_update_time_ = current_time;
        display_hz_              = window_->refresh_rate();
        measure_cpu_load_();
    }
}

auto engine::update_memory_stats_() -> void {
    stats_.ram_usage_bytes   = calculate_ram_usage();
    stats_.commit_bytes      = calculate_commit_usage();
    stats_.vram_usage_bytes  = calculate_vram_usage();
    stats_.ram_peak_bytes    = std::max(stats_.ram_peak_bytes, stats_.ram_usage_bytes);
    stats_.commit_peak_bytes = std::max(stats_.commit_peak_bytes, stats_.commit_bytes);
    stats_.vram_peak_bytes   = std::max(stats_.vram_peak_bytes, stats_.vram_usage_bytes);
}

auto engine::measure_cpu_load_() -> void {
#ifdef _WIN32
    constexpr uint32 logged_readings = 15;
    const auto ticks_of              = [](const FILETIME& time) {
        return (static_cast<uint64>(time.dwHighDateTime) << 32U) | time.dwLowDateTime;
    };
    FILETIME idle{};
    FILETIME kernel{};
    FILETIME user{};
    FILETIME made{};
    FILETIME gone{};
    FILETIME own_kernel{};
    FILETIME own_user{};
    if (GetSystemTimes(&idle, &kernel, &user) == 0 ||
        GetProcessTimes(GetCurrentProcess(), &made, &gone, &own_kernel, &own_user) == 0) {
        return;
    }
    const std::array<uint64, 3> now{
        ticks_of(idle), ticks_of(kernel) + ticks_of(user), ticks_of(own_kernel) + ticks_of(own_user)
    };
    const uint64 whole = now[1] - cpu_ticks_seen_[1];
    if (cpu_readings_ > 0 && whole > 0) {
        const uint64 rested = now[0] - cpu_ticks_seen_[0];
        stats_.machine_cpu_share =
            1.0f - (static_cast<float32>(rested) / static_cast<float32>(whole));
        stats_.process_cpu_share =
            static_cast<float32>(now[2] - cpu_ticks_seen_[2]) / static_cast<float32>(whole);
        if (cpu_readings_ <= logged_readings) {
            log::info(
                lc_bench_,
                "cpu load in second {}: machine {:.0f} %, this process {:.0f} %, others {:.0f} %",
                cpu_readings_,
                stats_.machine_cpu_share * 100.0f,
                stats_.process_cpu_share * 100.0f,
                (stats_.machine_cpu_share - stats_.process_cpu_share) * 100.0f
            );
        }
    }
    cpu_ticks_seen_ = now;
    ++cpu_readings_;
#endif
}

auto engine::calculate_ram_usage() -> uint64 {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    if (GetProcessMemoryInfo(
            GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)
        )) {
        return pmc.WorkingSetSize;
    }
#endif
    return 0;
}

auto engine::calculate_commit_usage() -> uint64 {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    if (GetProcessMemoryInfo(
            GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)
        )) {
        return pmc.PrivateUsage;
    }
#endif
    return 0;
}

auto engine::calculate_vram_usage() const -> uint64 {
    return vulkan_context_->get_device_memory_usage();
}

}  // namespace vw::gfx
