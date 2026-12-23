module;

#include <imgui.h>

module vw.gfx;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;

namespace vw::gfx {

debug_window::debug_window(
    engine_type& engine
)
    : engine_(&engine) {}

auto debug_window::render(
    float32 delta_time
) -> void {
    if (!visible_) {
        return;
    }

    collect_animation_events_(delta_time);

    render_main_window();
    render_panels();
    submit_debug_draws();
}

auto debug_window::toggle_visibility() -> void {
    visible_ = !visible_;
}

auto debug_window::set_visible(
    bool visible
) -> void {
    visible_ = visible;
}
auto debug_window::is_visible() const -> bool {
    return visible_;
}

auto debug_window::add_panel(
    std::string menu, std::string name, std::function<void()> body
) -> void {
    std::string title = std::format("Debug Tool - {}", name);
    app_panels_.push_back(
        app_panel{
            .menu  = std::move(menu),
            .name  = std::move(name),
            .title = std::move(title),
            .body  = std::move(body),
        }
    );
}

auto debug_window::set_tracked_position(
    std::string label, position_source source
) -> void {
    tracked_label_    = std::move(label);
    tracked_position_ = std::move(source);
}

auto debug_window::render_position() -> void {
    const std::optional<vec3f> where = tracked_position_ ?
        tracked_position_() :
        std::optional<vec3f>{engine_->get_camera().get_position()};
    if (!where) {
        ImGui::Text("%s: none", tracked_label_.c_str());
        return;
    }
    const auto* grid = engine_->get_world().system<ecs::world_grid_system>().grid();
    const int32 units =
        grid != nullptr ? grid->world_units_per_voxel() : ecs::default_world_units_per_voxel;
    const auto floor_div = [](int32 value, int32 side) {
        return value >= 0 ? value / side : ((value + 1) / side) - 1;
    };
    const vec3i cell{
        static_cast<int32>(std::floor(where->x / static_cast<float32>(units))),
        static_cast<int32>(std::floor(where->y / static_cast<float32>(units))),
        static_cast<int32>(std::floor(where->z / static_cast<float32>(units))),
    };
    const vec3i chunk{
        floor_div(cell.x, ecs::chunk::size),
        floor_div(cell.y, ecs::chunk::size),
        floor_div(cell.z, ecs::chunk::size),
    };
    const auto tile = ::vw::content::tile_of_chunk(chunk);
    ImGui::Text("%s  %.0f %.0f %.0f", tracked_label_.c_str(), where->x, where->y, where->z);
    ImGui::Text("voxel %d %d %d", cell.x, cell.y, cell.z);
    ImGui::Text(
        "chunk %d %d %d  column %d %d  tile %d.%d",
        chunk.x,
        chunk.y,
        chunk.z,
        chunk.x,
        chunk.z,
        tile.x,
        tile.y
    );
}

auto debug_window::render_main_window() -> void {
    ImGuiWindowFlags window_flags =          //
        ImGuiWindowFlags_NoResize |          //
        ImGuiWindowFlags_NoScrollbar |       //
        ImGuiWindowFlags_NoCollapse |        //
        ImGuiWindowFlags_AlwaysAutoResize |  //
        ImGuiWindowFlags_NoSavedSettings |   //
        ImGuiWindowFlags_MenuBar;

    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImVec2 window_pos =
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 10, viewport->WorkPos.y + 10);
    ImGui::SetNextWindowPos(window_pos, ImGuiCond_Appearing, ImVec2(1.0f, 0.0f));

    if (ImGui::Begin("Debug Tool", &visible_, window_flags)) {
        render_menu_bar();

        const auto& eng_stats = engine_->get_stats();

        ImGui::Text("frame_ms  %.2fms fps %.0f", eng_stats.frame_ms, eng_stats.fps);
        ImGui::Text("update_ms %.2fms", eng_stats.world_update_ms);
        ImGui::Text("render_ms %.2fms", eng_stats.world_render_ms);

        ImGui::Text(
            "RAM %.2fMB VRAM %.2fMB",
            eng_stats.ram_usage_bytes / (1024.0f * 1024.0f),
            eng_stats.vram_usage_bytes / (1024.0f * 1024.0f)
        );

        ImGui::Text("draw calls %u", engine_->get_renderer().get_stats().draw_call_count);

        ImGui::Spacing();
        render_position();

        ImGui::Spacing();
        render_frame_plot();
    }
    ImGui::End();
}

auto debug_window::render_menu_bar() -> void {
    if (!ImGui::BeginMenuBar()) {
        return;
    }

    if (ImGui::BeginMenu("Stats")) {
        for (std::size_t i = 0; i < first_settings_panel; ++i) {
            ImGui::MenuItem(panel_names[i], nullptr, &panel_open_[i]);
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Settings")) {
        for (std::size_t i = first_settings_panel; i < panel_count; ++i) {
            ImGui::MenuItem(panel_names[i], nullptr, &panel_open_[i]);
        }
        ImGui::EndMenu();
    }

    for (std::size_t first = 0; first < app_panels_.size(); ++first) {
        const auto& menu  = app_panels_[first].menu;
        const auto opened = std::ranges::find(app_panels_, menu, &app_panel::menu);
        if (opened != app_panels_.begin() + static_cast<std::ptrdiff_t>(first)) {
            continue;
        }
        if (!ImGui::BeginMenu(menu.c_str())) {
            continue;
        }
        for (auto& listed : app_panels_) {
            if (listed.menu == menu) {
                ImGui::MenuItem(listed.name.c_str(), nullptr, &listed.open);
            }
        }
        ImGui::EndMenu();
    }

    ImGui::EndMenuBar();
}

auto debug_window::render_frame_plot() -> void {
    const float32 frame_ms  = engine_->get_stats().frame_ms;
    fps_bucket_current_max_ = std::max(fps_bucket_current_max_, frame_ms);
    fps_bucket_current_min_ = std::min(fps_bucket_current_min_, frame_ms);
    fps_bucket_accum_ms_ += frame_ms;
    if (fps_bucket_accum_ms_ >= fps_bucket_duration_ms_) {
        fps_bucket_max_[fps_bucket_index_] = fps_bucket_current_max_;
        fps_bucket_min_[fps_bucket_index_] = fps_bucket_current_min_;
        fps_bucket_index_                  = (fps_bucket_index_ + 1) % fps_bucket_count_;
        if (fps_bucket_filled_count_ < fps_bucket_count_) {
            ++fps_bucket_filled_count_;
        }
        fps_bucket_accum_ms_    = 0.0f;
        fps_bucket_current_max_ = 0.0f;
        fps_bucket_current_min_ = std::numeric_limits<float32>::max();
    }

    float32 window_min = std::numeric_limits<float32>::max();
    float32 window_max = 0.0f;
    for (std::size_t i = 0; i < fps_bucket_filled_count_; ++i) {
        window_min = std::min(window_min, fps_bucket_min_[i]);
        window_max = std::max(window_max, fps_bucket_max_[i]);
    }
    if (fps_bucket_filled_count_ == 0) {
        window_min = 0.0f;
    }

    std::array<char, 96> overlay{};
    std::snprintf(
        overlay.data(),
        overlay.size(),
        "peaks 10s  min %.2f max %.2f ms",
        static_cast<float64>(window_min),
        static_cast<float64>(window_max)
    );

    const auto plot_count = static_cast<int32>(fps_bucket_filled_count_);
    const auto plot_offset =
        (fps_bucket_filled_count_ < fps_bucket_count_) ? 0 : static_cast<int32>(fps_bucket_index_);

    ImGui::PlotLines(
        "##frame_ms_peaks",
        fps_bucket_max_.data(),
        plot_count,
        plot_offset,
        overlay.data(),
        0.0f,
        std::numeric_limits<float32>::max(),
        ImVec2(280.0f, 50.0f)
    );
}

auto debug_window::render_panels() -> void {
    ImGuiWindowFlags window_flags =          //
        ImGuiWindowFlags_NoCollapse |        //
        ImGuiWindowFlags_NoSavedSettings |   //
        ImGuiWindowFlags_AlwaysAutoResize |  //
        ImGuiWindowFlags_NoFocusOnAppearing;

    for (std::size_t i = 0; i < panel_count; ++i) {
        if (!panel_open_[i]) {
            continue;
        }

        if (ImGui::Begin(panel_titles[i], &panel_open_[i], window_flags)) {
            render_panel_body(static_cast<panel>(i));
        }
        ImGui::End();
    }

    for (auto& listed : app_panels_) {
        if (!listed.open) {
            continue;
        }
        if (ImGui::Begin(listed.title.c_str(), &listed.open, window_flags)) {
            listed.body();
        }
        ImGui::End();
    }
}

auto debug_window::render_panel_body(
    panel id
) -> void {
    switch (id) {
        case panel::systems:
            render_systems_panel();
            break;
        case panel::render:
            render_render_panel();
            break;
        case panel::buffers:
            render_buffers_panel();
            break;
        case panel::world:
            render_world_panel();
            break;
        case panel::animation:
            render_animation_panel();
            break;
        case panel::frame:
            render_frame_panel();
            break;
        case panel::sun:
            render_sun_panel();
            break;
        case panel::ambient:
            render_ambient_panel();
            break;
        case panel::local_light:
            render_local_light_panel();
            break;
        case panel::post:
            render_post_panel();
            break;
        case panel::lod:
            render_lod_panel();
            break;
    }
}

auto debug_window::submit_debug_draws() -> void {
    if (show_colliders_) {
        engine_->get_renderer().draw_colliders(engine_->get_world());
    }
}

auto debug_window::metric_row(
    const char* name, float32 ms
) -> void {
    auto& max_val = metric_max_[name];
    if (ms > max_val) {
        max_val = ms;
    }

    ImVec4 color = {1.0f, 1.0f, 1.0f, 1.0f};
    if (ms > 5.0f) {
        color = {1.0f, 0.3f, 0.3f, 1.0f};
    } else if (ms > 1.0f) {
        color = {1.0f, 0.8f, 0.2f, 1.0f};
    }
    ImGui::TextColored(color, "%-14s %6.2f ms  max %5.2f ms", name, ms, max_val);
}

auto debug_window::count_row(
    const char* name, uint32 value
) const -> void {
    ImGui::Text("%-18s %8u", name, value);
}

}  // namespace vw::gfx
