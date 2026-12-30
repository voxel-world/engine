export module vw.gfx:engine;

export import :engine.app;
export import :engine.stats;
export import :engine.report;
import :debug.window;

import std;

import vw.core;
import vw.world;
import vw.gfx.window;
import :presentation;
import :camera;
import :render;
import :renderer;
import :engine.frame_recorder;

namespace vw::gfx {
using namespace ::vw::ecs;
using namespace ::vw::plat;
}  // namespace vw::gfx

export namespace vw::gfx {

struct engine_config {
    int32 width       = 1280;
    int32 height      = 720;
    std::string title = "Voxel World";
    bool decorated    = true;
    bench_config bench;
};

struct frame_update_stats {
    float32 world_ms = 0.0F;
    float32 app_ms   = 0.0F;
};

class engine final {
public:
    using renderer_type     = renderer;
    using world_type        = ecs::world;
    using debug_window_type = debug_window;
    using app_type          = app;

    engine(ecs::world& world, task_executor& executor, engine_config settings = {});
    explicit engine(ecs::world& world, engine_config settings = {});
    ~engine();

    engine(const engine&)                    = delete;
    auto operator=(const engine&) -> engine& = delete;

    [[nodiscard]] auto begin_frame() -> std::optional<float32>;
    auto render_frame(app& application, float32 delta_time, frame_update_stats updates = {})
        -> void;

    auto shutdown() -> void;

    [[nodiscard]] auto get_window() const -> window&;
    [[nodiscard]] auto get_vulkan_context() const -> vulkan_context&;
    [[nodiscard]] auto get_renderer() const -> renderer_type&;
    [[nodiscard]] auto get_camera() const -> camera&;
    [[nodiscard]] auto get_world() const -> world_type&;
    [[nodiscard]] auto get_catalog() const -> const voxel_catalog&;
    [[nodiscard]] auto get_debug_tool() const -> debug_window_type&;

    [[nodiscard]] auto get_stats() const -> const engine_stats&;

    [[nodiscard]] auto is_world_loading() const -> bool {
        return world_loading_;
    }

private:
    [[nodiscard]] auto loading_budget_ms_() -> float32;
    [[nodiscard]] auto near_meshes_pending_() -> bool;

    engine(ecs::world& world, std::unique_ptr<task_executor> executor, engine_config settings);
    auto initialize_(engine_config settings) -> void;
    [[nodiscard]] auto render_(app& application, float32 delta_time) -> bool;

    auto bench_tick_(app& application) -> void;
    auto trace_tick_() -> void;
    auto note_hitch_() const -> void;
    [[nodiscard]] auto sample_frame_() const -> frame_sample;
    auto write_bench_report_(const app& application) const -> void;

    auto update_stats() -> void;
    auto update_memory_stats_() -> void;
    [[nodiscard]] static auto calculate_ram_usage() -> uint64;
    [[nodiscard]] static auto calculate_commit_usage() -> uint64;
    [[nodiscard]] auto calculate_vram_usage() const -> uint64;
    auto measure_cpu_load_() -> void;
    auto pace_frame_() -> void;
    auto sleep_until_(std::chrono::steady_clock::time_point wake) -> void;

    std::unique_ptr<task_executor> owned_executor_;
    task_executor* executor_;
    ecs::world* world_;
    std::unique_ptr<window> window_;
    std::unique_ptr<vulkan_context> vulkan_context_;
    std::unique_ptr<renderer_type> renderer_;
    std::unique_ptr<camera> camera_;
    std::unique_ptr<debug_window_type> debug_tool_;

    bool running_   = true;
    bool started_   = false;
    bool shut_down_ = false;
    std::chrono::high_resolution_clock::time_point start_time_ =
        std::chrono::high_resolution_clock::now();
    std::chrono::high_resolution_clock::time_point last_frame_time_;

    mutable engine_stats stats_;
    std::chrono::high_resolution_clock::time_point frame_start_time_;
    std::chrono::high_resolution_clock::time_point last_memory_update_time_;
    std::array<uint64, 3> cpu_ticks_seen_{};
    uint32 cpu_readings_ = 0;
    std::chrono::high_resolution_clock::time_point frame_end_time_;
    std::chrono::steady_clock::time_point next_frame_at_;
    void* pace_timer_  = nullptr;
    uint32 display_hz_ = 0;

    bench_config bench_;
    std::unique_ptr<frame_recorder> recorder_;
    trace_sink trace_;
    std::vector<trace_extra> trace_extras_;
    bool trace_headed_        = false;
    float32 trace_last_ms_    = 0.0f;
    uint64 frame_index_       = 0;
    uint64 bench_start_frame_ = 0;

    float32 ready_ms_       = 0.0f;
    uint64 ready_frames_    = 0;
    bool ready_recorded_    = false;
    bool world_loading_     = true;
    float32 streaming_pace_ = 1.0F;
    std::optional<std::chrono::steady_clock::time_point> visible_since_;
    std::vector<entity> unmeshed_near_;

    static constexpr float32 memory_update_interval_sec_ = 1.0f;

    event_sub<window_resize_event> window_resize_sub_;
    event_sub<key_press_event> key_press_sub_;
};

}  // namespace vw::gfx
