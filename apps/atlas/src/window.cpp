module;

#include <imgui.h>

module vw.atlas.window;

import std;
import vw.core;
import vw.world;
import vw.world.content;
import vw.game.worldgen;
import vw.gfx;
import vw.gfx.window;
import vw.atlas;
import vw.world_options;

namespace vw::atlas {
namespace {

using clock_type = std::chrono::steady_clock;
constexpr ImVec4 accent{0.51F, 0.87F, 0.75F, 1.0F};
constexpr ImVec4 muted{0.64F, 0.72F, 0.79F, 1.0F};
constexpr ImVec4 alert{1.0F, 0.62F, 0.46F, 1.0F};

auto swatch(
    color tint
) -> void {
    const auto at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(
        {at.x, at.y + 2}, {at.x + 11, at.y + 13}, IM_COL32(tint.r(), tint.g(), tint.b(), 255), 2
    );
    ImGui::Dummy({11, 13});
    ImGui::SameLine();
}

class settings_watcher {
public:
    auto changed(
        const std::filesystem::path& path
    ) -> bool {
        const auto now = clock_type::now();
        if (now < next_)
            return false;
        next_ = now + std::chrono::milliseconds{180};
        std::error_code ec;
        const auto stamp = std::filesystem::last_write_time(path, ec);
        if (stamp_ && stamp == *stamp_ && !ec && !retry_)
            return false;
        stamp_ = stamp;
        return true;
    }
    auto retry(
        bool enabled
    ) -> void {
        retry_ = enabled;
    }

private:
    clock_type::time_point next_{};
    std::optional<std::filesystem::file_time_type> stamp_;
    bool retry_ = false;
};

class map_app final : public gfx::app {
public:
    map_app(
        gfx::engine& engine, task_executor& executor, options args
    )
        : app{engine}
        , executor_{executor}
        , args_{std::move(args)}
        , request_{args_.request}
        , file_name_{args_.world.file.filename().string()} {
        engine.get_debug_tool().set_visible(false);
        engine.get_renderer().set_clear_color(0.005F, 0.012F, 0.023F, 1.0F);
        auto& io                             = ImGui::GetIO();
        io.IniFilename                       = nullptr;
        auto& style                          = ImGui::GetStyle();
        style.WindowPadding                  = {19, 18};
        style.ItemSpacing                    = {9, 7};
        style.FramePadding                   = {8, 5};
        style.FrameRounding                  = 4;
        style.Colors[ImGuiCol_WindowBg]      = {0.068F, 0.105F, 0.143F, 1.0F};
        style.Colors[ImGuiCol_Text]          = {0.89F, 0.92F, 0.94F, 1.0F};
        style.Colors[ImGuiCol_Button]        = {0.15F, 0.23F, 0.29F, 1.0F};
        style.Colors[ImGuiCol_CheckMark]     = accent;
        style.Colors[ImGuiCol_Header]        = {0.13F, 0.32F, 0.32F, 1.0F};
        style.Colors[ImGuiCol_HeaderHovered] = {0.18F, 0.38F, 0.39F, 1.0F};
    }

    auto render(
        float32
    ) -> void override {
        if (watcher_.changed(args_.world.file))
            reload_();
        const auto display = ImGui::GetIO().DisplaySize;
        const auto left    = std::min(284.0F, display.x * 0.45F);
        controls_(left, display.y);
        if (pending_ && dirty_)
            pending_->cancel();
        if (pending_ && pending_->ready()) {
            if (!dirty_)
                publish_();
            pending_.reset();
        }
        if (!pending_ && dirty_ && terrain_ && clock_type::now() >= after_) {
            started_ = clock_type::now();
            pending_ =
                std::make_unique<map_builder>(executor_, request_, *terrain_, args_.world.settings);
            dirty_ = false;
        }
        if (shown_ && display.x > left + 2 && display.y > 2)
            canvas_(left, display);
    }

private:
    auto reload_() -> void {
        auto updated = read_settings(args_.world);
        watcher_.retry(!updated);
        if (!updated) {
            if (error_ != updated.error())
                std::println(std::cerr, "atlas: {}", updated.error());
            error_ = updated.error();
            return;
        }
        if (!terrain_ || overview_) {
            const auto view = fit_request(args_, *updated);
            if (!view) {
                error_ = view.error();
                return;
            }
            request_.size  = view->size;
            request_.scale = view->scale;
        }
        terrain_ = std::move(*updated);
        error_.clear();
        dirty_ = true;
        ++revision_;
    }

    auto publish_() -> void {
        auto result = pending_->finish();
        if (!result) {
            error_ = result.error();
            return;
        }
        const auto image = render_map(*result);
        auto& sprites    = get_engine().get_renderer().sprites();
        if (sheet_.is_valid())
            sprites.replace_sheet(sheet_, image);
        else
            sheet_ = sprites.add_sheet(image);
        shown_ = std::move(*result);
        duration_ =
            std::chrono::duration<float64, std::milli>(clock_type::now() - started_).count();
        std::println(
            std::cout,
            "Atlas revision={} layer={} center={},{} size={}x{} land={} elapsed_ms={:.1f}",
            revision_,
            layer_names[static_cast<std::size_t>(request_.layer)],
            request_.centre.x,
            request_.centre.y,
            request_.size.x,
            request_.size.y,
            shown_->stats.land,
            duration_
        );
        std::cout.flush();
    }

    auto move_(
        vec2i centre, vec2i size
    ) -> void {
        const auto bounded = [](int32 v) {
            return std::clamp(v, -world_side / 2, world_side / 2 - 1);
        };
        request_.centre = {bounded(centre.x), bounded(centre.y)};
        request_.size   = size;
        request_.scale  = std::max(1, (std::max(size.x, size.y) + 1023) / 1024);
        overview_       = false;
        dirty_          = true;
        after_          = clock_type::now() + std::chrono::milliseconds{70};
    }

    auto canvas_(
        float32 left, ImVec2 display
    ) -> void {
        const auto& view = shown_->request;
        const auto scale = std::min(
            (display.x - left) / static_cast<float32>(view.size.x),
            display.y / static_cast<float32>(view.size.y)
        );
        const auto extent      = vec2f{view.size} * scale;
        const auto origin      = (vec2f{display.x + left, display.y} - extent) * 0.5F;
        const auto framebuffer = ImGui::GetIO().DisplayFramebufferScale;
        const vec2f dpi{framebuffer.x, framebuffer.y};
        const gfx::sprite_quad quad{.low = origin * dpi, .high = (origin + extent) * dpi};
        get_engine().get_renderer().sprites().submit(sheet_, {&quad, 1});
        const auto& io    = ImGui::GetIO();
        const auto cursor = vec2f{io.MousePos.x, io.MousePos.y} - origin;
        if (io.WantCaptureMouse || cursor.x < 0 || cursor.y < 0 || cursor.x >= extent.x ||
            cursor.y >= extent.y)
            return;
        const auto point = view.corner() + vec2i{cursor / scale};
        if (io.MouseWheel != 0.0F) {
            const float32 factor = io.MouseWheel > 0 ? 0.65F : 1.55F;
            const auto scaled    = [&](int32 n) {
                return std::clamp(
                    static_cast<int32>(std::lround(static_cast<float32>(n) * factor)),
                    32,
                    world_side
                );
            };
            const vec2i size{scaled(request_.size.x), scaled(request_.size.y)};
            move_(point + size / 2 - vec2i{cursor / extent * vec2f{size}}, size);
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            drag_ = drag_ + vec2f{io.MouseDelta.x, io.MouseDelta.y} / scale;
            const vec2i delta{drag_};
            drag_ = drag_ - vec2f{delta};
            if (delta != vec2i{})
                move_(request_.centre - delta, request_.size);
            return;
        }
        const auto data = sample_at(*shown_->relief, point, view.layer);
        ImGui::BeginTooltip();
        ImGui::Text("X %d   Z %d", point.x, point.y);
        constexpr auto side = content::tile_side_voxels;
        ImGui::Text(
            "Tile %d, %d",
            content::tile_floor_div(point.x, side),
            content::tile_floor_div(point.y, side)
        );
        if (data.region) {
            const auto name = game::biome_name(shown_->relief->biomes()[data.biome]);
            ImGui::Text("Region %u   Y %d", static_cast<uint32>(data.region), data.height);
            ImGui::TextColored(accent, "%.*s", static_cast<int32>(name.size()), name.data());
            if (!data.surface.is_empty())
                ImGui::TextUnformatted(
                    default_voxel_catalog().materials.get(data.surface.material).name.c_str()
                );
        } else
            ImGui::TextDisabled("Void");
        ImGui::EndTooltip();
    }

    auto controls_(
        float32 width, float32 height
    ) -> void {
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({width, height});
        ImGui::Begin(
            "Atlas",
            nullptr,
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysVerticalScrollbar
        );
        ImGui::TextColored(accent, "A T L A S");
        ImGui::SameLine();
        ImGui::TextColored(muted, " /  Seed %u", args_.world.settings.seed);
        ImGui::Text("%s", file_name_.c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", args_.world.file.string().c_str());
        if (!error_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, alert);
            ImGui::TextWrapped("%s", error_.c_str());
            ImGui::PopStyleColor();
        } else if (pending_ || dirty_)
            ImGui::TextColored(accent, "Building map...");
        else
            ImGui::TextColored(muted, "Revision %u  /  %.0f ms", revision_, duration_);
        ImGui::SeparatorText("Layer");
        for (std::size_t i = 0; i < layer_names.size(); ++i) {
            const auto layer = static_cast<map_layer>(i);
            if (ImGui::Selectable(layer_names[i].data(), request_.layer == layer, 0, {0, 18}) ||
                (!ImGui::GetIO().WantTextInput &&
                 ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + i), false))) {
                request_.layer = layer;
                dirty_         = true;
            }
        }
        ImGui::SeparatorText("Overlays");
        dirty_ |= ImGui::Checkbox("Structures", &request_.structures);
        ImGui::SameLine(151);
        dirty_ |= ImGui::Checkbox("Caves", &request_.caves);
        dirty_ |= ImGui::Checkbox("Tile grid", &request_.grid);
        ImGui::SameLine(151);
        dirty_ |= ImGui::Checkbox("Start", &request_.start);
        bool slice = request_.slice_y.has_value();
        if (ImGui::Checkbox("Plan slice", &slice)) {
            request_.slice_y = slice ? std::optional<int32>{0} : std::nullopt;
            if (slice && !request_.structures && !request_.caves)
                request_.structures = true;
            dirty_ = true;
        }
        if (slice) {
            ImGui::SameLine(151);
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputInt("##y", &*request_.slice_y, 1, 12)) {
                *request_.slice_y = std::clamp(*request_.slice_y, -4096, 4095);
                dirty_            = true;
            }
        }
        ImGui::SeparatorText("View");
        ImGui::Text("X %d   Z %d", request_.centre.x, request_.centre.y);
        ImGui::TextColored(
            muted, "%d x %d   /   %d vox/px", request_.size.x, request_.size.y, request_.scale
        );
        if (ImGui::Button("Overview") && terrain_) {
            move_({}, vec2i{overview_size(*terrain_, args_.world.settings)});
            overview_        = true;
            args_.fit        = true;
            args_.auto_scale = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("64 x 64 tiles"))
            move_({}, vec2i{world_side});
        ImGui::TextColored(muted, "Wheel to zoom, drag to pan");
        dirty_ |= ImGui::Checkbox("Object statistics", &request_.statistics);
        if (shown_)
            legend_();
        ImGui::End();
    }

    auto legend_() -> void {
        const auto& map   = *shown_;
        const auto& stats = map.stats;
        if (map.request.structures || map.request.caves || map.request.statistics) {
            ImGui::SeparatorText("Objects");
            for (const auto& [kind, count] : stats.counts) {
                if (!map.request.statistics &&
                    (kind == game::cave_object ? !map.request.caves : !map.request.structures))
                    continue;
                swatch(structure_color(kind));
                ImGui::Text("%s  %u", kind.c_str(), count);
                if (map.request.statistics) {
                    ImGui::SameLine(162);
                    ImGui::TextColored(muted, "%.2f/tile", count / stats.area_tiles);
                }
            }
            if (map.request.statistics) {
                ImGui::Text("Bounds XZ %u   XYZ %u", stats.overlaps, stats.intersections);
                ImGui::Text("Sites rejected %u", stats.rejected);
            }
            if (map.request.structures || map.request.statistics)
                for (const auto& object : map.objects) {
                    if (const auto dungeon = game::unpack_dungeon(object)) {
                        const auto p     = dungeon->entrance;
                        const auto label = std::format("Dungeon  {}, {}", p.x, p.z);
                        if (ImGui::Button(label.c_str())) {
                            move_({p.x, p.z + 24}, vec2i{144});
                            request_.structures = true;
                            request_.slice_y    = p.y - game::dungeon_layout::floor_drop;
                        }
                    }
                }
        }
        if (map.request.layer == map_layer::biomes) {
            ImGui::SeparatorText("Land cover");
            for (std::size_t i = 0; i < stats.biomes.size(); ++i) {
                const auto name = game::biome_name(map.relief->biomes()[i]);
                swatch(biome_color(name));
                ImGui::TextUnformatted(name.data(), name.data() + name.size());
                ImGui::SameLine(180);
                ImGui::TextColored(
                    muted, "%5.1f%%", 100.0 * stats.biomes[i] / std::max(1U, stats.land)
                );
            }
        } else if (map.request.layer == map_layer::height) {
            ImGui::SeparatorText("Surface Y");
            for (int32 y = 0; y <= 112; y += 16) {
                swatch(height_color(y));
                ImGui::Text("%d", y);
            }
        } else if (map.request.layer == map_layer::vegetation) {
            ImGui::Text("Trees  %zu", map.trees.size());
        }
    }

    task_executor& executor_;
    options args_;
    map_request request_;
    std::string file_name_;
    settings_watcher watcher_;
    std::optional<game::terrain_params> terrain_;
    std::optional<map_snapshot> shown_;
    std::unique_ptr<map_builder> pending_;
    gfx::sprite_sheet sheet_;
    std::string error_;
    vec2f drag_{};
    clock_type::time_point after_{};
    clock_type::time_point started_{};
    float64 duration_ = 0;
    uint32 revision_  = 0;
    bool dirty_       = false;
    bool overview_    = true;
};
}  // namespace

auto run_window(
    options args
) -> std::expected<void, std::string> {
    task_executor executor;
    const voxel_catalog catalog;
    ecs::world world{catalog};
    gfx::engine_config config{.width = 1232, .height = 896, .title = "Atlas"};
    config.bench.present.pace = gfx::present_pace::display;
    gfx::engine engine{world, executor, std::move(config)};
    map_app application{engine, executor, std::move(args)};
    while (const auto dt = engine.begin_frame()) {
        world.update(*dt);
        engine.render_frame(application, *dt);
    }
    return {};
}

}  // namespace vw::atlas
