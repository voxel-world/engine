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

constexpr std::string_view shot_flag{"--shot="};
constexpr std::string_view pose_flag{"--pose="};
constexpr std::string_view time_flag{"--time="};
constexpr std::string_view settle_flag{"--shot-settle="};

auto value_of(
    std::span<char*> args, std::string_view flag
) -> std::optional<std::string_view> {
    for (const std::string_view arg : args | std::views::drop(1)) {
        if (arg.starts_with(flag)) {
            return arg.substr(flag.size());
        }
    }
    return std::nullopt;
}

auto shot_from(
    std::span<char*> args
) -> std::expected<std::optional<vw::arena::arena_shot>, std::string> {
    const auto path = value_of(args, shot_flag);
    if (!path) {
        return std::nullopt;
    }

    const std::string_view wanted = value_of(args, pose_flag).value_or("clearing");
    const auto pose               = vw::arena::find_shot_pose(wanted);
    if (!pose) {
        std::string known;
        for (const std::string_view name : vw::arena::shot_pose_names()) {
            known += std::format("{} ", name);
        }
        return std::unexpected(
            std::format(
                "unknown pose '{}'; known poses are {}or x,z,height,pitch,yaw[,time] in voxels",
                wanted,
                known
            )
        );
    }

    vw::arena::arena_shot shot{.path = std::filesystem::path{*path}, .pose = *pose};

    if (const auto time = value_of(args, time_flag)) {
        vw::float32 parsed = 0.0F;
        const auto done    = std::from_chars(time->data(), time->data() + time->size(), parsed);
        if (done.ec != std::errc{} || done.ptr != time->data() + time->size()) {
            return std::unexpected(std::format("time '{}' is not a number", *time));
        }
        shot.pose.time_of_day = parsed;
    }
    if (const auto settle = value_of(args, settle_flag)) {
        vw::int32 parsed = 0;
        const auto done  = std::from_chars(settle->data(), settle->data() + settle->size(), parsed);
        if (done.ec != std::errc{} || done.ptr != settle->data() + settle->size() || parsed < 1) {
            return std::unexpected(std::format("settle '{}' is not a positive count", *settle));
        }
        shot.settle_frames = parsed;
    }
    return shot;
}

}  // namespace

auto main(
    int argc, char** argv
) -> int {
    try {
        vw::log::add_file_sink("arena.log");
        const std::span<char*> arguments{argv, static_cast<std::size_t>(argc)};
        const auto shot = shot_from(arguments);
        if (!shot) {
            vw::log::error("{}", shot.error());
            return 1;
        }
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
            application = std::make_unique<vw::arena::arena_app>(graphics, executor, *shot);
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
