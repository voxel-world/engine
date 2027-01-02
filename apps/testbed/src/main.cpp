import std;

import vw.core;
import vw.gfx;
import vw.world;
import vw.game.worldgen;
import vw.game.world_options;
import vw.testbed;
import vw.testbed.creative;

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
    if (wanted_scene == "falling-cells" && (args.text("--world") || args.flag("--no-generator"))) {
        log::error("falling-cells requires a fresh in-memory world with generation enabled");
        return 1;
    }
    if (wanted_scene == "falling-cells") {
        const auto shape = args.text("--shape").value_or("layer");
        if (args.flag("--shape") || (shape != "layer" && shape != "mountain" && shape != "arch")) {
            log::error("falling-cells supports --shape=layer, --shape=mountain or --shape=arch");
            return 1;
        }
        if (shape != "layer" && (args.text("--cells") || args.flag("--large"))) {
            log::error("--cells and --large apply only to --shape=layer");
            return 1;
        }
    }
    if (wanted_scene == "falling-cells" && args.text("--cells")) {
        const auto count = args.count("--cells", 0);
        if (!testbed::falling_layer_size(count) || (args.flag("--large") && count != 10000)) {
            log::error(
                "falling-cells supports --cells=1000, 10000 (--large), 25000, 50000 or 100000"
            );
            return 1;
        }
    }
    const bool probe = args.flag("--map-probe");
    const bool lab   = wanted_scene == "terrain-lab";
    game::world_options defaults;
    if (!lab) {
        defaults.settings.region_radius.reset();
    }
    if (lab || args.flag("--prototype")) {
        defaults.file = std::filesystem::path{VW_TESTBED_ASSET_ROOT} / "data" / "world_gen.json";
    }
    auto options = game::world_options_from(
        std::span{argv, static_cast<std::size_t>(argc)}.subspan(1), std::move(defaults)
    );
    if (!options) {
        log::error("{}", options.error());
        return 1;
    }
    if (args.flag("--islands") && !args.text("--region-radius")) {
        options->settings.region_radius = 0;
    }
    if ((probe || options->settings.prototype) &&
        (args.text("--world") || args.flag("--no-generator"))) {
        log::error(
            "--prototype and --map-probe require a fresh in-memory world with generation enabled"
        );
        return 1;
    }

    if (args.text("--world") &&
        (args.text("--seed") || args.text("--region-radius") || args.text("--settings"))) {
        log::error("Generator overrides require an in-memory world. Omit --world.");
        return 1;
    }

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
        auto params = options->base();
        if (!options->file.empty()) {
            auto loaded = game::load_terrain_settings(options->file, catalog, std::move(params));
            if (!loaded) {
                log::error("{}", loaded.error());
                return 1;
            }
            params = std::move(*loaded);
        }
        ecs::world world{catalog};
        const testbed::window_size window = testbed::resolution_of(args);
        gfx::engine graphics{
            world,
            executor,
            {.width     = window.width,
             .height    = window.height,
             .title     = std::format("vw_testbed {}-{}", VW_APP_VERSION, VW_APP_BUILD_TYPE),
             .decorated = window.decorated,
             .bench     = bench_from(args)}
        };
        testbed::testbed_app application{
            graphics, executor, args, *scene, camera, std::move(*options), std::move(params)
        };
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{120};
        while (const auto delta_time = graphics.begin_frame()) {
            const gfx::frame_update_stats updates{
                .world_ms = measure_ms([&] { world.update(*delta_time); }),
                .app_ms   = measure_ms([&] { application.update(*delta_time); })
            };
            graphics.render_frame(application, *delta_time, updates);
            if (probe) {
                const auto done = application.probe_map();
                if (!done) {
                    log::error("{}", done.error());
                    return 1;
                }
                if (*done) {
                    return 0;
                }
                if (std::chrono::steady_clock::now() >= deadline) {
                    log::error("map-probe timed out waiting for the four central tiles");
                    return 1;
                }
            }
        }
        if (probe) {
            log::error("testbed stopped before map-probe finished");
            return 1;
        }
    } catch (const std::exception& e) {
        log::error("Error: {}", e.what());
        return 1;
    }

    return 0;
}
