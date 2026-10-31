module;

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <Psapi.h>
#endif

module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.platform;
import :vk;
import :engine;
import :engine.frame_recorder;

namespace vw::gfx {

namespace {
constexpr log::log_category lc_bench_{"bench"};

constexpr std::chrono::milliseconds hidden_window_tick{16};

}  // namespace

engine::engine(
    int32 width, int32 height, std::string_view title, bench_config bench, uint32 msaa_samples
)
    : bench_(std::move(bench)) {
    if (bench_.enabled()) {
        recorder_ = std::make_unique<frame_recorder>(bench_.measure_frames);
    }

    if (!bench_.trace_path.empty()) {
        if (!trace_.open(bench_.trace_path)) {
            log::error(lc_bench_, "cannot write frame trace to {}", bench_.trace_path);
        }
    }

    jobs_           = std::make_unique<vw::job_system>(bench_.workers);
    window_         = std::make_unique<window>(width, height, title);
    vulkan_context_ = std::make_unique<vulkan_context>(*window_);
    renderer_       = std::make_unique<renderer_type>(
        *vulkan_context_, *window_, voxel_registry_, *jobs_, msaa_samples,
        bench_.present);
    camera_ =
        std::make_unique<camera>(45.0f, static_cast<float>(width) / static_cast<float>(height));
    world_      = std::make_unique<world_type>(voxel_registry_);
    debug_tool_ = std::make_unique<debug_window_type>(*this);

    app_ = std::make_unique<app_type>(*this);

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

auto engine::get_voxel_registry() const -> const voxel_registry& {
    return voxel_registry_;
}

auto engine::get_debug_tool() const -> debug_window_type& {
    return *debug_tool_;
}

auto engine::main_loop() -> void {
    // см. docs/architecture/render-frame.md#кадр-и-вывод-изображения
    window_->show();

    running_         = true;
    last_frame_time_ = std::chrono::high_resolution_clock::now();

    while (running_ && !window_->should_close()) {
        pace_frame_();

        frame_start_time_ = std::chrono::high_resolution_clock::now();
        if (frame_index_ > 0) {
            stats_.between_frames_ms =
                std::chrono::duration<float32, std::milli>(frame_start_time_ - frame_end_time_).count();
        }

        auto current_time = std::chrono::high_resolution_clock::now();
        auto delta_time   = std::chrono::duration<float>(current_time - last_frame_time_).count();
        delta_time        = std::min(delta_time, 0.1f);

        if (bench_.fixed_delta_seconds > 0.0f) {
            delta_time = bench_.fixed_delta_seconds;
        }

        stats_.poll_events_ms = measure_ms([&] { window_->poll_events(); });

        const bool presented = render(delta_time);

        update_stats();
        last_frame_time_ = current_time;
        ++frame_index_;
        note_hitch_();

        if (bench_.enabled() && presented) {
            bench_tick_();
        }
        if (trace_.is_open() && presented) {
            trace_tick_();
        }

        if (!presented && !renderer_->has_drawable_surface()) {
            std::this_thread::sleep_for(hidden_window_tick);
        }
    }
}

// см. docs/architecture/render-frame.md#режим-показа
auto engine::pace_frame_() -> void {
    const auto& present = renderer_->get_present_settings();
    const float32 hz    = present.pace == present_pace::capped    ? present.capped_hz
                        : present.pace == present_pace::matched ? static_cast<float32>(display_hz_)
                                                                : 0.0f;
    if (hz <= 0.0f) {
        next_frame_at_ = {};
        return;
    }

    const auto interval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<float64>(1.0 / static_cast<float64>(hz))
    );
    const auto now = std::chrono::steady_clock::now();
    if (next_frame_at_ == std::chrono::steady_clock::time_point{} || now - next_frame_at_ > interval) {
        next_frame_at_ = now;
    }
    sleep_until_(next_frame_at_);
    next_frame_at_ += interval;
}

auto engine::sleep_until_(std::chrono::steady_clock::time_point wake) -> void {
    constexpr auto spun = std::chrono::microseconds{600};

#ifdef _WIN32
    if (pace_timer_ == nullptr) {
        pace_timer_ = CreateWaitableTimerExW(
            nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS
        );
    }
    if (const auto left = wake - std::chrono::steady_clock::now(); pace_timer_ != nullptr && left > spun) {
        LARGE_INTEGER due{};
        due.QuadPart = -std::chrono::duration_cast<std::chrono::nanoseconds>(left - spun).count() / 100;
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

// см. docs/optimization.md#производительность-движка
auto engine::note_hitch_() const -> void {
    constexpr float32 hitch_ms        = 25.0f;
    constexpr uint64 settling_frames  = 30;
    if (frame_index_ < settling_frames ||
        (stats_.frame_ms < hitch_ms && stats_.between_frames_ms < hitch_ms)) {
        return;
    }
    const auto& render = renderer_->get_stats().timing;
    log::warn(
        lc_bench_,
        "hitch at {:.2f} s, frame {}: frame {:.1f} ms, before it {:.1f} | events {:.1f}, world {:.1f}, "
        "app update {:.1f}, track {:.1f}, begin {:.1f}, app render {:.1f}, debug {:.1f}, renderer {:.1f} "
        "(mesh sync {:.1f}, pool {:.1f}, grass {:.1f}, light cache {:.1f}), end {:.1f}",
        std::chrono::duration<float32>(std::chrono::high_resolution_clock::now() - start_time_).count(),
        frame_index_, stats_.frame_ms, stats_.between_frames_ms, stats_.poll_events_ms,
        stats_.world_update_ms, stats_.app_update_ms, stats_.track_ms, stats_.begin_frame_ms,
        stats_.app_render_ms, stats_.debug_tool_ms, stats_.renderer_ms, render.mesh_sync_ms,
        render.buffer_pool_update_ms, render.grass_prepare_ms, render.light_cache_ms, stats_.end_frame_ms
    );
}

auto engine::bench_tick_() -> void {
    if (!app_->is_bench_ready()) {
        bench_start_frame_ = frame_index_;
        return;
    }

    if (!ready_recorded_) {
        ready_recorded_ = true;
        ready_frames_   = frame_index_;
        ready_ms_       = std::chrono::duration<float32, std::milli>(
                        std::chrono::high_resolution_clock::now() - start_time_
                    ).count();
    }

    if (frame_index_ - bench_start_frame_ <= bench_.warmup_frames) {
        return;
    }

    recorder_->record(sample_frame_(), world_->get_system_timings());

    if (recorder_->sample_count() >= bench_.measure_frames) {
        write_bench_report_();
        shutdown();
    }
}

auto engine::sample_frame_() const -> frame_sample {
    const auto& render = renderer_->get_stats();

    return {
        .engine  = stats_,
        .render  = render.timing,
        .grid    = world_->system<ecs::world_grid_system>().get_stats(),

        .light_bricks     = render.light_cache.bricks_frame,
        .light_waiting    = render.light_cache.waiting,
        .occupancy_packed = render.occupancy.packed_frame,
        .meshes_pending   = render.combined_buffers.mesh_pending,
    };
}

auto engine::trace_tick_() -> void {
    constexpr uint64 frames_between_flushes = 120;

    const frame_sample sample = sample_frame_();
    const auto& pool          = renderer_->get_stats().combined_buffers.timing;

    const float32 elapsed_ms = std::chrono::duration<float32, std::milli>(
        std::chrono::high_resolution_clock::now() - start_time_
    ).count();

    trace_extras_.clear();
    trace_extras_.push_back({"elapsed_ms", elapsed_ms});
    trace_extras_.push_back({"since_last_ms", elapsed_ms - trace_last_ms_});
    trace_last_ms_ = elapsed_ms;
    trace_extras_.push_back({"debug_tool", stats_.debug_tool_ms});
    trace_extras_.push_back({"app_update", stats_.app_update_ms});
    trace_extras_.push_back({"poll_events", stats_.poll_events_ms});
    trace_extras_.push_back({"track", stats_.track_ms});
    trace_extras_.push_back({"between_frames", stats_.between_frames_ms});
    trace_extras_.push_back({"pool_destroyed", pool.destroyed_ms});
    trace_extras_.push_back({"pool_meshes", pool.meshes_ms});
    trace_extras_.push_back({"pool_transforms", pool.transforms_ms});
    trace_extras_.push_back({"pool_staging_flush", pool.staging_flush_ms});
    trace_extras_.push_back({"occupancy_pack", renderer_->get_stats().occupancy.pack_ms});
    trace_extras_.push_back({
        "jobs_terrain", static_cast<float32>(jobs_->get_lane_stats(job_lane::terrain).queued)
    });
    trace_extras_.push_back({
        "jobs_mesh", static_cast<float32>(jobs_->get_lane_stats(job_lane::mesh).queued)
    });
    for (const auto& timing : world_->get_system_timings()) {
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

auto engine::write_bench_report_() const -> void {
    const auto props = vulkan_context_->get_physical_device().getProperties();

    std::string report_text = std::format(
        "gpu: {}\nbuild: {}\npresent mode: {}\nmsaa: {}x\nframes in flight: {}\nwarmup frames: {}\n{}",
        static_cast<const char*>(props.deviceName),
        build::config,
        renderer_->get_present_mode_name(),
        renderer_->get_msaa_samples(),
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

    const auto columns = world_->system<ecs::world_grid_system>().get_loader_stats();
    std::format_to(
        std::back_inserter(report_text),
        "\nterrain: {} columns, {} chunks, {:.1f} ms total\n"
        "  per column (us): mean {:.0f}  p50 {:.0f}  p99 {:.0f}  max {:.0f}\n"
        "  queue: {} left, {} peak\n",
        columns.columns,
        columns.chunks,
        columns.total_ms,
        columns.mean_us,
        columns.p50_us,
        columns.p99_us,
        columns.max_us,
        columns.queue_depth,
        columns.queue_peak
    );

    std::format_to(
        std::back_inserter(report_text),
        "\nscene ready after {} frames, {:.0f} ms\n",
        ready_frames_,
        ready_ms_
    );

    const auto grid = world_->system<ecs::world_grid_system>().get_stats();
    std::format_to(
        std::back_inserter(report_text),
        "\ngrid: {} chunks loaded, {} drawn, {} buried in rock or open air\n",
        grid.loaded_count,
        grid.drawn_count,
        grid.loaded_count - grid.drawn_count
    );

    const auto lod = world_->system<ecs::lod_system>().get_stats();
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

    const auto& pool  = world_->resource<asset::model_registry>().get_page_pool();
    const auto in_use = pool.allocated_count();

    constexpr auto to_mb = 1.0F / (1024.0F * 1024.0F);

    const auto fullest = [](uint32 used, uint32 capacity) -> float32 {
        return 100.0F * static_cast<float32>(used) / static_cast<float32>(capacity);
    };

    std::format_to(
        std::back_inserter(report_text),
        "\npages: {} in use, {} free, {:.0f} MB\n"
        "  binary {} of {} ({:.1f}%), palette {} of {} ({:.1f}%), dense {} of {} ({:.1f}%)\n"
        "memory: ram {:.0f} MB now, {:.0f} MB peak; commit {:.0f} MB now, {:.0f} MB peak; "
        "vram {:.0f} MB now, {:.0f} MB peak\n",
        in_use,
        pool.free_count(),
        static_cast<float32>(pool.bytes_reserved()) * to_mb,
        pool.binary_count(),
        asset::page_pool::binary_store::capacity,
        fullest(pool.binary_count(), asset::page_pool::binary_store::capacity),
        pool.palette_count(),
        asset::page_pool::palette_store::capacity,
        fullest(pool.palette_count(), asset::page_pool::palette_store::capacity),
        pool.dense_count(),
        asset::page_pool::dense_store::capacity,
        fullest(pool.dense_count(), asset::page_pool::dense_store::capacity),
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
        "memory blocks: {}, {:.0f} MB reserved, {:.0f} MB of it in buffers\n",
        blocks.blocks,
        static_cast<float32>(blocks.reserved) * to_mb,
        static_cast<float32>(blocks.handed_out) * to_mb
    );

    const auto& registry = world_->registry();
    std::format_to(
        std::back_inserter(report_text),
        "ecs: {} pools, {:.1f} MB in pools\n",
        registry.pool_count(),
        static_cast<float32>(registry.memory_bytes()) * to_mb
    );

    const auto& buffers = renderer_->get_stats().combined_buffers;

    float32 slot_mb = 0.0F;
    float32 used_mb = 0.0F;

    report_text += "\nbuffers by size class (quads): slots, load, MB\n";

    for (const auto& b : buffers.buffers) {
        const auto slot_bytes = static_cast<float32>(b.chunk_size.quad_count) * sizeof(quad);

        const auto held = static_cast<float32>(b.mesh_capacity) * slot_bytes * to_mb;
        const auto full = static_cast<float32>(b.mesh_count) * slot_bytes * to_mb;

        slot_mb += held;
        used_mb += full * b.quad_load_avg;

        std::format_to(
            std::back_inserter(report_text),
            "  {:>8}  {:>5} of {:<6}  peak {:<6}  water {:<6}  load {:.2f}  {:.1f} MB\n",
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
        "  total {:.0f} MB of slots, about {:.0f} MB of it geometry\n",
        slot_mb,
        used_mb
    );

    const auto& occupancy = renderer_->get_stats().occupancy;
    std::format_to(
        std::back_inserter(report_text),
        "\noccupancy: {} of {} slots known, {} queued; {} chunks packed, {:.1f} MB sent\n"
        "  packing peak {:.3f} ms in a frame\n"
        "  model volumes: {}, {:.1f} KB, {} refused\n",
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

    const auto& lit = renderer_->get_stats().light_cache;
    std::format_to(
        std::back_inserter(report_text),
        "light cache: {} bricks traced, {} waiting now, {} at most\n",
        lit.bricks_total,
        lit.waiting,
        lit.peak_waiting
    );

    const auto& cull = renderer_->get_stats().combined_buffers.chunk_cull;
    std::format_to(
        std::back_inserter(report_text),
        "\nchunk cull: {} of {} chunks visible ({:.1f}% hidden), walk {:.3f} ms\n"
        "  walked {} cells, {} of them empty; {} chunks with links, {} sealed, "
        "{} merged, {} pockets at most\n",
        cull.visible,
        cull.chunks,
        cull.chunks > 0
            ? 100.0F * static_cast<float32>(cull.chunks - cull.visible) /
                  static_cast<float32>(cull.chunks)
            : 0.0F,
        cull.walk_ms,
        cull.visited,
        cull.visited_empty,
        cull.known_links,
        cull.sealed,
        cull.merged,
        cull.max_pockets
    );

    report extra;
    if (app_) {
        app_->collect_report(extra);
    }
    report_text += extra.to_text();

    log::info(lc_bench_, "benchmark report\n{}", report_text);

    if (!bench_.report_path.empty()) {
        std::ofstream out{bench_.report_path};
        if (!out) {
            log::error(lc_bench_, "cannot write bench report to {}", bench_.report_path);
        } else {
            out << report_text;
        }
    }

    if (!bench_.series_path.empty()) {
        std::ofstream series{bench_.series_path};
        if (!series) {
            log::error(lc_bench_, "cannot write bench series to {}", bench_.series_path);
        } else {
            recorder_->write_series(series);
        }
    }

    if (bench_.json_path.empty()) {
        return;
    }

    report structured;
    structured.section("run")
        .value("gpu", std::string_view{static_cast<const char*>(props.deviceName)})
        .value("build", build::config)
        .value("present_mode", std::string_view{renderer_->get_present_mode_name()})
        .value("msaa_samples", static_cast<uint64>(renderer_->get_msaa_samples()))
        .value("frames_in_flight", static_cast<uint64>(renderer_type::get_frames_in_flight()))
        .value("warmup_frames", static_cast<uint64>(bench_.warmup_frames))
        .value("measured_frames", static_cast<uint64>(recorder_->sample_count()))
        .value("ready_frames", static_cast<uint64>(ready_frames_))
        .value("ready_ms", static_cast<float64>(ready_ms_), 1);

    recorder_->collect(structured);

    structured.section("meshing")
        .value("chunks", meshing.chunks)
        .value("quads", meshing.quads)
        .value("total_ms", static_cast<float64>(meshing.total_ms), 1)
        .value("mean_us", static_cast<float64>(meshing.mean_us), 0)
        .value("p50_us", static_cast<float64>(meshing.p50_us), 0)
        .value("p99_us", static_cast<float64>(meshing.p99_us), 0)
        .value("max_us", static_cast<float64>(meshing.max_us), 0)
        .value("queue_peak", static_cast<uint64>(meshing.queue_peak));

    if (app_) {
        app_->collect_report(structured);
    }

    std::ofstream json{bench_.json_path};
    if (!json) {
        log::error(lc_bench_, "cannot write bench json to {}", bench_.json_path);
        return;
    }
    json << structured.to_json();
}

auto engine::render(
    float delta_time
) -> bool {
    // см. docs/optimization.md#производительность-движка
    constexpr float32 loading_ms_per_frame = 0.2F;
    world_->resource<frame_budget>().start(loading_ms_per_frame);

    stats_.world_update_ms = measure_ms([&] { world_->update(delta_time); });

    stats_.app_update_ms = measure_ms([&] { app_->update(delta_time); });
    stats_.track_ms      = measure_ms([&] { renderer_->track(*world_); });

    bool opened = false;

    stats_.world_render_ms = measure_ms([&] {
        stats_.begin_frame_ms = measure_ms([&] { opened = renderer_->begin_frame(); });
        if (!opened) {
            return;
        }
        stats_.app_render_ms = measure_ms([&] { app_->render(delta_time); });
        stats_.debug_tool_ms = measure_ms([&] { debug_tool_->render(delta_time); });
        stats_.renderer_ms  = measure_ms([&] { renderer_->render(*world_, *camera_); });
        stats_.end_frame_ms = measure_ms([&] { renderer_->end_frame(); });
    });

    world_->clear_changed();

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
        stats_.ram_usage_bytes   = calculate_ram_usage();
        stats_.commit_bytes      = calculate_commit_usage();
        stats_.vram_usage_bytes  = calculate_vram_usage();
        stats_.ram_peak_bytes    = std::max(stats_.ram_peak_bytes, stats_.ram_usage_bytes);
        stats_.commit_peak_bytes = std::max(stats_.commit_peak_bytes, stats_.commit_bytes);
        stats_.vram_peak_bytes   = std::max(stats_.vram_peak_bytes, stats_.vram_usage_bytes);
        last_memory_update_time_ = current_time;
        display_hz_              = window_->refresh_rate();
        measure_cpu_load_();
    }
}

// см. docs/optimization.md#производительность-движка
auto engine::measure_cpu_load_() -> void {
#ifdef _WIN32
    constexpr uint32 logged_readings = 15;
    const auto ticks_of = [](const FILETIME& time) {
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
        const uint64 rested       = now[0] - cpu_ticks_seen_[0];
        stats_.machine_cpu_share  = 1.0f - (static_cast<float32>(rested) / static_cast<float32>(whole));
        stats_.process_cpu_share  =
            static_cast<float32>(now[2] - cpu_ticks_seen_[2]) / static_cast<float32>(whole);
        if (cpu_readings_ <= logged_readings) {
            log::info(
                lc_bench_, "cpu load in second {}: machine {:.0f} %, this process {:.0f} %, others {:.0f} %",
                cpu_readings_, stats_.machine_cpu_share * 100.0f, stats_.process_cpu_share * 100.0f,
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
    const auto chain = vulkan_context_->get_physical_device().getMemoryProperties2<
        vk::PhysicalDeviceMemoryProperties2,
        vk::PhysicalDeviceMemoryBudgetPropertiesEXT>();

    const auto& mem_props = chain.get<vk::PhysicalDeviceMemoryProperties2>().memoryProperties;
    const auto& budget    = chain.get<vk::PhysicalDeviceMemoryBudgetPropertiesEXT>();

    uint64 total_usage = 0;
    for (uint32 i = 0; i < mem_props.memoryHeapCount; ++i) {
        if (mem_props.memoryHeaps[i].flags & vk::MemoryHeapFlagBits::eDeviceLocal) {
            total_usage += budget.heapUsage[i];
        }
    }
    return total_usage;
}

}  // namespace vw::gfx
