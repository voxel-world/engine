import std;

import vw.core;
import vw.gfx;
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
        auto engine = std::make_unique<vw::gfx::engine>(
            1280,
            720,
            std::format("vw_arena {}-{}", VW_APP_VERSION, VW_APP_BUILD_TYPE),
            bench_from({argv, static_cast<std::size_t>(argc)})
        );
        std::optional<std::filesystem::path> memory_report;
        constexpr std::string_view report_flag{"--model-memory-report="};
        for (const std::string_view arg :
             std::span{argv, static_cast<std::size_t>(argc)} | std::views::drop(1)) {
            if (arg.starts_with(report_flag)) {
                memory_report = std::filesystem::path{arg.substr(report_flag.size())};
            }
        }
        if (memory_report) {
            vw::arena::model_memory_probe_result result;
            engine->run<vw::arena::model_memory_probe_app>(*memory_report, result);
            return result.completed && result.success ? 0 : 1;
        }
        engine->run<vw::arena::arena_app>();
    } catch (const std::exception& e) {
        vw::log::error("Error: {}", e.what());
        return 1;
    }

    return 0;
}
