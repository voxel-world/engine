import std;

import vw.core;
import vw.gfx;
import vw.world;
import vw.arena;

namespace {

constexpr std::string_view trace_flag{"--trace="};
constexpr std::string_view vsync_flag{"--vsync"};

auto bench_from(
    std::span<char*> args
) -> vw::gfx::bench_config {
    vw::gfx::bench_config bench;
    for (const std::string_view arg : args | std::views::drop(1)) {
        if (arg.starts_with(trace_flag)) {
            bench.trace_path = std::string{arg.substr(trace_flag.size())};
        }
        if (arg == vsync_flag) {
            bench.present.pace = vw::gfx::present_pace::display;
        }
    }
    return bench;
}

}  // namespace

auto main(
    int argc, char** argv
) -> int {
    try {
        vw::log::add_file_sink("arena.log");
        vw::task_executor executor;
        const vw::voxel_catalog catalog;
        vw::ecs::world world{catalog};
        vw::gfx::engine graphics{
            world,
            executor,
            {.width  = 1280,
             .height = 720,
             .title  = std::format("vw_arena {}-{}", VW_APP_VERSION, VW_APP_BUILD_TYPE),
             .bench  = bench_from({argv, static_cast<std::size_t>(argc)})}
        };
        std::optional<std::filesystem::path> memory_report;
        constexpr std::string_view report_flag{"--model-memory-report="};
        for (const std::string_view arg :
             std::span{argv, static_cast<std::size_t>(argc)} | std::views::drop(1)) {
            if (arg.starts_with(report_flag)) {
                memory_report = std::filesystem::path{arg.substr(report_flag.size())};
            }
        }
        vw::arena::model_memory_probe_result result;
        std::unique_ptr<vw::gfx::app> application;
        if (memory_report) {
            application = std::make_unique<vw::arena::model_memory_probe_app>(
                graphics, executor, *memory_report, result
            );
        } else {
            application = std::make_unique<vw::arena::arena_app>(graphics, executor);
        }
        while (const auto delta_time = graphics.begin_frame()) {
            const vw::gfx::frame_update_stats updates{
                .world_ms = vw::measure_ms([&] { world.update(*delta_time); }),
                .app_ms   = vw::measure_ms([&] { application->update(*delta_time); })
            };
            graphics.render_frame(*application, *delta_time, updates);
        }
        if (memory_report) {
            return result.completed && result.success ? 0 : 1;
        }
    } catch (const std::exception& e) {
        vw::log::error("Error: {}", e.what());
        return 1;
    }

    return 0;
}
