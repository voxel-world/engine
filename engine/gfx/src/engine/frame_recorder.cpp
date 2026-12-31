module vw.gfx;

import std;
import vw.core;
import vw.world;
import :engine.frame_recorder;

namespace vw::gfx {

namespace {

struct stage_desc {
    std::string_view name;
    auto (*get)(const frame_sample&) -> float32;
};

template <gpu_stage Stage>
constexpr auto gpu_stage_desc() -> stage_desc {
    return {
        gpu_stage_names[static_cast<uint32>(Stage)],
        [](const frame_sample& s) -> float32 {
            return s.render.gpu.ms[static_cast<uint32>(Stage)];
        },
    };
}

constexpr std::array cpu_stages{
    stage_desc{"frame", [](const frame_sample& s) -> float32 { return s.engine.frame_ms; }},
    stage_desc{
        "poll_events", [](const frame_sample& s) -> float32 { return s.engine.poll_events_ms; }
    },
    stage_desc{
        "world_update", [](const frame_sample& s) -> float32 { return s.engine.world_update_ms; }
    },
    stage_desc{
        "app_update", [](const frame_sample& s) -> float32 { return s.engine.app_update_ms; }
    },
    stage_desc{"track", [](const frame_sample& s) -> float32 { return s.engine.track_ms; }},
    stage_desc{
        "world_render", [](const frame_sample& s) -> float32 { return s.engine.world_render_ms; }
    },
    stage_desc{
        "begin_frame", [](const frame_sample& s) -> float32 { return s.engine.begin_frame_ms; }
    },
    stage_desc{
        "app_render", [](const frame_sample& s) -> float32 { return s.engine.app_render_ms; }
    },
    stage_desc{
        "debug_tool", [](const frame_sample& s) -> float32 { return s.engine.debug_tool_ms; }
    },
    stage_desc{"renderer", [](const frame_sample& s) -> float32 { return s.engine.renderer_ms; }},
    stage_desc{"end_frame", [](const frame_sample& s) -> float32 { return s.engine.end_frame_ms; }},
    stage_desc{"mesh_sync", [](const frame_sample& s) -> float32 { return s.render.mesh_sync_ms; }},
    stage_desc{
        "occupancy_update",
        [](const frame_sample& s) -> float32 { return s.render.occupancy_update_ms; }
    },
    stage_desc{"sky_light", [](const frame_sample& s) -> float32 { return s.render.light_map_ms; }},
    stage_desc{
        "buffer_pool_update",
        [](const frame_sample& s) -> float32 { return s.render.buffer_pool_update_ms; }
    },
    stage_desc{
        "compute_cull", [](const frame_sample& s) -> float32 { return s.render.compute_cull_ms; }
    },
    stage_desc{
        "light_gather", [](const frame_sample& s) -> float32 { return s.render.light_gather_ms; }
    },
    stage_desc{
        "lamp_gather", [](const frame_sample& s) -> float32 { return s.render.lamp_gather_ms; }
    },
    stage_desc{
        "grass_prepare", [](const frame_sample& s) -> float32 { return s.render.grass_prepare_ms; }
    },
    stage_desc{
        "world_pass", [](const frame_sample& s) -> float32 { return s.render.world_pass_ms; }
    },
    stage_desc{
        "world_pass_uniform",
        [](const frame_sample& s) -> float32 { return s.render.world_pass_uniform_ms; }
    },
    stage_desc{
        "world_pass_geometry",
        [](const frame_sample& s) -> float32 { return s.render.world_pass_geometry_ms; }
    },
    stage_desc{
        "world_pass_debug",
        [](const frame_sample& s) -> float32 { return s.render.world_pass_debug_ms; }
    },
    stage_desc{
        "world_pass_imgui",
        [](const frame_sample& s) -> float32 { return s.render.world_pass_imgui_ms; }
    },
    stage_desc{"grid_stage", [](const frame_sample& s) -> float32 { return s.grid.stage_ms; }},
    stage_desc{
        "grid_integrate", [](const frame_sample& s) -> float32 { return s.grid.integrate_ms; }
    },
    stage_desc{
        "grid_boundary_from",
        [](const frame_sample& s) -> float32 { return s.grid.boundary_from_ms; }
    },
    stage_desc{
        "grid_chunk_create", [](const frame_sample& s) -> float32 { return s.grid.chunk_create_ms; }
    },
    stage_desc{"grid_requests", [](const frame_sample& s) -> float32 { return s.grid.request_ms; }},
    stage_desc{"grid_plan", [](const frame_sample& s) -> float32 { return s.grid.plan_ms; }},
    stage_desc{"grid_unload", [](const frame_sample& s) -> float32 { return s.grid.unload_ms; }},
    stage_desc{"grid_light", [](const frame_sample& s) -> float32 { return s.grid.light_ms; }},
};

struct counter_desc {
    std::string_view name;
    auto (*get)(const frame_sample&) -> uint32;
};

constexpr std::array counters{
    counter_desc{
        "grid_pending", [](const frame_sample& s) -> uint32 { return s.grid.pending_count; }
    },
    counter_desc{
        "grid_staged", [](const frame_sample& s) -> uint32 { return s.grid.staged_count; }
    },
    counter_desc{"grid_ready", [](const frame_sample& s) -> uint32 { return s.grid.ready_count; }},
    counter_desc{
        "tiles_pending", [](const frame_sample& s) -> uint32 { return s.grid.tiles_pending; }
    },
    counter_desc{
        "reads_pending", [](const frame_sample& s) -> uint32 { return s.grid.reads_pending; }
    },
    counter_desc{"sky_uploads", [](const frame_sample& s) -> uint32 { return s.sky_uploads; }},
    counter_desc{"sky_waiting", [](const frame_sample& s) -> uint32 { return s.sky_waiting; }},
    counter_desc{
        "occupancy_packed", [](const frame_sample& s) -> uint32 { return s.occupancy_packed; }
    },
    counter_desc{
        "occupancy_queued", [](const frame_sample& s) -> uint32 { return s.occupancy_queued; }
    },
    counter_desc{
        "meshes_waiting", [](const frame_sample& s) -> uint32 { return s.meshes_waiting; }
    },
    counter_desc{
        "meshes_meshing", [](const frame_sample& s) -> uint32 { return s.meshes_meshing; }
    },
    counter_desc{
        "meshes_writing", [](const frame_sample& s) -> uint32 { return s.meshes_writing; }
    },
};

struct counter_summary {
    float64 mean;
    uint32 p95;
    uint32 max;
    uint32 last;
};

template <typename Write>
auto summarize_counters(
    std::span<const frame_sample> samples, Write&& write
) -> void {
    if (samples.empty()) {
        return;
    }

    std::vector<uint32> values;
    values.reserve(samples.size());
    const auto p95_index = (samples.size() * 95 + 99) / 100 - 1;
    for (const auto& counter : counters) {
        values.clear();
        uint64 sum  = 0;
        uint32 peak = 0;
        for (const auto& sample : samples) {
            const uint32 value = counter.get(sample);
            values.push_back(value);
            sum += value;
            peak = std::max(peak, value);
        }
        const uint32 last = values.back();
        std::ranges::nth_element(values, values.begin() + static_cast<std::ptrdiff_t>(p95_index));
        write(
            counter.name,
            counter_summary{
                .mean = static_cast<float64>(sum) / static_cast<float64>(samples.size()),
                .p95  = values[p95_index],
                .max  = peak,
                .last = last,
            }
        );
    }
}

constexpr std::array gpu_stages{
    gpu_stage_desc<gpu_stage::frame>(),
    gpu_stage_desc<gpu_stage::buffer_upload>(),
    gpu_stage_desc<gpu_stage::compute_cull>(),
    gpu_stage_desc<gpu_stage::world_pass>(),
    gpu_stage_desc<gpu_stage::world_geometry>(),
    gpu_stage_desc<gpu_stage::sun_rays>(),
    gpu_stage_desc<gpu_stage::ray_denoise>(),
    gpu_stage_desc<gpu_stage::ray_settle>(),
    gpu_stage_desc<gpu_stage::surface_light>(),
    gpu_stage_desc<gpu_stage::lighting>(),
    gpu_stage_desc<gpu_stage::taa>(),
    gpu_stage_desc<gpu_stage::overlay>(),
    gpu_stage_desc<gpu_stage::world_imgui>(),
    gpu_stage_desc<gpu_stage::bloom>(),
    gpu_stage_desc<gpu_stage::composite>(),
};

}  // namespace

frame_recorder::frame_recorder(
    uint32 capacity
) {
    samples_.reserve(capacity);
    scratch_.reserve(capacity);
}

auto frame_recorder::record(
    const frame_sample& sample, std::span<const ecs::system_timing> systems
) -> void {
    if (samples_.empty()) {
        system_names_.clear();
        for (const auto& timing : systems) {
            system_names_.push_back(timing.name);
        }
        system_ms_.reserve(samples_.capacity() * system_names_.size());
    }
    samples_.push_back(sample);
    for (std::size_t at = 0; at < system_names_.size(); ++at) {
        system_ms_.push_back(at < systems.size() ? systems[at].ms : 0.0f);
    }
}

auto frame_recorder::sample_count() const -> uint32 {
    return static_cast<uint32>(samples_.size());
}

auto frame_recorder::percentile_of(
    stage_getter get, float32 quantile
) const -> float32 {
    if (samples_.empty()) {
        return 0.0f;
    }

    scratch_.clear();
    for (const auto& sample : samples_) {
        scratch_.push_back(get(sample));
    }
    return sorted_percentile_(quantile);
}

auto frame_recorder::system_percentile_(
    std::size_t system, float32 quantile
) const -> float32 {
    if (samples_.empty()) {
        return 0.0f;
    }

    scratch_.clear();
    for (std::size_t at = 0; at < samples_.size(); ++at) {
        scratch_.push_back(system_ms_[(at * system_names_.size()) + system]);
    }
    return sorted_percentile_(quantile);
}

auto frame_recorder::sorted_percentile_(
    float32 quantile
) const -> float32 {
    std::ranges::sort(scratch_);

    const auto count = static_cast<float32>(scratch_.size());
    const auto rank  = static_cast<uint64>(std::ceil(quantile * count));
    const auto index = std::clamp<uint64>(rank, 1, scratch_.size()) - 1;
    return scratch_[index];
}

auto frame_recorder::report() const -> std::string {
    std::string out;
    auto sink = std::back_inserter(out);

    if (samples_.empty()) {
        return "no samples recorded\n";
    }

    std::format_to(sink, "samples: {}\n", samples_.size());

    const auto frame_p50 = percentile_of(cpu_stages.front().get, 0.50f);
    if (frame_p50 > 0.0f) {
        std::format_to(sink, "fps at median frame: {:.1f}\n", 1000.0f / frame_p50);
    }

    const auto write_row = [&](const stage_desc& stage) -> void {
        std::format_to(
            sink,
            "{:<21}{:9.3f}{:9.3f}{:9.3f}{:9.3f}\n",
            stage.name,
            percentile_of(stage.get, 0.50f),
            percentile_of(stage.get, 0.95f),
            percentile_of(stage.get, 0.99f),
            percentile_of(stage.get, 1.00f)
        );
    };

    std::format_to(
        sink, "\n{:<21}{:>9}{:>9}{:>9}{:>9}\n", "stage (ms)", "p50", "p95", "p99", "max"
    );

    for (const auto& stage : cpu_stages) {
        write_row(stage);
    }

    std::format_to(
        sink, "\n{:<21}{:>9}{:>9}{:>9}{:>9}\n", "system (ms)", "p50", "p95", "p99", "max"
    );
    for (std::size_t system = 0; system < system_names_.size(); ++system) {
        std::format_to(
            sink,
            "{:<21}{:9.3f}{:9.3f}{:9.3f}{:9.3f}\n",
            system_names_[system],
            system_percentile_(system, 0.50f),
            system_percentile_(system, 0.95f),
            system_percentile_(system, 0.99f),
            system_percentile_(system, 1.00f)
        );
    }

    std::format_to(
        sink, "\n{:<21}{:>11}{:>9}{:>9}{:>9}\n", "counter", "mean", "p95", "max", "last"
    );
    summarize_counters(samples_, [&](std::string_view name, counter_summary stats) {
        std::format_to(
            sink, "{:<21}{:11.3f}{:9}{:9}{:9}\n", name, stats.mean, stats.p95, stats.max, stats.last
        );
    });

    if (!samples_.front().render.gpu.supported) {
        std::format_to(sink, "\ngpu timestamps: unsupported on this device\n");
        return out;
    }

    std::format_to(
        sink, "\n{:<21}{:>9}{:>9}{:>9}{:>9}\n", "gpu stage (ms)", "p50", "p95", "p99", "max"
    );
    for (const auto& stage : gpu_stages) {
        write_row(stage);
    }

    return out;
}

auto write_trace_header(
    std::ostream& out, bool timed, std::span<const trace_extra> extras
) -> void {
    std::string line = "index";
    const auto name  = [&](const auto& metric) -> void {
        line += ',';
        line += metric.name;
    };
    std::ranges::for_each(cpu_stages, name);
    std::ranges::for_each(counters, name);
    for (const auto& extra : extras) {
        line += ',';
        line += extra.name;
    }
    if (timed) {
        std::ranges::for_each(gpu_stages, name);
    }
    out << line << '\n';
}

auto write_trace_row(
    std::ostream& out,
    uint64 frame,
    const frame_sample& sample,
    bool timed,
    std::span<const trace_extra> extras
) -> void {
    std::string line = std::format("{}", frame);
    const auto cell  = [&](const stage_desc& stage) -> void {
        std::format_to(std::back_inserter(line), ",{:.4f}", stage.get(sample));
    };
    std::ranges::for_each(cpu_stages, cell);
    for (const auto& counter : counters) {
        std::format_to(std::back_inserter(line), ",{}", counter.get(sample));
    }
    for (const auto& extra : extras) {
        std::format_to(std::back_inserter(line), ",{:.4f}", extra.value);
    }
    if (timed) {
        std::ranges::for_each(gpu_stages, cell);
    }
    out << line << '\n';
}

trace_sink::~trace_sink() {
    close();
}

auto trace_sink::open(
    const std::string& path
) -> bool {
    close();
    auto opened = fs::file_writer::open(path);
    if (!opened) {
        log::error("cannot open frame trace: {}", opened.error().describe());
        return false;
    }
    file_.emplace(std::move(*opened));
    error_.reset();
    rows_.str({});
    rows_.clear();
    handed_.clear();
    open_   = true;
    writer_ = std::jthread{[this](const std::stop_token& stopping) {
        while (true) {
            std::string taken;
            {
                std::unique_lock lock{guard_};
                wake_.wait(lock, stopping, [this] { return !handed_.empty(); });
                taken.swap(handed_);
            }
            if (taken.empty()) {
                return;
            }
            if (!error_) {
                if (const auto written = file_->write_text(taken); !written) {
                    error_ = written.error();
                }
            }
        }
    }};
    return true;
}

auto trace_sink::hand_over() -> void {
    if (!open_) {
        return;
    }
    std::string fresh = std::move(rows_).str();
    rows_.str({});
    if (fresh.empty()) {
        return;
    }
    {
        const std::scoped_lock lock{guard_};
        handed_ += fresh;
    }
    wake_.notify_one();
}

auto trace_sink::close() -> void {
    if (!open_) {
        return;
    }
    hand_over();
    writer_.request_stop();
    writer_.join();
    if (!error_ && !handed_.empty()) {
        if (const auto written = file_->write_text(handed_); !written) {
            error_ = written.error();
        }
    }
    if (const auto closed = file_->close(); !closed && !error_) {
        error_ = closed.error();
    }
    if (error_) {
        log::error("cannot write frame trace: {}", error_->describe());
    }
    file_.reset();
    handed_.clear();
    open_ = false;
}

auto frame_recorder::write_series(
    fs::file_writer& out
) const -> std::expected<void, fs::file_error> {
    const bool timed = !samples_.empty() && samples_.front().render.gpu.supported;

    constexpr std::size_t batch_size = 65536;
    std::string batch;
    batch.reserve(batch_size);
    std::string line      = "sample";
    const auto write_line = [&]() -> std::expected<void, fs::file_error> {
        batch += line;
        batch.push_back('\n');
        if (batch.size() < batch_size) {
            return {};
        }
        const auto written = out.write_text(batch);
        batch.clear();
        return written;
    };
    const auto name = [&](const auto& metric) -> void {
        line += ',';
        line += metric.name;
    };
    std::ranges::for_each(cpu_stages, name);
    for (const auto system : system_names_) {
        line += ',';
        line += system;
    }
    std::ranges::for_each(counters, name);
    if (timed) {
        std::ranges::for_each(gpu_stages, name);
    }
    if (const auto written = write_line(); !written) {
        return written;
    }

    for (std::size_t at = 0; at < samples_.size(); ++at) {
        const frame_sample& sample = samples_[at];

        line.clear();
        std::format_to(std::back_inserter(line), "{}", at);
        const auto cell = [&](const stage_desc& stage) -> void {
            std::format_to(std::back_inserter(line), ",{:.4f}", stage.get(sample));
        };
        std::ranges::for_each(cpu_stages, cell);
        for (std::size_t system = 0; system < system_names_.size(); ++system) {
            std::format_to(
                std::back_inserter(line),
                ",{:.4f}",
                system_ms_[(at * system_names_.size()) + system]
            );
        }
        for (const auto& counter : counters) {
            std::format_to(std::back_inserter(line), ",{}", counter.get(sample));
        }
        if (timed) {
            std::ranges::for_each(gpu_stages, cell);
        }
        if (const auto written = write_line(); !written) {
            return written;
        }
    }
    return out.write_text(batch);
}

auto frame_recorder::collect(
    gfx::report& out
) const -> void {
    if (samples_.empty()) {
        return;
    }

    auto& section = out.section("stages");

    const auto write_stage = [&](const stage_desc& stage) -> void {
        auto& row = section.sub(std::string{stage.name});
        row.value("p50", static_cast<float64>(percentile_of(stage.get, 0.50f)))
            .value("p95", static_cast<float64>(percentile_of(stage.get, 0.95f)))
            .value("p99", static_cast<float64>(percentile_of(stage.get, 0.99f)))
            .value("max", static_cast<float64>(percentile_of(stage.get, 1.00f)));
    };

    for (const auto& stage : cpu_stages) {
        write_stage(stage);
    }

    {
        auto& systems = out.section("systems");
        for (std::size_t system = 0; system < system_names_.size(); ++system) {
            auto& row = systems.sub(std::string{system_names_[system]});
            row.value("p50", static_cast<float64>(system_percentile_(system, 0.50f)))
                .value("p95", static_cast<float64>(system_percentile_(system, 0.95f)))
                .value("p99", static_cast<float64>(system_percentile_(system, 0.99f)))
                .value("max", static_cast<float64>(system_percentile_(system, 1.00f)));
        }
    }

    auto& counts = out.section("counters");
    summarize_counters(samples_, [&](std::string_view name, counter_summary stats) {
        counts.sub(name)
            .value("mean", stats.mean, 6)
            .value("p95", static_cast<uint64>(stats.p95))
            .value("max", static_cast<uint64>(stats.max))
            .value("last", static_cast<uint64>(stats.last));
    });

    if (!samples_.front().render.gpu.supported) {
        return;
    }

    for (const auto& stage : gpu_stages) {
        write_stage(stage);
    }
}

}  // namespace vw::gfx
