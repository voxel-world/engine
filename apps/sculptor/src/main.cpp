#include <sculptor_version.h>

import std;

import vw.core;
import vw.gfx;
import vw.world;
import vw.sculptor;

auto main(
    int argc, char** argv
) -> int {
    const std::vector<std::string_view> arguments(argv + std::min(argc, 1), argv + argc);

    const auto options = vw::sculptor::parse_launch_options(arguments);
    if (!options) {
        std::println(std::cerr, "{}\n{}", options.error(), vw::sculptor::launch_usage());
        return 2;
    }
    if (options->show_usage) {
        std::println("{}", vw::sculptor::launch_usage());
        return 0;
    }

    try {
        const auto title =
            std::format("Sculptor {}-{}", vw::sculptor::version_string, VW_APP_BUILD_TYPE);
        vw::task_executor executor;
        const vw::voxel_catalog catalog;
        vw::ecs::world world{catalog};
        vw::gfx::engine graphics{world, executor, {.width = 1800, .height = 1200, .title = title}};
        vw::sculptor::app application{graphics, *options};
        while (const auto delta_time = graphics.begin_frame()) {
            const vw::gfx::frame_update_stats updates{
                .world_ms = vw::measure_ms([&] { world.update(*delta_time); }),
                .app_ms   = vw::measure_ms([&] { application.update(*delta_time); })
            };
            graphics.render_frame(application, *delta_time, updates);
        }
    } catch (const std::exception& e) {
        vw::log::error("Ошибка выполнения: {}", e.what());
    }
    return 0;
}
