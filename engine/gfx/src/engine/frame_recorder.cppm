export module vw.gfx:engine.frame_recorder;

import std;

import vw.core;
import :engine.report;
import vw.world;
import :engine.stats;
import :renderer;

namespace vw::gfx {

struct frame_sample {
    engine_stats engine{};
    render_timing_stats render{};
    ecs::world_grid_system_stats grid{};

    uint32 sky_uploads      = 0;
    uint32 sky_waiting      = 0;
    uint32 occupancy_packed = 0;
    uint32 occupancy_queued = 0;
    uint32 meshes_waiting   = 0;
    uint32 meshes_meshing   = 0;
    uint32 meshes_writing   = 0;
};

struct trace_extra {
    std::string_view name;
    float32 value = 0.0f;
};

auto write_trace_header(std::ostream& out, bool timed, std::span<const trace_extra> extras) -> void;
auto write_trace_row(
    std::ostream& out,
    uint64 frame,
    const frame_sample& sample,
    bool timed,
    std::span<const trace_extra> extras
) -> void;

class trace_sink final {
public:
    trace_sink() = default;
    ~trace_sink();

    trace_sink(const trace_sink&)                    = delete;
    auto operator=(const trace_sink&) -> trace_sink& = delete;
    trace_sink(trace_sink&&)                         = delete;
    auto operator=(trace_sink&&) -> trace_sink&      = delete;

    [[nodiscard]] auto open(const std::string& path) -> bool;
    auto close() -> void;

    [[nodiscard]] auto is_open() const -> bool {
        return open_;
    }

    [[nodiscard]] auto rows() -> std::ostream& {
        return rows_;
    }

    auto hand_over() -> void;

private:
    std::optional<fs::file_writer> file_;
    std::optional<fs::file_error> error_;
    std::ostringstream rows_;
    std::mutex guard_;
    std::condition_variable_any wake_;
    std::string handed_;
    std::jthread writer_;
    bool open_ = false;
};

class frame_recorder final {
public:
    explicit frame_recorder(uint32 capacity);

    auto record(const frame_sample& sample, std::span<const ecs::system_timing> systems) -> void;

    [[nodiscard]] auto sample_count() const -> uint32;
    [[nodiscard]] auto report() const -> std::string;

    auto collect(gfx::report& out) const -> void;

    [[nodiscard]] auto write_series(fs::file_writer& out) const
        -> std::expected<void, fs::file_error>;

private:
    using stage_getter = auto (*)(const frame_sample&) -> float32;

    [[nodiscard]] auto percentile_of(stage_getter get, float32 quantile) const -> float32;
    [[nodiscard]] auto system_percentile_(std::size_t system, float32 quantile) const -> float32;
    [[nodiscard]] auto sorted_percentile_(float32 quantile) const -> float32;

    std::vector<frame_sample> samples_;
    std::vector<std::string_view> system_names_;
    std::vector<float32> system_ms_;
    mutable std::vector<float32> scratch_;
};

}  // namespace vw::gfx
