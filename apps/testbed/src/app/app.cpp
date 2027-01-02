module vw.testbed;

import std;
import vw.core;
import vw.gfx.window;
import vw.world;
import vw.game.worldgen;
import vw.game.world_options;
import vw.gfx;

namespace vw::testbed {

testbed_app::testbed_app(
    gfx::engine& eng,
    task_executor& executor,
    const arg_reader& args,
    const scene_factory& make_scene,
    const camera_factory& make_camera,
    game::world_options options,
    game::terrain_params params
)
    : app{eng}
    , executor_{&executor}
    , options_{std::move(options)}
    , sun_in_bench_{args.flag("--sun")}
    , quality_{quality_of(args)}
    , view_distance_{args.count(
          "--view-distance", gfx::preset_of(quality_).view_distance_columns()
      )}
    , lod_distance_{args.real("--lod-distance", gfx::lod_base_chunks_behind_fog(view_distance_))}
    , lod_level_{args.text("--lod-level") ? args.integer("--lod-level", 0) : -1}
    , benching_{args.flag("--bench")}
    , fly_speed_{args.real("--fly-speed", 10000.0f)}
    , fly_sweep_{std::max(args.real("--fly-sweep", 0.0f), 0.0f)}
    , ring_radius_chunks_{args.real("--ring-radius", 4.0f)}
    , ring_voxels_per_frame_{args.real("--ring-speed", 2.0f)}
    , quit_after_seconds_{args.real("--quit-after", 0.0f)}
    , dig_every_seconds_{args.real("--dig-every", 0.0f)}
    , checkpoint_seconds_{args.real(
          "--checkpoint-seconds", ecs::checkpoint_writer::default_interval_seconds
      )}
    , pipeline_{args.flag("--pipeline-stats") || args.text("--occlusion") == "check"}
    , streaming_{args.flag("--streaming-stats")} {
    if (const auto shot = args.text("--shot")) {
        shot_path_  = std::filesystem::path{*shot};
        shot_frame_ = std::max(args.integer("--shot-frame", 0), 0);
        shot_count_ = std::max(args.integer("--shot-count", 1), 1);
    }
    if (args.text("--ground")) {
        ground_ = args.integer("--ground", 0);
    }
    if (args.text("--pitch")) {
        pitch_ = args.real("--pitch", 0.0f);
    }
    if (args.text("--yaw")) {
        yaw_ = args.real("--yaw", 0.0f);
    }
    lift_                  = args.real("--lift", 0.0f);
    aside_                 = {args.real("--aside-x", 0.0f), args.real("--aside-z", 0.0f)};
    landmarks_             = args.flag("--landmarks");
    shells_                = gfx::preset_of(quality_).shells;
    shells_.visible.radius = static_cast<int32>(view_distance_);

    auto& renderer = get_engine().get_renderer();

    renderer.set_chunk_cull_enabled(args.flag("--chunk-cull"));
    renderer.get_grass_settings().enabled        = !args.flag("--no-grass");
    renderer.get_grass_settings().radius_columns = gfx::preset_of(quality_).grass_radius_columns;
    renderer.get_bloom_settings().enabled =
        gfx::preset_of(quality_).bloom && !args.flag("--no-bloom");
    renderer.set_frame_probe_enabled(args.flag("--pipeline-stats"));
    renderer.set_render_scale(gfx::preset_of(quality_).render_scale);
    renderer.get_ray_settings().shadow_distance =
        args.real("--shadow-distance", gfx::preset_of(quality_).shadow_distance);

    if (const auto occlusion = args.text("--occlusion")) {
        constexpr std::array<std::string_view, 3> known{"off", "on", "check"};
        const auto named = std::ranges::find(known, *occlusion);
        if (named == known.end()) {
            throw std::runtime_error(
                std::format(
                    "unknown value '{}' of --occlusion; known ones are: off, on, check", *occlusion
                )
            );
        }
        renderer.get_occlusion_settings().mode =
            static_cast<gfx::occlusion_mode>(named - known.begin());
    }
    renderer.get_occlusion_settings().thickness_voxels = static_cast<int32>(args.count(
        "--occluder-thickness",
        static_cast<uint32>(renderer.get_occlusion_settings().thickness_voxels)
    ));
    renderer.get_occlusion_settings().most_steps       = static_cast<int32>(args.count(
        "--occluder-steps", static_cast<uint32>(renderer.get_occlusion_settings().most_steps)
    ));

    const std::string_view skipped = args.text("--skip").value_or(std::string_view{});
    const bool flat                = args.flag("--flat");
    const auto skips               = [&](std::string_view part) -> bool {
        return flat || std::ranges::any_of(skipped | std::views::split(','), [&](auto&& named) {
                   return std::string_view{named} == part;
               });
    };
    for (const auto named : skipped | std::views::split(',')) {
        constexpr std::array<std::string_view, 4> known{"corners", "sky", "lights", "fog"};
        if (!std::string_view{named}.empty() &&
            !std::ranges::contains(known, std::string_view{named})) {
            throw std::runtime_error(
                std::format(
                    "unknown part '{}' in --skip; known ones are: corners, sky, lights, fog",
                    std::string_view{named}
                )
            );
        }
    }
    skips_fog_    = skips("fog");
    shows_lights_ = args.flag("--show-lights");

    auto& parts        = renderer.get_shading_parts();
    parts.corners      = !skips("corners");
    parts.sky_light    = !skips("sky");
    parts.point_lights = !skips("lights");

    if (const auto taa = args.text("--taa")) {
        if (*taa != "on" && *taa != "off") {
            throw std::runtime_error(std::format("--taa takes on or off, not '{}'", *taa));
        }
        renderer.get_taa_settings().enabled = *taa == "on";
    }
    if (args.text("--render-scale")) {
        const float32 scale = args.real("--render-scale", 1.0F);
        if (scale < gfx::least_render_scale || scale > 1.0F) {
            throw std::runtime_error(
                std::format("--render-scale takes {} to 1, not {}", gfx::least_render_scale, scale)
            );
        }
        renderer.set_render_scale(scale);
    }

    if (const auto rays = args.text("--rays")) {
        if (*rays != "on" && *rays != "off" && *rays != "sun") {
            throw std::runtime_error(std::format("--rays takes on, off or sun, not '{}'", *rays));
        }
        renderer.get_ray_settings().sun_shadows = *rays != "off";
    }
    if (args.text("--sun-reach")) {
        renderer.get_ray_settings().sun_reach = args.real("--sun-reach", 384.0F);
    }

    auto& surface = renderer.get_surface_light_settings();
    if (args.text("--surface-bounce")) {
        surface.bounce = args.real("--surface-bounce", 1.0F);
    }
    if (args.text("--surface-fill")) {
        surface.fill = args.real("--surface-fill", 0.35F);
    }
    if (args.text("--surface-world-fill")) {
        surface.world_fill = args.real("--surface-world-fill", 0.35F);
    }
    if (args.text("--surface-field-shadow")) {
        surface.field_shadow = args.real("--surface-field-shadow", 0.3F);
    }
    if (args.text("--surface-exact-reach")) {
        surface.exact_reach = args.real("--surface-exact-reach", 150.0F);
    }
    if (args.text("--surface-memory")) {
        surface.memory = args.real("--surface-memory", 12.0F);
    }

    if (args.text("--light-merge")) {
        renderer.get_point_light_settings().merge_voxels = args.real("--light-merge", 1.0F);
    }
    if (args.text("--light-capacity")) {
        renderer.get_point_light_settings().capacity =
            gfx::point_light_capacity_of(args.count("--light-capacity", gfx::point_light_capacity));
    }

    if (const auto wanted = args.text("--debug-view")) {
        const auto found = std::ranges::find(gfx::debug_view_names, *wanted);
        if (found == gfx::debug_view_names.end()) {
            throw std::runtime_error(std::format("unknown debug view '{}'", *wanted));
        }
        renderer.set_debug_view(
            static_cast<gfx::debug_view>(found - gfx::debug_view_names.begin())
        );
    }

    const auto palette_path = std::filesystem::path{VW_TESTBED_ASSET_ROOT} / "data" / "sky.json";
    if (auto loaded = day_night_.load_palette(palette_path); !loaded) {
        throw std::runtime_error(loaded.error());
    }
    if (args.text("--time")) {
        day_night_.set_time_of_day(args.real("--time", 0.5f));
        day_night_.set_running(false);
    } else if (benching_ && !sun_in_bench_) {
        day_night_.pin_sun(90.0F, 0.0F);
    }

    if (args.text("--wind-speed")) {
        renderer.get_wind_settings().speed = args.real("--wind-speed", 1.0F);
    }

    if (args.text("--sun-elevation")) {
        day_night_.pin_sun(args.real("--sun-elevation", 90.0F), args.real("--sun-azimuth", 0.0F));
    }

    auto& window = get_engine().get_window();
    auto& camera = get_engine().get_camera();

    camera_controller_ = std::make_unique<gfx::free_camera_controller>(0.1f, 60.0f);
    camera_controller_->setup(window, camera);

    window.sub<plat::key_press_event>([this](const plat::key_press_event& event) -> bool {
        if (event.key == plat::keyboard::keys::F12 && event.with(plat::keyboard::mods::CTRL) &&
            get_engine().get_debug_tool().is_visible()) {
            set_capture_(false);
        }
        handle_key_press(event.key);
        return true;
    });

    window.sub<plat::window_close_event>([this](plat::window_close_event&) -> bool {
        get_engine().shutdown();
        return true;
    });

    window.sub<plat::mouse_press_event>([this](const plat::mouse_press_event& event) -> bool {
        handle_mouse_press_(event.button);
        return true;
    });

    window.sub<plat::mouse_scroll_event>([this](const plat::mouse_scroll_event& event) -> bool {
        if (camera_controller_->is_mouse_captured()) {
            selection_.scroll(event.offset_y);
        }
        return true;
    });

    window.sub<plat::window_focus_event>([this](const plat::window_focus_event& event) -> bool {
        if (!event.focused) {
            set_capture_(false);
        }
        return false;
    });

    day_night_.apply(renderer);

    if (const auto dir = args.text("--world")) {
        world_dir_ = std::filesystem::path{*dir};
    }
    no_generator_ = args.flag("--no-generator");
    setup_world_grid(std::move(params));

    renderer.get_fog_settings().enabled = !skips_fog_;
    apply_view_reach_();

    if (const float32 view_height = args.real("--orthographic", 0.0f); view_height > 0.0f) {
        camera.set_orthographic(view_height);
    }

    camera.set_rotation(0.0f, 0.0f);

    scene_        = make_scene(*this);
    rig_          = make_camera ? make_camera(*this) : scene_camera_();
    interactive_  = !benching_ && !shot_path_ && rig_->name() == "free";
    scene_window_ = scene_->name() == "terrain-lab" || scene_->name() == "lod-probe" ||
        (scene_->name() == "falling-cells" && args.text("--shape").value_or("layer") != "layer" &&
         rig_->name() == "parked" && !benching_);
    register_debug_panels_();
    get_engine().get_debug_tool().set_visible(true);
    set_capture_(interactive_ && !scene_window_);
    if (rig_->name() == "fly") {
        streaming_.set_wanted(true);
    }
}

auto testbed_app::scene_camera_() -> std::unique_ptr<camera_rig> {
    const auto wanted = scene_->default_camera().rig;

    const auto factory = find_camera(wanted);
    if (!factory) {
        throw std::runtime_error(
            std::format("scene '{}' asks for unknown camera '{}'", scene_->name(), wanted)
        );
    }

    return (*factory)(*this);
}

testbed_app::~testbed_app() {
    set_torch_(false);

    if (viewer_.is_valid()) {
        get_engine().get_world().destroy(viewer_);
    }
}

auto testbed_app::world() const -> ecs::world& {
    return get_engine().get_world();
}

auto testbed_app::renderer() const -> gfx::renderer& {
    return get_engine().get_renderer();
}

auto testbed_app::camera() const -> gfx::camera& {
    return get_engine().get_camera();
}

auto testbed_app::is_bench_ready() const -> bool {
    if (bench_ready_) {
        return true;
    }
    if (!camera_placed_) {
        return false;
    }

    bench_ready_ = streaming_settled() && (scene_ == nullptr || scene_->is_ready());
    return bench_ready_;
}

auto testbed_app::update(
    float32 delta_time
) -> void {
    scene_->update(delta_time);
}

auto testbed_app::render(
    float32 delta_time
) -> void {
    run_seconds_ += delta_time;
    if (quit_after_seconds_ > 0.0f && run_seconds_ >= quit_after_seconds_) {
        get_engine().shutdown();
        return;
    }

    if (camera_placed_ || !rig_->needs_ground()) {
        rig_->drive(aimed_(scene_->default_camera()), delta_time);
    }

    try_place_camera();

    if (!world_ready_ && camera_placed_ && streaming_settled()) {
        world_ready_ = true;
        scene_->on_world_ready();
    }

    if (world_ready_ && dig_every_seconds_ > 0.0f) {
        since_dig_ += delta_time;
        if (since_dig_ >= dig_every_seconds_) {
            since_dig_ = 0.0f;
            dig_pit_();
        }
    }

    scene_->tick(delta_time);
    if (streaming_.wanted()) {
        streaming_.observe(
            renderer(), world(), camera(), reference_terrain_->relief(), view_distance_
        );
    }
    tick_day_night_(delta_time);

    const auto cam_pos = get_engine().get_camera().get_position();

    auto& world_ref = get_engine().get_world();
    world_ref.edit<ecs::transform_component>(viewer_).set_position(
        viewer_anchor_.center.value_or(cam_pos)
    );

    tick_torch_(cam_pos);

    auto& renderer_ref = get_engine().get_renderer();
    renderer_ref.draw_line(vec3f{0, 0, 0}, vec3f{100, 0, 0}, colors::red_8);
    renderer_ref.draw_line(vec3f{0, 0, 0}, vec3f{0, 100, 0}, colors::green_8);
    renderer_ref.draw_line(vec3f{0, 0, 0}, vec3f{0, 0, 100}, colors::blue_8);

    edit_refused_seconds_ = std::max(0.0F, edit_refused_seconds_ - delta_time);
    update_hovered_();
    draw_hover_();
    mark_lights_();

    render_ui();
    tick_shot_();
}

auto testbed_app::aimed_(
    camera_hint hint
) const -> camera_hint {
    hint.pitch = pitch_.value_or(hint.pitch);
    hint.yaw   = yaw_.value_or(hint.yaw);
    hint.offset.y += lift_;
    hint.offset.x += aside_.x;
    hint.offset.z += aside_.y;
    return hint;
}

auto testbed_app::tick_shot_() -> void {
    constexpr int32 settle_frames = 90;
    constexpr log::log_category lc{"testbed"};

    if (!shot_path_ || !world_ready_) {
        return;
    }
    if (shot_frame_ > 0) {
        if (!is_bench_ready() || ++shot_frames_ < shot_frame_) {
            return;
        }
    } else if (++shot_frames_ < settle_frames) {
        return;
    }

    auto& renderer = get_engine().get_renderer();
    if (!shot_requested_ && shot_frame_ == 0 &&
        !get_engine().get_world().system<ecs::world_grid_system>().light_settled()) {
        return;
    }
    if (!shot_requested_) {
        shot_requested_ = renderer.request_capture({.with_overlays = shows_lights_});
        if (shot_requested_) {
            shot_requested_frame_ = shot_frames_;
        }
        return;
    }

    const auto frame = renderer.take_capture();
    if (!frame) {
        return;
    }

    std::filesystem::path target = *shot_path_;
    if (shot_count_ > 1) {
        target.replace_filename(
            std::format(
                "{}_{:04}{}",
                shot_path_->stem().string(),
                shot_requested_frame_,
                shot_path_->extension().string()
            )
        );
    }
    if (const auto encoded = gfx::encode_png(*frame)) {
        if (const auto saved = fs::write_bytes(target, *encoded); saved) {
            log::info(lc, "frame written to {}", target.string());
        } else {
            log::error(lc, "cannot write frame: {}", saved.error().describe());
        }
    } else {
        log::warn(lc, "the frame could not be encoded");
    }
    if (shot_frame_ > 0 && ++shots_taken_ < shot_count_) {
        shot_requested_ = false;
        return;
    }
    shot_path_.reset();
    if (shot_frame_ == 0) {
        get_engine().shutdown();
    }
}

auto testbed_app::on_bench_sample() -> void {
    scene_->on_bench_sample();
    pipeline_.collect(renderer());
    if (streaming_.wanted()) {
        streaming_.record(renderer(), camera(), world_waiting());
    }
}

auto testbed_app::collect_report(
    gfx::report& out
) const -> void {
    out.section("stand")
        .value("scene", scene_->name())
        .value("camera", rig_->name())
        .value("quality", gfx::name_of(quality_))
        .value("view_distance", static_cast<uint64>(view_distance_))
        .value("near_radius", static_cast<int64>(shells_.near.radius))
        .value("visible_half_height", static_cast<int64>(shells_.visible.half_height))
        .value("far_tiles", static_cast<int64>(shells_.far_tiles))
        .value("lod_distance", lod_distance_)
        .value("shadow_distance", get_engine().get_renderer().get_ray_settings().shadow_distance);
    if (const auto* saver = world().system<ecs::world_grid_system>().saver()) {
        const auto saved = saver->stats();
        out.section("world writes")
            .value("checkpoints", saved.checkpoints)
            .value("chunks_tracked", static_cast<uint64>(saved.tracked))
            .value("chunks_saved", saved.chunks_saved)
            .value("tiles_written", saved.tiles_written)
            .value("failures", saved.failures)
            .value("longest_frame_ms", static_cast<float64>(saved.max_frame_ms))
            .value("longest_write_ms", static_cast<float64>(saved.max_write_ms));
    }
    const auto& camera  = get_engine().get_camera();
    const auto position = camera.get_position();
    const auto hint     = aimed_(scene_->default_camera());
    auto& framing       = out.section("camera pose");
    framing.value("x", static_cast<float64>(position.x))
        .value("y", static_cast<float64>(position.y))
        .value("z", static_cast<float64>(position.z))
        .value("pitch", static_cast<float64>(camera.get_pitch()))
        .value("yaw", static_cast<float64>(camera.get_yaw()))
        .value("far", static_cast<float64>(camera.get_far()))
        .value("shot_frame_requested", static_cast<int64>(shot_frame_))
        .value("shot_frame_queued", static_cast<int64>(shot_requested_frame_))
        .value("shot_frame_basis", std::string_view{"scene_ready_frames_after_scene_tick"});
    if (hint.target) {
        framing.value("target_x", static_cast<float64>(hint.target->x))
            .value("target_y", static_cast<float64>(hint.target->y))
            .value("target_z", static_cast<float64>(hint.target->z));
        if (hint.half_extents) {
            const auto half       = *hint.half_extents;
            const vec3f center    = *hint.target;
            uint32 corners_inside = 0;
            for (const float32 x : {-1.0F, 1.0F}) {
                for (const float32 y : {-1.0F, 1.0F}) {
                    for (const float32 z : {-1.0F, 1.0F}) {
                        corners_inside +=
                            camera.get_frustum().intersects(
                                center + vec3f{half.x * x, half.y * y, half.z * z}
                            ) ?
                            1U :
                            0U;
                    }
                }
            }
            framing.value("half_x", static_cast<float64>(half.x))
                .value("half_y", static_cast<float64>(half.y))
                .value("half_z", static_cast<float64>(half.z))
                .value("bounds_corners_inside_frustum", static_cast<uint64>(corners_inside));
        }
    }

    scene_->collect_report(out);
    pipeline_.collect_report(out);
    streaming_.collect_report(out);

    const auto& parts = get_engine().get_renderer().get_shading_parts();
    out.section("shading parts")
        .value("corners", parts.corners)
        .value("sky_light", parts.sky_light)
        .value("point_lights", parts.point_lights)
        .value("fog", !skips_fog_);
}

}  // namespace vw::testbed
