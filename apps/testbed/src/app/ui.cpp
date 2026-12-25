module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.gfx.window;
import vw.world;
import vw.gfx;

namespace vw::testbed {

// см. docs/architecture/world.md#резидентность
auto testbed_app::loading_overlay_() -> void {
    const auto& status = get_engine().get_world().system<ecs::world_grid_system>().status();
    if (!status.has_viewers || !world_waiting()) {
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(
            viewport->WorkPos.x + (viewport->WorkSize.x * 0.5f),
            viewport->WorkPos.y + (viewport->WorkSize.y * 0.5f)
        ),
        ImGuiCond_Always,
        ImVec2(0.5f, 0.5f)
    );
    ImGui::SetNextWindowBgAlpha(0.7f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    ImGui::Begin("loading", nullptr, flags);
    ImGui::TextUnformatted("Loading the world around you");
    ImGui::ProgressBar(status.progress(), ImVec2(240.0f, 0.0f));
    ImGui::Text(
        "%u of %u chunks, %u tiles pending",
        status.near_total - status.near_missing,
        status.near_total,
        status.tiles_pending
    );
    ImGui::End();
}

auto testbed_app::quality_ui_() -> void {
    if (!ImGui::CollapsingHeader("Quality")) {
        return;
    }
    auto chosen = static_cast<int32>(quality_);
    std::array<const char*, gfx::quality_tier_names.size()> names{};
    for (std::size_t tier = 0; tier < names.size(); ++tier) {
        names[tier] = gfx::quality_tier_names[tier].data();
    }
    if (ImGui::Combo("Preset", &chosen, names.data(), static_cast<int32>(names.size()))) {
        apply_quality_(static_cast<gfx::quality_tier>(chosen));
    }
    ImGui::Text(
        "near %d/%d, visible %d/%d, far %d tiles",
        shells_.near.radius,
        shells_.near.half_height,
        shells_.visible.radius,
        shells_.visible.half_height,
        shells_.far_tiles
    );
    const auto memory = get_engine().get_world().system<ecs::world_grid_system>().memory_stats();
    ImGui::Text(
        "%llu chunks, %llu staged, %llu tiles known",
        static_cast<unsigned long long>(memory.resident_chunks),
        static_cast<unsigned long long>(memory.staged_chunks),
        static_cast<unsigned long long>(memory.known_tiles)
    );
}

auto testbed_app::render_ui() -> void {
    ImGuiIO& io = ImGui::GetIO();
    if (camera_controller_->is_mouse_captured()) {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
    } else {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImVec2 window_pos             = ImVec2(viewport->WorkPos.x + 10, viewport->WorkPos.y + 10);
    ImGui::SetNextWindowPos(window_pos, ImGuiCond_Always, ImVec2(0.0f, 0.0f));

    ImGuiWindowFlags window_flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_NoFocusOnAppearing;

    loading_overlay_();
    ImGui::Begin("Testbed", nullptr, window_flags);

    if (scene_ != nullptr) {
        ImGui::Text("scene: %s", std::string{scene_->name()}.c_str());
        scene_->ui();
    }

    float speed = camera_controller_->get_camera_speed();
    if (ImGui::SliderFloat("Speed", &speed, 1.0f, 10000.0f, "%.0f")) {
        camera_controller_->set_camera_speed(speed);
    }

    // см. docs/architecture/world.md#мировая-сетка
    bool holes = streaming_.wanted();
    if (ImGui::Checkbox("Loading holes", &holes)) {
        streaming_.set_wanted(holes);
    }
    if (holes) {
        const auto& seen = streaming_.last();
        ImGui::Text(
            "%u columns, %u unplaced, %u unmeshed, nearest %.1f",
            seen.missing_columns,
            seen.unplaced_chunks,
            seen.unwritten_chunks,
            seen.nearest_columns.value_or(0.0f)
        );
    }

    quality_ui_();

    if (ImGui::CollapsingHeader("Controls")) {
        ImGui::TextUnformatted("WASD + mouse - move");
        ImGui::TextUnformatted("F1 - toggle cursor");
        ImGui::TextUnformatted("LMB - use the tool, cursor captured");
        ImGui::TextUnformatted("N - pause the sun, [ ] - move it");
        ImGui::TextUnformatted("L - mark point lights");
        ImGui::TextUnformatted("CTRL+F12 - engine debug tool");
        ImGui::TextUnformatted("ESC - exit");
    }

    if (ImGui::CollapsingHeader("Sky")) {
        day_night_.draw_controls(get_engine().get_renderer());
    }

    if (ImGui::CollapsingHeader("Grass")) {
        auto& grass       = get_engine().get_renderer().get_grass_settings();
        const auto& stats = get_engine().get_renderer().get_grass_stats();
        ImGui::Checkbox("Draw grass", &grass.enabled);
        ImGui::SliderInt("Radius, columns", &grass.radius_columns, 1, 6);
        ImGui::SliderFloat("Fade from", &grass.fade_share, 0.0f, 0.99f, "%.2f");
        auto& wind = get_engine().get_renderer().get_wind_settings();
        ImGui::SliderFloat2("Wind direction", &wind.direction.x, -1.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("Wind speed", &wind.speed, 0.0f, 6.0f, "%.1f");
        ImGui::SliderFloat("Grass bend", &wind.grass_bend, 0.0f, 8.0f, "%.1f");
        ImGui::SliderFloat("Leaf sway, voxels", &wind.leaf_sway_voxels, 0.0f, 0.5f, "%.2f");
        ImGui::Text(
            "%u tufts, %u meshes, %u commands, %u chunks",
            stats.instances,
            stats.meshes,
            stats.draws,
            stats.chunks
        );
    }

    if (ImGui::CollapsingHeader("Editing")) {
        static constexpr std::array<const char*, 5> tool_names{
            "none", "place", "remove", "state", "torch"
        };

        auto tool = static_cast<int32>(tool_);
        if (ImGui::Combo("Tool", &tool, tool_names.data(), static_cast<int32>(tool_names.size()))) {
            tool_ = static_cast<edit_tool>(tool);
        }

        if (tool_ == edit_tool::place) {
            std::array<const char*, voxel_menu.size()> names{};
            for (std::size_t i = 0; i < voxel_menu.size(); ++i) {
                names[i] = voxel_menu[i].name;
            }
            ImGui::Combo("Voxel", &place_choice_, names.data(), static_cast<int32>(names.size()));
        }

        if (tool_ == edit_tool::state) {
            ImGui::SliderInt("State", &state_bits_, 0, 63);
        }

        if (tool_ == edit_tool::torch) {
            ImGui::SliderFloat(
                "Torch range", &placed_range_, 1.0F, static_cast<float32>(light_range_max), "%.0f"
            );
            ImGui::Text("placed torches: %d", static_cast<int32>(placed_torches_.size()));
            if (ImGui::Button("Remove placed torches")) {
                clear_placed_torches_();
            }
        }

        ImGui::SliderInt("Reach (voxels)", &reach_voxels_, 2, 128);

        if (tool_ == edit_tool::none) {
            ImGui::TextUnformatted("pick a tool, capture the cursor with F1, left click");
        } else if (!camera_controller_->is_mouse_captured()) {
            ImGui::TextUnformatted("F1 to capture the cursor");
        } else if (hovered_) {
            const vec3i& solid = hovered_->solid_voxel_pos;
            ImGui::Text("voxel %d,%d,%d", solid.x, solid.y, solid.z);
        } else {
            ImGui::TextUnformatted("nothing in reach");
        }

        ImGui::Text("edits: %d", edit_clicks_);
    }

    if (ImGui::CollapsingHeader("Storage")) {
        storage_ui_();
    }

    if (ImGui::CollapsingHeader("Emitters")) {
        bool torch = torch_.is_valid();
        if (ImGui::Checkbox("Carry a torch", &torch)) {
            set_torch_(torch);
        }
        ImGui::Checkbox("Mark point lights", &shows_lights_);

        if (world_grid_ != nullptr) {
            if (ImGui::Button("Drop lamp")) {
                drop_emitter(voxel{color_ids::amber[8], material_ids::lamp}, 1);
            }
            ImGui::SameLine();
            if (ImGui::Button("Pour lava")) {
                drop_emitter(voxel{color_ids::red[8], material_ids::lava}, 3);
            }

            if (!drop_status_.empty()) {
                ImGui::TextUnformatted(drop_status_.c_str());
            }
        }
    }

    ImGui::End();
}

// см. docs/architecture/world.md#хранилище-мира
auto testbed_app::storage_ui_() -> void {
    ImGui::TextUnformatted(storage_note_.c_str());
    ImGui::Text("generator: %s", no_generator_ ? "off" : "perlin");
    if (store_) {
        const auto held = store_->stats();
        ImGui::Text(
            "tiles read %llu, written %llu, failed %llu",
            static_cast<unsigned long long>(held.tiles_read),
            static_cast<unsigned long long>(held.tiles_written),
            static_cast<unsigned long long>(held.failed_writes)
        );
        ImGui::Text(
            "written %.2f MB, largest tile %.1f KB, cached %zu",
            static_cast<float64>(held.bytes_written) / (1024.0 * 1024.0),
            static_cast<float64>(held.largest_tile) / 1024.0,
            held.cached
        );
    }
    auto& gs = world().system<ecs::world_grid_system>();
    if (const auto* saver = gs.saver()) {
        const auto saved = saver->stats();
        ImGui::Text(
            "frame %.3f ms, longest %.3f ms; worker write %.2f ms, longest %.2f ms",
            saved.last_frame_ms,
            saved.max_frame_ms,
            saved.last_write_ms,
            saved.max_write_ms
        );
        ImGui::Text(
            "chunks saved %llu, in the last checkpoint %u, queued %u, failures %llu",
            static_cast<unsigned long long>(saved.chunks_saved),
            saved.captured,
            saved.queued,
            static_cast<unsigned long long>(saved.failures)
        );
    }
    if (world_grid_ != nullptr) {
        if (ImGui::Button("Pit under the camera")) {
            dig_pit_();
        }
        ImGui::SameLine();
        if (ImGui::Button("Tower at Y = 3000")) {
            build_tower_();
        }
        if (ImGui::Button("Save now")) {
            gs.save_all();
            storage_action_ = "saved";
        }
    }
    if (!storage_action_.empty()) {
        ImGui::TextUnformatted(storage_action_.c_str());
    }
}

auto testbed_app::handle_key_press(
    plat::keyboard::keys key
) -> void {
    switch (key) {
        case plat::keyboard::keys::ESCAPE:
            get_engine().shutdown();
            break;
        case plat::keyboard::keys::F1:
            camera_controller_->toggle_mouse_captured();
            camera_controller_->toggle_keyboard_control_enabled();
            break;
        case plat::keyboard::keys::L:
            shows_lights_ = !shows_lights_;
            break;
        case plat::keyboard::keys::N:
            day_night_.set_running(!day_night_.is_running());
            break;
        case plat::keyboard::keys::LEFT_BRACKET:
            day_night_.step(-0.02f, get_engine().get_renderer());
            break;
        case plat::keyboard::keys::RIGHT_BRACKET:
            day_night_.step(0.02f, get_engine().get_renderer());
            break;
        default:
            break;
    }
}

}  // namespace vw::testbed
