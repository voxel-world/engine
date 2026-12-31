import std;

import vw.core;
import vw.gfx;
import vw.world;
import vw.game.worldgen;
import vw.game.world_options;
import vw.arena;

namespace {

constexpr std::string_view trace_flag{"--trace="};
constexpr std::string_view vsync_flag{"--vsync"};
constexpr std::string_view bench_frames_flag{"--bench-frames="};
constexpr std::string_view bench_warmup_flag{"--bench-warmup="};
constexpr std::string_view bench_json_flag{"--bench-json="};
constexpr std::string_view resolution_flag{"--resolution="};

auto count_of(
    std::string_view text
) -> std::optional<vw::uint32> {
    vw::uint32 parsed = 0;
    const auto done   = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (done.ec != std::errc{} || done.ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return parsed;
}

auto bench_from(
    std::span<char*> args
) -> std::expected<vw::gfx::bench_config, std::string> {
    vw::gfx::bench_config bench;
    for (const std::string_view arg : args | std::views::drop(1)) {
        if (arg.starts_with(trace_flag)) {
            bench.trace_path = std::string{arg.substr(trace_flag.size())};
        }
        if (arg == vsync_flag) {
            bench.present.pace = vw::gfx::present_pace::display;
        }
        if (arg.starts_with(bench_json_flag)) {
            bench.json_path = std::string{arg.substr(bench_json_flag.size())};
        }
        for (const auto& [flag, target] :
             {std::pair{bench_frames_flag, &bench.measure_frames},
              std::pair{bench_warmup_flag, &bench.warmup_frames}}) {
            if (!arg.starts_with(flag)) {
                continue;
            }
            const auto count = count_of(arg.substr(flag.size()));
            if (!count) {
                return std::unexpected(std::format("'{}' is not a frame count", arg));
            }
            *target = *count;
        }
    }
    if (bench.enabled()) {
        bench.fixed_delta_seconds = 1.0F / 60.0F;
    }
    return bench;
}

struct window_extent {
    vw::int32 width  = 1280;
    vw::int32 height = 720;
    bool decorated   = true;
};

auto extent_from(
    std::span<char*> args
) -> std::expected<window_extent, std::string> {
    for (const std::string_view arg : args | std::views::drop(1)) {
        if (!arg.starts_with(resolution_flag)) {
            continue;
        }
        const std::string_view wanted = arg.substr(resolution_flag.size());
        const auto split              = wanted.find('x');
        const auto wide               = count_of(wanted.substr(0, split));
        const auto high =
            split == std::string_view::npos ? std::nullopt : count_of(wanted.substr(split + 1));
        if (!wide || !high || *wide == 0 || *high == 0) {
            return std::unexpected(std::format("resolution '{}' is not WIDTHxHEIGHT", wanted));
        }
        return window_extent{
            .width     = static_cast<vw::int32>(*wide),
            .height    = static_cast<vw::int32>(*high),
            .decorated = false,
        };
    }
    return window_extent{};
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
    std::span<char*> args, bool prototype
) -> std::expected<std::optional<vw::arena::arena_shot>, std::string> {
    const auto path = value_of(args, shot_flag);
    if (!path) {
        return std::nullopt;
    }

    const std::string_view wanted =
        value_of(args, pose_flag).value_or(prototype ? "entrance" : "clearing");
    const auto pose = vw::arena::find_shot_pose(wanted);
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
        const auto options = vw::game::world_options_from(arguments.subspan(1));
        if (!options) {
            vw::log::error("{}", options.error());
            return 1;
        }
        const bool check_dungeon =
            std::ranges::contains(arguments, std::string_view{"--check-dungeon"});
        if (check_dungeon && !options->settings.prototype) {
            vw::log::error("--check-dungeon requires --prototype");
            return 1;
        }
        if (options->settings.prototype && value_of(arguments, "--model-memory-report=")) {
            vw::log::error("--model-memory-report requires the training ground");
            return 1;
        }
        const auto shot = shot_from(arguments, options->settings.prototype);
        if (!shot) {
            vw::log::error("{}", shot.error());
            return 1;
        }
        const auto bench = bench_from(arguments);
        if (!bench) {
            vw::log::error("{}", bench.error());
            return 1;
        }
        const auto extent = extent_from(arguments);
        if (!extent) {
            vw::log::error("{}", extent.error());
            return 1;
        }
        vw::task_executor executor;
        const vw::voxel_catalog catalog;
        vw::ecs::world world{catalog};
        vw::gfx::engine graphics{
            world,
            executor,
            {.width     = extent->width,
             .height    = extent->height,
             .title     = std::format("vw_arena {}-{}", VW_APP_VERSION, VW_APP_BUILD_TYPE),
             .decorated = extent->decorated,
             .bench     = *bench}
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
        bool dungeon_passed = false;
        std::unique_ptr<vw::gfx::app> application;
        if (memory_report) {
            application = std::make_unique<vw::arena::model_memory_probe_app>(
                graphics, executor, *memory_report, result
            );
        } else {
            application = std::make_unique<vw::arena::arena_app>(
                graphics, executor, *shot, *options, check_dungeon ? &dungeon_passed : nullptr
            );
        }
        const auto dungeon_deadline = std::chrono::steady_clock::now() + std::chrono::seconds{120};
        while (const auto delta_time = graphics.begin_frame()) {
            const vw::gfx::frame_update_stats updates{
                .world_ms = vw::measure_ms([&] { world.update(*delta_time); }),
                .app_ms   = vw::measure_ms([&] { application->update(*delta_time); })
            };
            graphics.render_frame(*application, *delta_time, updates);
            if (check_dungeon && !dungeon_passed &&
                std::chrono::steady_clock::now() >= dungeon_deadline) {
                vw::log::error("dungeon check timed out after 120 seconds");
                return 1;
            }
        }
        if (memory_report) {
            return result.completed && result.success ? 0 : 1;
        }
        if (check_dungeon && !dungeon_passed) {
            return 1;
        }
    } catch (const std::exception& e) {
        vw::log::error("Error: {}", e.what());
        return 1;
    }

    return 0;
}
