module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.gfx.window;
import vw.world;
import vw.gfx;
import vw.testbed.creative;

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

namespace {

auto swatch(
    color value
) -> ImVec4 {
    return {value.r() / 255.0F, value.g() / 255.0F, value.b() / 255.0F, 1.0F};
}

constexpr ImGuiColorEditFlags swatch_flags =
    ImGuiColorEditFlags_NoDragDrop | ImGuiColorEditFlags_NoTooltip;

auto control_hints(
    bool captured
) -> void {
    ImGui::SeparatorText("Controls");
    if (!ImGui::BeginTable("controls", 2, ImGuiTableFlags_SizingStretchSame)) {
        return;
    }
    const auto padding = ImGui::GetStyle().FramePadding.x;
    const auto left    = ImGui::CalcTextSize("LMB").x + 2.0F * padding;
    const auto right   = ImGui::CalcTextSize("Wheel").x + 2.0F * padding;
    const auto hint    = [](float32 width, const char* key, const char* action) {
        ImGui::TableNextColumn();
        const auto start = ImGui::GetCursorScreenPos();
        const auto size  = ImGui::CalcTextSize(key);
        auto* draw       = ImGui::GetWindowDrawList();
        draw->AddRectFilled(
            {start.x, start.y - 1.0F},
            {start.x + width, start.y + size.y + 1.0F},
            ImGui::GetColorU32(ImGuiCol_FrameBg),
            3.0F
        );
        draw->AddText(
            {start.x + (width - size.x) * 0.5F, start.y}, ImGui::GetColorU32(ImGuiCol_Text), key
        );
        ImGui::Dummy({width, size.y});
        ImGui::SameLine();
        ImGui::TextUnformatted(action);
    };
    hint(left, "LMB", "Break");
    hint(right, "1-9", "Select");
    hint(left, "RMB", "Place");
    hint(right, "Wheel", "Cycle");
    hint(left, "MMB", "Sample");
    hint(right, "- / =", "Brush size");
    hint(left, "V", "Set state");
    hint(right, "0", "Fly only");
    hint(left, "T", "Torch");
    hint(right, "F1", captured ? "Cursor" : "Resume");
    ImGui::EndTable();
}

}  // namespace

auto testbed_app::register_debug_panels_() -> void {
    auto& debug = get_engine().get_debug_tool();
    debug.add_panel("Testbed", "Scene", [this] {
        ImGui::Text("Camera path  %s", rig_->name().data());
        ImGui::Text("World units per voxel  %d", world_units_per_voxel());
        if (!scene_window_) {
            scene_->ui();
        }
    });
    debug.add_panel("Testbed", "Streaming", [this] { streaming_ui_(); });
    debug.add_panel("Testbed", "Sky", [this] { day_night_.draw_controls(renderer()); });
    debug.add_panel("Testbed", "Grass", [this] { grass_ui_(); });
    debug.add_panel("Testbed", "Editing", [this] {
        ImGui::SliderInt(
            "Reach (voxels)", &reach_voxels_, 2, 128, "%d", ImGuiSliderFlags_AlwaysClamp
        );
        ImGui::SliderInt("State (V)", &state_bits_, 0, 63, "%d", ImGuiSliderFlags_AlwaysClamp);
        if (hovered_) {
            const vec3i& at = hovered_->solid_voxel_pos;
            ImGui::Text("Target voxel  %d, %d, %d", at.x, at.y, at.z);
        } else {
            ImGui::TextDisabled("No target");
        }
        ImGui::TextUnformatted("V sets state on a single voxel");
    });
    debug.add_panel("Testbed", "Lights", [this] { lights_ui_(); });
    debug.add_panel("Testbed", "Storage", [this] { storage_ui_(); });
}

auto testbed_app::streaming_ui_() -> void {
    ImGui::Text(
        "Near %d/%d, visible %d/%d, far %d tiles",
        shells_.near.radius,
        shells_.near.half_height,
        shells_.visible.radius,
        shells_.visible.half_height,
        shells_.far_tiles
    );
    bool gaps = streaming_.wanted();
    if (ImGui::Checkbox("Streaming gaps", &gaps)) {
        streaming_.set_wanted(gaps);
    }
    ImGui::SetItemTooltip("Scan the camera frustum for missing terrain and meshes each frame.");
    if (!gaps) {
        return;
    }
    const auto& seen = streaming_.last();
    ImGui::Text("Missing columns   %u", seen.missing_columns);
    ImGui::Text("Unplaced chunks   %u", seen.unplaced_chunks);
    ImGui::Text("Awaiting mesh     %u", seen.unwritten_chunks);
    ImGui::Text("Near chunk gaps   %u", seen.near_holes);
    if (seen.nearest_columns) {
        ImGui::Text("Nearest gap       %.2f columns", *seen.nearest_columns);
    } else {
        ImGui::TextDisabled("No gaps detected");
    }
}

auto testbed_app::lights_ui_() -> void {
    bool torch = torch_.is_valid();
    if (ImGui::Checkbox("Carry a torch", &torch)) {
        set_torch_(torch);
    }
    ImGui::Checkbox("Mark point lights (L)", &shows_lights_);
    ImGui::SliderFloat(
        "Torch range (T)",
        &placed_range_,
        1.0F,
        static_cast<float32>(light_range_max),
        "%.0f",
        ImGuiSliderFlags_AlwaysClamp
    );
    ImGui::Text("Placed torches  %zu", placed_torches_.size());
    if (ImGui::Button("Remove placed torches")) {
        clear_placed_torches_();
    }
}

auto testbed_app::voxel_ui_() -> void {
    const auto& catalog = world().catalog();
    const auto chosen   = selection_.selected();
    const auto slot     = selection_.slot();
    const auto width    = ImGui::GetContentRegionAvail().x;
    const auto side     = ImGui::GetFrameHeight();
    const auto start    = ImGui::GetCursorScreenPos();
    std::array<char, 96> label{};
    if (!chosen) {
        std::format_to(label.begin(), "0   None");
    } else if (slot <= static_cast<int32>(voxel_menu.size())) {
        const auto* name = voxel_menu[static_cast<std::size_t>(slot - 1)].name;
        if (slot < 10) {
            std::format_to(label.begin(), " {}   {}", slot, name);
        } else {
            std::format_to(label.begin(), " {}", name);
        }
    } else {
        std::format_to_n(
            label.begin(),
            label.size() - 1,
            " {} / {}",
            catalog.colors.get(chosen->color).name,
            catalog.materials.get(chosen->material).name
        );
    }
    ImGui::PushID("Voxel");
    if (ImGui::Button(label.data(), ImVec2(width, side + 6.0F))) {
        preview_ = chosen.value_or(voxel_menu.front().id);
        ImGui::OpenPopup("Select voxel");
    }
    auto* draw      = ImGui::GetWindowDrawList();
    const auto tint = chosen ?
        ImGui::ColorConvertFloat4ToU32(swatch(catalog.colors.get(chosen->color).value)) :
        IM_COL32(45, 48, 52, 255);
    draw->AddRectFilled(
        {start.x + 6.0F, start.y + 5.0F}, {start.x + side + 2.0F, start.y + side + 1.0F}, tint, 2.0F
    );
    draw->AddRect(
        {start.x + 6.0F, start.y + 5.0F},
        {start.x + side + 2.0F, start.y + side + 1.0F},
        IM_COL32(255, 255, 255, 120),
        2.0F
    );
    draw->AddText(
        {start.x + width - 24.0F, start.y + 4.0F}, ImGui::GetColorU32(ImGuiCol_Text), "..."
    );
    ImGui::SetItemTooltip("Choose voxel color and material");
    if (ImGui::BeginPopup("Select voxel")) {
        ImGui::SeparatorText("Color");
        int32 i = 0;
        for (const auto& entry : catalog.colors.all()) {
            if (entry.id.is_empty() || !catalog.colors.known(entry.id)) {
                continue;
            }
            if (i++ % 11 != 0) {
                ImGui::SameLine(0.0F, 3.0F);
            }
            ImGui::PushID(entry.id.value);
            if (ImGui::ColorButton("##swatch", swatch(entry.value), swatch_flags, {side, side})) {
                preview_.color = entry.id;
            }
            if (entry.id == preview_.color) {
                ImGui::GetWindowDrawList()->AddRect(
                    ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), IM_COL32_WHITE, 2.0F, 0, 2.0F
                );
            }
            ImGui::SetItemTooltip("%s", entry.name.c_str());
            ImGui::PopID();
        }
        ImGui::Spacing();
        ImGui::SeparatorText("Material");
        ImGui::SetNextItemWidth(11.0F * side + 30.0F);
        if (ImGui::BeginCombo(
                "##material", catalog.materials.get(preview_.material).name.c_str()
            )) {
            for (const auto& row : catalog.materials.all()) {
                if (catalog.materials.known(row.id) &&
                    ImGui::Selectable(row.name.c_str(), row.id == preview_.material)) {
                    preview_.material = row.id;
                }
            }
            ImGui::EndCombo();
        }
        const auto& material = catalog.materials.get(preview_.material);
        ImGui::Text(
            "Glow %u   Range %u   Sway %s",
            material.glow,
            material.light_range,
            material.sways ? "on" : "off"
        );
        ImGui::Separator();
        const auto& color = catalog.colors.get(preview_.color);
        ImGui::ColorButton("##preview", swatch(color.value), swatch_flags);
        ImGui::SameLine();
        ImGui::Text("%s / %s", color.name.c_str(), material.name.c_str());
        if (ImGui::Button("Select", {115, 0})) {
            selection_.sample(preview_);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("None", {115, 0})) {
            selection_.select(0);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

auto testbed_app::draw_hover_() -> void {
    if (!hovered_) {
        return;
    }
    const auto* viewport  = ImGui::GetMainViewport();
    auto* draw            = ImGui::GetBackgroundDrawList();
    const auto scale      = static_cast<float32>(world_units_per_voxel());
    const auto projection = camera().get_view_projection_matrix();
    const auto to_screen  = [&](vec4f clip) -> ImVec2 {
        return {
            viewport->Pos.x + (clip.x / clip.w + 1.0F) * 0.5F * viewport->Size.x,
            viewport->Pos.y + (clip.y / clip.w + 1.0F) * 0.5F * viewport->Size.y
        };
    };
    const auto outline = [&](vec3i low, int32 side, ImU32 tint, bool target) {
        std::array<vec4f, 8> points{};
        for (std::size_t corner = 0; corner < points.size(); ++corner) {
            points[corner] = projection *
                vec4f{
                    static_cast<float32>(low.x + ((corner & 1) ? side : 0)) * scale,
                    static_cast<float32>(low.y + ((corner & 2) ? side : 0)) * scale,
                    static_cast<float32>(low.z + ((corner & 4) ? side : 0)) * scale,
                    1.0F
                };
        }
        for (std::size_t corner = 0; corner < points.size(); ++corner) {
            for (std::size_t bit = 1; bit < points.size(); bit <<= 1) {
                if ((corner & bit) != 0) {
                    continue;
                }
                auto a           = points[corner];
                auto b           = points[corner | bit];
                const float32 da = a.w - a.z;
                const float32 db = b.w - b.z;
                if (da < 0.0F && db < 0.0F) {
                    continue;
                }
                if (da < 0.0F || db < 0.0F) {
                    const auto clipped  = a + (b - a) * (da / (da - db));
                    (da < 0.0F ? a : b) = clipped;
                }
                if (a.w <= 0.0F || b.w <= 0.0F) {
                    continue;
                }
                const auto from = to_screen(a);
                const auto to   = to_screen(b);
                draw->AddLine(from, to, IM_COL32(0, 0, 0, 160), target ? 3.0F : 2.0F);
                draw->AddLine(from, to, tint, target ? 1.5F : 1.0F);
            }
        }
    };
    const int32 size = selection_.brush_size();
    if (size > 1) {
        if (const auto cut = brush_bounds_for(*hovered_, edit_action::remove, size)) {
            outline(cut->low, size, IM_COL32(255, 118, 92, 230), false);
        }
        if (const auto fill = brush_bounds_for(*hovered_, edit_action::place, size);
            fill && !fill->contains(grid().cell_of(camera().get_position()))) {
            outline(fill->low, size, IM_COL32(103, 255, 170, 230), false);
        }
    }
    outline(hovered_->solid_voxel_pos, 1, IM_COL32_WHITE, true);
}

auto testbed_app::draw_creative_hud_() -> void {
    if (!camera_controller_->is_mouse_captured() || !selection_.selected() || !world_ready_ ||
        world_waiting()) {
        return;
    }
    const auto center = ImGui::GetMainViewport()->GetCenter();
    auto* draw        = ImGui::GetBackgroundDrawList();
    const auto cross  = [&](ImU32 tint, float32 thickness) {
        draw->AddLine({center.x - 5.0F, center.y}, {center.x + 5.0F, center.y}, tint, thickness);
        draw->AddLine({center.x, center.y - 5.0F}, {center.x, center.y + 5.0F}, tint, thickness);
    };
    cross(IM_COL32(0, 0, 0, 180), 3.0F);
    cross(IM_COL32_WHITE, 1.0F);
}

auto testbed_app::grass_ui_() -> void {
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
        if (ImGui::Button("Save now")) {
            gs.save_all();
            storage_action_ = "saved";
        }
        if (interactive_) {
            ImGui::BeginDisabled(!world_ready_ || world_waiting());
            if (ImGui::Button("Dig pit")) {
                dig_pit_();
            }
            ImGui::SetItemTooltip("Dig a 13 x 13 pit under the camera.");
            ImGui::SameLine();
            if (ImGui::Button("Drop 7x7")) {
                drop_layer_();
            }
            ImGui::SetItemTooltip("Drop a layer of Debug fall from 48 voxels above the camera.");
            if (ImGui::Button("Sleeping bridge")) {
                place_bridge_();
            }
            ImGui::SetItemTooltip("Place a floating 15 x 3 bridge in open air 16 voxels ahead.");
            ImGui::SameLine();
            if (ImGui::Button("Wake nearby")) {
                wake_nearby_();
            }
            ImGui::SetItemTooltip(
                "Wake cells within two voxels of the targeted block without digging."
            );
            if (ImGui::Button("Sleeping mountain")) {
                place_formation_(falling_shape::mountain);
            }
            ImGui::SetItemTooltip(
                "Place a floating ridge 40 voxels ahead. Aim at its base and use Wake nearby."
            );
            ImGui::SameLine();
            if (ImGui::Button("Sleeping arch")) {
                place_formation_(falling_shape::arch);
            }
            ImGui::SetItemTooltip(
                "Place a floating arch 40 voxels ahead. Aim at a foot and use Wake nearby."
            );
            ImGui::EndDisabled();
        }
    }
    if (!storage_action_.empty()) {
        ImGui::TextUnformatted(storage_action_.c_str());
    }
}

auto testbed_app::render_ui() -> void {
    loading_overlay_();
    draw_creative_hud_();
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({viewport->WorkPos.x + 10, viewport->WorkPos.y + 10});
    ImGui::SetNextWindowSize({278.0F, 0.0F});
    ImGui::SetNextWindowBgAlpha(0.90F);
    constexpr auto flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_NoFocusOnAppearing;
    ImGui::Begin("Testbed", nullptr, flags);
    const float32 field =
        ImGui::GetCursorPosX() + ImGui::CalcTextSize("Quality").x + ImGui::GetStyle().ItemSpacing.x;
    ImGui::TextUnformatted("Scene");
    ImGui::SameLine(field);
    ImGui::TextUnformatted(scene_->name().data());
    if (scene_window_) {
        scene_->ui();
    }
    ImGui::PushItemWidth(-1.0F);
    if (interactive_) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Speed");
        ImGui::SameLine(field);
        float32 speed = camera_controller_->get_camera_speed();
        if (ImGui::SliderFloat(
                "##speed",
                &speed,
                1.0F,
                10000.0F,
                "%.0f",
                ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp
            )) {
            camera_controller_->set_camera_speed(speed);
        }
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Quality");
    ImGui::SameLine(field);
    if (ImGui::BeginCombo("##quality", gfx::name_of(quality_).data())) {
        for (std::size_t i = 0; i < gfx::quality_tier_names.size(); ++i) {
            const auto tier = static_cast<gfx::quality_tier>(i);
            if (ImGui::Selectable(gfx::name_of(tier).data(), quality_ == tier)) {
                apply_quality_(tier);
            }
        }
        ImGui::EndCombo();
    }
    if (interactive_) {
        ImGui::SeparatorText("Voxel");
        voxel_ui_();
        const float32 width = (ImGui::GetContentRegionAvail().x - 12.0F) / 4.0F;
        for (const int32 side : brush_sizes) {
            if (side != brush_sizes.front()) {
                ImGui::SameLine(0.0F, 4.0F);
            }
            std::array<char, 12> label{};
            std::format_to(label.begin(), "{}x{}x{}", side, side, side);
            const bool active = selection_.brush_size() == side;
            if (active) {
                ImGui::PushStyleColor(
                    ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive)
                );
            }
            if (ImGui::Button(label.data(), {width, 0})) {
                selection_.set_brush_size(side);
            }
            if (active) {
                ImGui::PopStyleColor();
            }
        }
        control_hints(camera_controller_->is_mouse_captured());
        if (edit_refused_seconds_ > 0.0F) {
            ImGui::TextColored({1.0F, 0.75F, 0.3F, 1.0F}, "Edit blocked");
        }
    }
    ImGui::PopItemWidth();
    ImGui::Separator();
    auto& debug  = get_engine().get_debug_tool();
    bool visible = debug.is_visible();
    if (ImGui::Checkbox("Debug Tool", &visible)) {
        debug.set_visible(visible);
    }
    constexpr auto shortcut = "Ctrl+F12";
    ImGui::SameLine();
    ImGui::SetCursorPosX(
        ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(shortcut).x
    );
    ImGui::TextDisabled("%s", shortcut);
    ImGui::End();
}

auto testbed_app::set_capture_(
    bool captured
) -> void {
    camera_controller_->set_mouse_captured(captured);
    camera_controller_->set_keyboard_control_enabled(captured);
    auto& flags         = ImGui::GetIO().ConfigFlags;
    constexpr auto mask = ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoKeyboard;
    if (captured) {
        flags |= mask;
    } else {
        flags &= ~mask;
        hovered_.reset();
    }
}

auto testbed_app::handle_key_press(
    plat::keyboard::keys key
) -> void {
    using keys          = plat::keyboard::keys;
    const bool captured = camera_controller_->is_mouse_captured();
    if (key == keys::F1 && interactive_) {
        if (!captured && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) {
            return;
        }
        set_capture_(!captured);
        return;
    }
    if (!captured && (ImGui::GetIO().WantCaptureKeyboard || ImGui::GetIO().WantTextInput)) {
        return;
    }
    if (captured) {
        if (key >= keys::KEY_0 && key <= keys::KEY_9) {
            selection_.select(std::to_underlying(key) - std::to_underlying(keys::KEY_0));
            return;
        }
        if (key == keys::MINUS || key == keys::EQUAL) {
            selection_.set_brush_size(selection_.brush_size() + (key == keys::MINUS ? -2 : 2));
            return;
        }
        if (key == keys::V || key == keys::T) {
            handle_edit_(key == keys::V ? edit_action::state : edit_action::torch);
            return;
        }
    }
    switch (key) {
        case keys::ESCAPE:
            get_engine().shutdown();
            break;
        case keys::L:
            shows_lights_ = !shows_lights_;
            break;
        case keys::N:
            day_night_.set_running(!day_night_.is_running());
            break;
        case keys::LEFT_BRACKET:
            day_night_.step(-0.02F, renderer());
            break;
        case keys::RIGHT_BRACKET:
            day_night_.step(0.02F, renderer());
            break;
        default:
            break;
    }
}

}  // namespace vw::testbed
