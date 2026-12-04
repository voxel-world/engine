import std;

import vw.core;
import vw.gfx;
import vw.world;
import vw.testbed;

using namespace vw;

namespace {

auto joined(
    const std::vector<std::string_view>& names
) -> std::string {
    std::string all;
    for (const auto name : names) {
        if (!all.empty()) {
            all += ", ";
        }
        all += name;
    }
    return all;
}

auto bench_from(
    const testbed::arg_reader& args
) -> gfx::bench_config {
    gfx::bench_config bench;

    if (const auto pace = args.text("--present")) {
        const auto found = std::ranges::find(gfx::present_pace_names, *pace);
        if (found == gfx::present_pace_names.end()) {
            throw std::runtime_error(
                std::format(
                    "unknown present pace '{}'; known paces are: {}",
                    *pace,
                    joined({gfx::present_pace_names.begin(), gfx::present_pace_names.end()})
                )
            );
        }
        bench.present.pace =
            static_cast<gfx::present_pace>(found - gfx::present_pace_names.begin());
    }
    bench.present.capped_hz = args.real("--fps", bench.present.capped_hz);

    if (const auto path = args.text("--trace")) {
        bench.trace_path = std::string{*path};
    }

    if (!args.flag("--bench")) {
        return bench;
    }

    bench.measure_frames      = args.count("--bench-frames", 2000);
    bench.warmup_frames       = args.count("--bench-warmup", 200);
    bench.fixed_delta_seconds = 1.0f / 60.0f;

    if (const auto path = args.text("--bench-out")) {
        bench.report_path = std::string{*path};
    }
    if (const auto path = args.text("--bench-series")) {
        bench.series_path = std::string{*path};
    }
    if (const auto path = args.text("--bench-json")) {
        bench.json_path = std::string{*path};
    }

    return bench;
}

}  // namespace

auto main(
    int argc, char** argv
) -> int {
    const testbed::arg_reader args{argc, argv};

    const auto wanted_scene = args.text("--scene").value_or("terrain");

    const auto scene = testbed::find_scene(wanted_scene, args);
    if (!scene) {
        log::error(
            "unknown scene '{}'; known scenes are: {}", wanted_scene, joined(testbed::scene_names())
        );
        return 1;
    }

    const bool benching      = args.flag("--bench");
    const auto wanted_camera = args.text("--camera");

    if (benching && wanted_camera == "free") {
        log::error("--bench needs a camera on rails: a hand-flown path differs every run");
        return 1;
    }

    testbed::camera_factory camera;
    if (wanted_camera || !benching) {
        const auto name = wanted_camera.value_or("free");

        const auto found = testbed::find_camera(name);
        if (!found) {
            log::error(
                "unknown camera '{}'; known cameras are: {}", name, joined(testbed::camera_names())
            );
            return 1;
        }

        camera = *found;
    }

    try {
        log::add_file_sink("testbed.log");
        task_executor executor{static_cast<int32>(std::min(
            args.count("--workers", 0), static_cast<uint32>(std::numeric_limits<int32>::max())
        ))};
        const voxel_catalog catalog;
        ecs::world world{catalog};
        const testbed::window_size window = testbed::resolution_of(args);
        gfx::engine graphics{
            world,
            executor,
            {.width     = window.width,
             .height    = window.height,
             .title     = std::format("vw_testbed {}-{}", VW_APP_VERSION, VW_APP_BUILD_TYPE),
             .decorated = window.decorated,
             .bench     = bench_from(args),
             .msaa_samples =
                 args.count("--msaa", gfx::preset_of(testbed::quality_of(args)).msaa_samples)}
        };
        testbed::testbed_app application{graphics, executor, args, *scene, camera};
        while (const auto delta_time = graphics.begin_frame()) {
            const gfx::frame_update_stats updates{
                .world_ms = measure_ms([&] { world.update(*delta_time); }),
                .app_ms   = measure_ms([&] { application.update(*delta_time); })
            };
            graphics.render_frame(application, *delta_time, updates);
        }
    } catch (const std::exception& e) {
        log::error("Error: {}", e.what());
        return 1;
    }

    return 0;
}
