module;

#include <imgui.h>

module vw.atlas.window;

import std;
import vw.core;
import vw.world;
import vw.world.content;
import vw.game.worldgen;
import vw.gfx;
import vw.gfx.image;
import vw.gfx.window;
import vw.atlas;
import vw.game.world_options;

namespace vw::atlas {
namespace {

using clock_type = std::chrono::steady_clock;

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

auto region_details(
    const game::region_layout& layout, const map_sample& sample
) -> void {
    const auto* cell   = layout.cell_info(sample.primary);
    const auto* region = layout.info(sample.region);
    if (!cell || !region)
        return;
    constexpr float64 per_tile = content::region_raster_side * content::region_raster_side;
    ImGui::SeparatorText("Ring / sector");
    ImGui::Text(
        "Cell %d/%d   ID %u   %.2f tiles",
        cell->address.ring,
        cell->address.sector,
        static_cast<uint32>(cell->id),
        cell->area / per_tile
    );
    ImGui::Text("Cell centre   X %d   Z %d", cell->centre.x, cell->centre.y);
    ImGui::Text(
        "Region %d/%d   Difficulty %.2f",
        region->address.ring,
        region->address.sector,
        region->difficulty
    );
    if (cell->id != region->id) {
        if (const auto* owner = layout.cell_info(region->id))
            ImGui::Text("Region centre   X %d   Z %d", owner->centre.x, owner->centre.y);
    }
    ImGui::Text("Area %u raster cells   %.2f tiles", region->area, region->area / per_tile);
    const auto members    = region_addresses(layout, region->members);
    const auto neighbours = region_addresses(layout, region->neighbours);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 320.0F);
    ImGui::Text("Members  %s", members.c_str());
    ImGui::Text("Neighbours  %s", neighbours.empty() ? "None" : neighbours.c_str());
    ImGui::PopTextWrapPos();
}

auto region_legend(
    const map_snapshot& map
) -> void {
    const auto layer   = map.request.layer;
    const bool primary = layer == map_layer::cells || layer == map_layer::rings;
    if (!primary && layer != map_layer::regions && layer != map_layer::difficulty &&
        layer != map_layer::neighbours)
        return;
    const auto& layout = map.relief->get_regions();
    ImGui::Text("%zu cells   %zu regions", layout.cells().size(), layout.regions().size());
    if (primary)
        ImGui::TextWrapped("Dots mark cell centres. Rings mark region centres.");
    else if (layer == map_layer::neighbours)
        ImGui::TextWrapped("Lines connect neighbouring regions.");
    else
        ImGui::TextWrapped("Rings mark region centres.");
    if (layer == map_layer::rings || layer == map_layer::difficulty) {
        const auto limit = map.stats.outer_ring;
        const auto steps = std::min(limit, 4);
        for (int32 i = 0; i <= steps; ++i) {
            const auto ring = (limit * i) / std::max(steps, 1);
            if (i > 0)
                ImGui::SameLine();
            swatch(ring_color(ring, limit));
            ImGui::Text("%d", ring);
        }
        if (layer == map_layer::difficulty)
            ImGui::TextWrapped("Mean ring weighted by cell area.");
    }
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
    auto retrying() const -> bool {
        return retry_;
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
        , initial_{args_.world.settings}
        , request_{args_.request}
        , file_name_{args_.world.file.filename().string()} {
        engine.get_debug_tool().set_visible(false);
        engine.get_renderer().set_clear_color(0.005F, 0.012F, 0.023F, 1.0F);
        ImGui::GetIO().IniFilename = nullptr;
    }

    auto render(
        float32
    ) -> void override {
        if (watcher_.changed(args_.world.file))
            reload_();
        const auto display = ImGui::GetIO().DisplaySize;
        const auto left    = std::floor(std::min(324.0F, display.x * 0.48F));
        const vec2i canvas{static_cast<int32>(display.x - left), static_cast<int32>(display.y)};
        const bool visible = canvas.x > 2 && canvas.y > 2;
        if (visible && canvas != request_.canvas) {
            const auto previous = request_.visible_size();
            request_.canvas     = canvas;
            dirty_ |= previous != request_.visible_size();
            check_focus_();
        }
        controls_(left, display.y);
        if (building_) {
            if (invalidate_ || request_.scale != active_scale_) {
                builder_->cancel();
                cancelled_ = true;
            }
            if (builder_->ready()) {
                if (!cancelled_)
                    publish_();
                building_  = false;
                cancelled_ = false;
            }
        }
        if (shown_ && visible)
            canvas_(left, display);
        if (!building_ && dirty_ && terrain_ && visible && clock_type::now() >= after_) {
            started_        = clock_type::now();
            const auto view = raster_();
            if (invalidate_ || !builder_) {
                builder_ = std::make_unique<map_builder>(
                    executor_, view, *terrain_, args_.world.settings, true
                );
                invalidate_ = false;
                ++revision_;
            } else if (!builder_->restart(view)) {
                error_ = "Invalid viewport";
                dirty_ = false;
                return;
            }
            active_scale_ = view.scale;
            building_     = true;
            dirty_        = false;
        }
    }

private:
    auto raster_() const -> map_request {
        auto view        = request_;
        view.fit_regions = overview_ && args_.fit && args_.world.settings.prototype &&
            args_.world.settings.region_radius.has_value();
        view.auto_scale = args_.auto_scale;
        return view;
    }

    auto regenerate_(
        bool immediate
    ) -> void {
        if (focus_) {
            request_.centre = {};
            request_.floor.reset();
            request_.slice_y.reset();
            args_.fit = args_.auto_scale = overview_ = true;
        }
        if (overview_) {
            auto view = fit_request(args_, *terrain_);
            if (!view && !args_.auto_scale) {
                args_.auto_scale = true;
                view             = fit_request(args_, *terrain_);
            }
            if (!view) {
                error_ = view.error();
                return;
            }
            request_.size  = view->size;
            request_.scale = view->scale;
        }
        focus_.reset();
        dirty_      = true;
        invalidate_ = true;
        after_      = clock_type::now() + std::chrono::milliseconds{immediate ? 0 : 210};
    }

    auto reload_() -> void {
        auto updated = read_settings(args_.world);
        watcher_.retry(!updated);
        if (!updated) {
            if (error_ != updated.error())
                std::println(std::cerr, "atlas: {}", updated.error());
            error_ = updated.error();
            return;
        }
        terrain_ = std::move(*updated);
        error_.clear();
        regenerate_(true);
    }

    auto publish_() -> void {
        auto result = builder_->finish();
        if (!result) {
            error_ = result.error();
            return;
        }
        if (overview_ && result->request.fit_regions) {
            request_.size  = result->window_size;
            request_.scale = result->window_scale;
        }
        auto& sprites = get_engine().get_renderer().sprites();
        if (sheet_.is_valid())
            sprites.replace_sheet(sheet_, result->image);
        else
            sheet_ = sprites.add_sheet(result->image);
        result->image   = {};
        shown_          = std::move(*result);
        shown_revision_ = revision_;
        duration_ =
            std::chrono::duration<float64, std::milli>(clock_type::now() - started_).count();
        const auto& view  = shown_->request;
        const auto& stats = shown_->stats;
        std::println(
            std::cout,
            "Atlas revision={} seed={} layer={} center={},{} size={}x{} floor={} land={} "
            "pages_new={} reused={} plans_new={} elapsed_ms={:.1f}",
            revision_,
            args_.world.settings.seed,
            layer_names[static_cast<std::size_t>(view.layer)],
            view.centre.x,
            view.centre.y,
            view.size.x,
            view.size.y,
            view.floor.value_or(-1) + 1,
            stats.land,
            stats.new_pages,
            stats.reused_pages,
            stats.new_plans,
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
        if (request_.size != size) {
            request_.size  = size;
            request_.scale = std::max(1, (std::max(size.x, size.y) + 1023) / 1024);
        }
        check_focus_();
        overview_ = false;
        dirty_    = true;
    }

    auto check_focus_() -> void {
        if (focus_) {
            const auto visible = request_.visible_size();
            if (std::abs(request_.centre.x - focus_->centre.x) > (visible.x + focus_->side) / 2 ||
                std::abs(request_.centre.y - focus_->centre.y) > (visible.y + focus_->side) / 2)
                focus_.reset();
        }
    }

    auto focus_on_(
        const dungeon_info& dungeon
    ) -> void {
        focus_ = dungeon;
        request_.slice_y.reset();
        request_.floor      = 0;
        request_.structures = true;
        cave_view_          = false;
        request_.caves      = false;
        move_(dungeon.centre, vec2i{dungeon.side});
    }

    auto draw_(
        vec2f origin, vec2f extent, float32 scale
    ) -> void {
        const auto& view = shown_->request;
        const auto start = origin + extent * 0.5F + vec2f{view.corner() - request_.centre} * scale;
        const auto span  = vec2f{view.pixels() * view.scale} * scale;
        const auto end   = start + span;
        const auto limit = origin + extent;
        const vec2f low{std::max(start.x, origin.x), std::max(start.y, origin.y)};
        const vec2f high{std::min(end.x, limit.x), std::min(end.y, limit.y)};
        if (low.x >= high.x || low.y >= high.y)
            return;
        const auto framebuffer = ImGui::GetIO().DisplayFramebufferScale;
        const vec2f dpi{framebuffer.x, framebuffer.y};
        const gfx::sprite_quad quad{
            .low     = low * dpi,
            .high    = high * dpi,
            .uv_low  = (low - start) / span,
            .uv_high = (high - start) / span
        };
        get_engine().get_renderer().sprites().submit(sheet_, {&quad, 1});
    }

    auto canvas_(
        float32 left, ImVec2 display
    ) -> void {
        const auto& view = request_;
        const vec2f extent{display.x - left, display.y};
        const vec2f origin{left, 0.0F};
        const auto scale_for = [&](vec2i size) {
            return std::min(
                extent.x / static_cast<float32>(size.x), extent.y / static_cast<float32>(size.y)
            );
        };
        const auto scale = scale_for(view.size);
        draw_(origin, extent, scale);
        const auto& io    = ImGui::GetIO();
        const auto cursor = vec2f{io.MousePos.x, io.MousePos.y} - origin;
        if (io.WantCaptureMouse || cursor.x < 0 || cursor.y < 0 || cursor.x >= extent.x ||
            cursor.y >= extent.y)
            return;
        const auto offset = cursor - extent * 0.5F;
        const auto point  = view.centre + vec2i{math::floor(offset / scale)};
        if (io.MouseWheel != 0.0F) {
            const float32 factor = io.MouseWheel > 0 ? 0.65F : 1.55F;
            const auto scaled    = [&](int32 n) {
                return std::clamp(
                    static_cast<int32>(std::lround(static_cast<float32>(n) * factor)),
                    32,
                    world_side
                );
            };
            const vec2i size{scaled(view.size.x), scaled(view.size.y)};
            move_(point - vec2i{math::floor(offset / scale_for(size))}, size);
            return;
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            drag_ = {};
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            drag_ = drag_ + vec2f{io.MouseDelta.x, io.MouseDelta.y} / scale;
            const vec2i delta{drag_};
            drag_ = drag_ - vec2f{delta};
            if (delta != vec2i{})
                move_(view.centre - delta, view.size);
            return;
        }
        if (invalidate_ || revision_ != shown_revision_)
            return;
        if (view.structures && !view.floor && !view.slice_y) {
            for (const auto& dungeon : shown_->dungeons) {
                const auto p = dungeon.entrance;
                if (static_cast<float32>(std::abs(p.x - point.x) + std::abs(p.z - point.y)) *
                        scale >
                    std::max(10.0F, 9.0F * shown_->request.scale * scale))
                    continue;
                ImGui::BeginTooltip();
                ImGui::Text(
                    "Dungeon  %d, %d, %d\n%d floors   Click to inspect",
                    p.x,
                    p.y,
                    p.z,
                    dungeon.floors
                );
                region_details(
                    shown_->relief->get_regions(), sample_at(*shown_->relief, point, view.layer)
                );
                ImGui::EndTooltip();
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                    io.MouseDragMaxDistanceSqr[0] < io.MouseDragThreshold * io.MouseDragThreshold)
                    focus_on_(dungeon);
                return;
            }
        }
        if (view.floor && focus_) {
            ImGui::SetTooltip(
                "X %d   Y %d   Z %d", point.x, focus_->elevations[*view.floor], point.y
            );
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
            ImGui::Text("Region %u   Surface Y %d", static_cast<uint32>(data.region), data.height);
            ImGui::TextUnformatted(name.data(), name.data() + name.size());
            if (!data.surface.is_empty())
                ImGui::TextUnformatted(
                    default_voxel_catalog().materials.get(data.surface.material).name.c_str()
                );
            region_details(shown_->relief->get_regions(), data);
        } else
            ImGui::TextDisabled("Void");
        ImGui::EndTooltip();
    }

    auto shortcut_(
        ImGuiKey key
    ) const -> bool {
        return !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(key, false);
    }

    auto world_() -> void {
        auto& world = args_.world.settings;
        ImGui::SetNextItemWidth(125);
        bool changed = ImGui::InputScalar("Seed", ImGuiDataType_U32, &world.seed);
        ImGui::SameLine();
        if (ImGui::Button("Random seed") || shortcut_(ImGuiKey_R)) {
            world.seed = static_cast<uint32>(random_());
            changed    = true;
        }
        int32 radius = world.region_radius.value_or(2);
        bool all     = !world.region_radius;
        ImGui::SetNextItemWidth(125);
        ImGui::BeginDisabled(all);
        if (ImGui::InputInt("Ring radius", &radius)) {
            world.region_radius = std::clamp(radius, 0, 127);
            changed             = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Checkbox("All", &all)) {
            world.region_radius = all ? std::nullopt : std::optional<int32>{radius};
            changed             = true;
        }
        if (changed && terrain_)
            regenerate_(false);
    }

    auto generation_() -> void {
        ImGui::TextWrapped("Seed and radius apply to this session only.");
        if (ImGui::Button("Reset")) {
            args_.world.settings = initial_;
            terrain_             = args_.world.base();
            regenerate_(false);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(watcher_.retrying());
        if (ImGui::Button("Save settings")) {
            const auto saved =
                game::save_terrain_settings(args_.world.file, *terrain_, default_voxel_catalog());
            if (!saved)
                error_ = saved.error();
            else
                error_.clear();
        }
        ImGui::EndDisabled();
        if (edit_generation(*terrain_))
            regenerate_(false);
    }

    auto floors_() -> void {
        auto& floor       = *request_.floor;
        const int32 count = focus_ ? focus_->floors : 6;
        if (shortcut_(ImGuiKey_PageDown) && floor + 1 < count) {
            ++floor;
            dirty_ = true;
        }
        if (shortcut_(ImGuiKey_PageUp) && floor > 0) {
            --floor;
            dirty_ = true;
        }
        ImGui::TextUnformatted("Floor");
        for (int32 i = 0; i < count; ++i) {
            ImGui::SameLine();
            const char number[]{static_cast<char>('1' + i), 0};
            if (ImGui::RadioButton(number, floor == i)) {
                floor  = i;
                dirty_ = true;
            }
        }
        if (focus_) {
            const auto y = focus_->elevations[floor];
            ImGui::Text(
                "Y %d   Depth %d   Rooms %d", y, focus_->entrance.y - y, focus_->rooms[floor]
            );
            const auto p = focus_->heart;
            ImGui::Text("Heart on %d   (%d, %d, %d)", count, p.x, p.y, p.z);
        } else {
            ImGui::TextWrapped(
                "Each dungeon uses its own floor height. Shorter dungeons are hidden."
            );
        }
        auto& parts = request_.parts;
        dirty_ |= ImGui::Checkbox("Rooms", &parts.rooms);
        ImGui::SameLine(150);
        dirty_ |= ImGui::Checkbox("Corridors", &parts.passages);
        swatch({105, 232, 248});
        dirty_ |= ImGui::Checkbox("Stairs", &parts.stairs);
        ImGui::SameLine(150);
        swatch({255, 174, 55});
        dirty_ |= ImGui::Checkbox("Treasure", &parts.treasure);
        swatch(structure_color(game::dungeon_object));
        dirty_ |= ImGui::Checkbox("Heart", &parts.heart);
    }

    auto layers_() -> void {
        int32 mode = request_.floor ? 1 : request_.slice_y ? 3 : cave_view_ ? 2 : 0;
        ImGui::SetNextItemWidth(200);
        if (ImGui::Combo("View", &mode, "Surface\0Dungeon floors\0Caves\0Custom Y\0")) {
            request_.floor.reset();
            request_.slice_y.reset();
            cave_view_          = mode == 2;
            request_.structures = mode != 2;
            request_.caves      = mode == 2 || mode == 3;
            if (mode == 1)
                request_.floor = 0;
            if (mode == 3)
                request_.slice_y = focus_ ? focus_->elevations[0] : 0;
            dirty_ = true;
        }
        if (mode == 1)
            floors_();
        else {
            if (mode == 3) {
                ImGui::SetNextItemWidth(200);
                if (ImGui::InputInt("Y", &*request_.slice_y, 1, game::dungeon_layout::floor_drop)) {
                    *request_.slice_y = std::clamp(*request_.slice_y, -4096, 4095);
                    dirty_            = true;
                }
            }
            if (mode != 2) {
                dirty_ |= ImGui::Checkbox("Structures", &request_.structures);
                ImGui::SameLine(150);
                dirty_ |= ImGui::Checkbox("Caves", &request_.caves);
            }
            if (mode == 0) {
                const bool table =
                    ImGui::BeginTable("##layers", 2, ImGuiTableFlags_SizingStretchSame);
                for (std::size_t i = 0; i < layer_names.size(); ++i) {
                    const auto layer = static_cast<map_layer>(i);
                    bool select      = shortcut_(static_cast<ImGuiKey>(ImGuiKey_1 + i));
                    if (table) {
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled("%zu", i + 1);
                        ImGui::SameLine();
                        select |= ImGui::Selectable(layer_names[i].data(), request_.layer == layer);
                    }
                    if (select) {
                        request_.layer = layer;
                        dirty_         = true;
                    }
                }
                if (table)
                    ImGui::EndTable();
            }
        }
        dirty_ |= ImGui::Checkbox("Tile grid", &request_.grid);
        if (mode != 1) {
            ImGui::SameLine(150);
            dirty_ |= ImGui::Checkbox("Start", &request_.start);
        }
        if (mode == 0 && shown_ && !invalidate_ && revision_ == shown_revision_ &&
            shown_->request.layer == request_.layer)
            region_legend(*shown_);
    }

    auto map_controls_() -> void {
        layers_();
        ImGui::SeparatorText("Navigation");
        const auto visible = request_.visible_size();
        ImGui::Text(
            "X %d   Z %d   %d x %d", request_.centre.x, request_.centre.y, visible.x, visible.y
        );
        if (ImGui::Button("Overview") || shortcut_(ImGuiKey_Home)) {
            move_({}, vec2i{overview_size(*terrain_, args_.world.settings)});
            focus_.reset();
            request_.floor.reset();
            request_.slice_y.reset();
            request_.structures = true;
            cave_view_          = false;
            request_.caves      = false;
            overview_           = true;
            args_.fit = args_.auto_scale = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("64 x 64 tiles")) {
            focus_.reset();
            move_({}, vec2i{world_side});
        }
        ImGui::TextDisabled("Wheel to zoom, drag to pan");
        dirty_ |= ImGui::Checkbox("Object statistics", &request_.statistics);
        if (shown_ && !invalidate_ && revision_ == shown_revision_) {
            const auto& dungeons = shown_->dungeons;
            if (!dungeons.empty() && request_.structures) {
                ImGui::SeparatorText("Dungeons");
                if (ImGui::Button("Nearest (F)") || shortcut_(ImGuiKey_F)) {
                    const auto dist = [&](const dungeon_info& d) {
                        const auto delta = vec2f{d.centre - request_.centre};
                        return delta.x * delta.x + delta.y * delta.y;
                    };
                    focus_on_(*std::ranges::min_element(dungeons, {}, dist));
                }
                ImGui::SameLine();
                ImGui::TextDisabled("%zu in view", dungeons.size());
                if (ImGui::BeginListBox(
                        "##dungeons", {-1, ImGui::GetTextLineHeightWithSpacing() * 3.5F}
                    )) {
                    ImGuiListClipper clipper;
                    clipper.Begin(static_cast<int32>(dungeons.size()));
                    while (clipper.Step())
                        for (int32 i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                            const auto& d = dungeons[i];
                            const auto p  = d.entrance;
                            const auto label =
                                std::format("{} floors   X {}  Z {}", d.floors, p.x, p.z);
                            if (ImGui::Selectable(label.c_str(), focus_ && focus_->seed == d.seed))
                                focus_on_(d);
                        }
                    ImGui::EndListBox();
                }
            }
            legend_();
        }
    }

    auto controls_(
        float32 width, float32 height
    ) -> void {
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({width, height});
        ImGui::Begin(
            "Atlas",
            nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoSavedSettings
        );
        ImGui::Text("Atlas    %s", file_name_.c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", args_.world.file.string().c_str());
        if (!error_.empty())
            ImGui::TextWrapped("Error: %s", error_.c_str());
        else if (building_ || dirty_)
            ImGui::TextUnformatted("Building map...");
        else
            ImGui::TextDisabled("Revision %u  /  %.0f ms", revision_, duration_);
        world_();
        if (terrain_ && ImGui::BeginTabBar("##tabs")) {
            if (ImGui::BeginTabItem("Map")) {
                map_controls_();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Generation")) {
                generation_();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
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
                    ImGui::Text("%.2f/tile", count / stats.area_tiles);
                }
            }
            if (map.request.statistics) {
                ImGui::Text("Bounds XZ %u   XYZ %u", stats.overlaps, stats.intersections);
                ImGui::Text("Sites rejected %u", stats.rejected);
            }
        }
        if (map.request.floor)
            return;
        if (map.request.layer == map_layer::biomes) {
            ImGui::SeparatorText("Land cover");
            for (std::size_t i = 0; i < stats.biomes.size(); ++i) {
                const auto name = game::biome_name(map.relief->biomes()[i]);
                swatch(biome_color(name));
                ImGui::TextUnformatted(name.data(), name.data() + name.size());
                ImGui::SameLine(180);
                ImGui::Text("%5.1f%%", 100.0 * stats.biomes[i] / std::max(1U, stats.land));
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
    game::world_settings initial_;
    map_request request_;
    bool cave_view_ = request_.caves && !request_.structures && !request_.slice_y;
    std::mt19937 random_{static_cast<uint32>(clock_type::now().time_since_epoch().count())};
    std::optional<dungeon_info> focus_;
    int32 active_scale_    = 0;
    uint32 shown_revision_ = 0;
    bool building_         = false;
    bool cancelled_        = false;
    bool invalidate_       = false;
    std::string file_name_;
    settings_watcher watcher_;
    std::optional<game::terrain_params> terrain_;
    std::optional<map_snapshot> shown_;
    std::unique_ptr<map_builder> builder_;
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
