module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.world;
import vw.world.content;
import vw.gfx;
import vw.testbed.creative;

namespace vw::testbed {

falling_cells_scene::falling_cells_scene(
    testbed_app& stand, const arg_reader& args
)
    : scene{stand}
    , shape_{args.text("--shape").value_or("layer")}
    , idle_{args.flag("--idle")}
    , period_{stand.world().catalog().materials.get(falling_voxel.material).physics.period_ticks} {
    if (shape_ != "layer") {
        formation_ = make_falling_formation(
            shape_ == "mountain" ? falling_shape::mountain : falling_shape::arch
        );
        width_  = formation_->bounds.high.x - formation_->bounds.low.x + 1;
        depth_  = formation_->bounds.high.z - formation_->bounds.low.z + 1;
        height_ = 22;
        cells_  = static_cast<uint32>(formation_->cells.size());
    } else {
        cells_          = args.flag("--large") ? 10000U : args.count("--cells", 1000);
        const auto size = falling_layer_size(cells_);
        if (!size) {
            failed_ = true;
            return;
        }
        width_ = size->x;
        depth_ = size->y;
    }
    if (wide_layer_()) {
        stand.pin_viewer(layer_radius);
    }
    single_drop_     = formation_ || wide_layer_() || args.flag("--single-drop");
    stagger_         = formation_ || wide_layer_() || args.flag("--stagger");
    stress_          = !single_drop_ && !stagger_;
    drop_moves_      = formation_ ?
             formation_->moves_for(static_cast<uint32>(height_)) :
             static_cast<uint64>(height_) * cells_;
    auto& settings   = stand.world().system<ecs::cell_simulation_system>().settings();
    settings.stagger = stagger_;
    if (stress_) {
        const auto pages = static_cast<uint32>(((width_ + 15) / 16) * ((depth_ + 15) / 16) * 4);
        settings.pages_per_tick  = std::max(settings.pages_per_tick, pages);
        settings.moves_per_tick  = std::max(settings.moves_per_tick, cells_);
        settings.checks_per_tick = std::max(settings.checks_per_tick, cells_);
        settings.starts_per_tick = std::max(settings.starts_per_tick, cells_);
    }
}

auto falling_cells_scene::layer_resident_() const -> bool {
    const auto& grid    = stand().grid();
    const auto& planner = stand().world().system<ecs::world_grid_system>().planner();
    const vec3i low{-width_ / 2, floor_, -depth_ / 2};
    const auto high = low + vec3i{width_ - 1, height_ + 1, depth_ - 1};
    for (int32 z = low.z >> 6; z <= (high.z >> 6); ++z) {
        for (int32 x = low.x >> 6; x <= (high.x >> 6); ++x) {
            if (!grid.has_column({x, z})) {
                return false;
            }
            for (int32 y = low.y >> 6; y <= (high.y >> 6); ++y) {
                const vec3i coord{x, y, z};
                if (!planner.is_near(coord) || !planner.is_visible(coord) ||
                    !grid.chunk_known(coord)) {
                    return false;
                }
            }
        }
    }
    return true;
}

auto falling_cells_scene::fill_layer_(
    ecs::world_edit_transaction& edit, int32 y, voxel value
) const -> bool {
    const vec3i low{-width_ / 2, y, -depth_ / 2};
    const vec3i high = low + vec3i{width_ - 1, 0, depth_ - 1};
    return edit.fill_voxels(low, high, value, !value.is_empty()) ==
        static_cast<uint32>(width_ * depth_);
}

auto falling_cells_scene::count_layer_(
    bool full_scan
) const -> uint32 {
    const ecs::world_read_context grid{stand().grid()};
    uint32 count      = 0;
    const auto offset = static_cast<int32>(remaining_moves_ / cells_);
    const bool spread = full_scan || formation_ || (!stress_ && remaining_moves_ > 0);
    const int32 top   = height_ + (formation_ ? formation_->bounds.high.y : 0);
    for (int32 z = 0; z < depth_; ++z) {
        for (int32 x = 0; x < width_; ++x) {
            for (int32 y = spread ? 0 : offset; y <= (spread ? top : offset); ++y) {
                const vec3i at{x - width_ / 2, floor_ + 1 + y, z - depth_ / 2};
                const auto value = grid.matter_at(at);
                count += (formation_ ? value.material == falling_voxel.material :
                                       value == falling_voxel) ?
                    1U :
                    0U;
            }
        }
    }
    return count;
}

auto falling_cells_scene::lift_layer_() -> bool {
    if (count_layer_() != cells_) {
        return false;
    }
    auto edit = stand().grid().begin_edit();
    return edit && fill_layer_(*edit, floor_ + 1, {}) &&
        fill_layer_(*edit, floor_ + 1 + height_, falling_voxel) && edit->commit();
}

auto falling_cells_scene::landed_formation_() const -> bool {
    const ecs::world_read_context grid{stand().grid()};
    const vec3i base{0, floor_ + 1, 0};
    return std::ranges::all_of(formation_->cells, [&](const formation_cell& cell) {
        return grid.matter_at(base + cell.resting_offset()) == cell.value;
    });
}

auto falling_cells_scene::repeat_formation_() -> bool {
    if (!landed_formation_()) {
        return false;
    }
    auto edit = stand().grid().begin_edit();
    if (!edit) {
        return false;
    }
    const vec3i base{0, floor_ + 1, 0};
    for (const auto& cell : formation_->cells) {
        if (!edit->set_voxel(base + cell.resting_offset(), {})) {
            return false;
        }
    }
    return formation_->stage(*edit, base + vec3i{0, height_, 0}) &&
        commit_sleeping(stand().world(), *edit);
}

auto falling_cells_scene::on_world_ready() -> void {
    auto& grid = stand().grid();
    std::optional<int32> highest;
    for (int32 z = 0; z < depth_; ++z) {
        for (int32 x = 0; x < width_; ++x) {
            const int32 wx = x - width_ / 2;
            const int32 wz = z - depth_ / 2;
            if (const auto y = grid.get_surface_voxel_y(wx, wz)) {
                highest = std::max(*y, highest.value_or(*y));
            } else if (wide_layer_()) {
                const auto tops = grid.tops_of({wx >> 6, wz >> 6});
                if (!tops || tops->unresolved().any()) {
                    failed_ = true;
                    return;
                }
            }
        }
    }
    if (!highest || period_ == 0) {
        failed_ = true;
        return;
    }
    floor_               = *highest + (formation_ ? 8 : 4);
    const bool suspended = formation_ || (single_drop_ && !idle_);
    const int32 start    = floor_ + 1 + (suspended ? height_ : 0);
    auto edit            = grid.begin_edit();
    if (!edit || !fill_layer_(*edit, floor_, color_ids::gray[5])) {
        failed_ = true;
        return;
    }
    if (formation_ ? !formation_->stage(*edit, {0, start, 0}) :
                     !fill_layer_(*edit, start, falling_voxel)) {
        failed_ = true;
        return;
    }
    const auto placed = suspended ? commit_sleeping(stand().world(), *edit) : edit->commit();
    if (!placed) {
        failed_ = true;
        return;
    }
    const float32 scale = static_cast<float32>(stand().world_units_per_voxel());
    const vec3f half{
        static_cast<float32>(width_) * 0.5F,
        static_cast<float32>(height_ + 2 + (formation_ ? formation_->bounds.high.y : 0)) * 0.5F,
        static_cast<float32>(depth_) * 0.5F
    };
    const vec3f center{
        (width_ % 2) ? 0.5F : 0.0F,
        static_cast<float32>(floor_) + half.y,
        (depth_ % 2) ? 0.5F : 0.0F
    };
    framing_ = frame_camera(
        center * scale,
        half * scale,
        stand().camera().get_fov(),
        stand().camera().get_aspect_ratio(),
        formation_        ? 10.0F :
            wide_layer_() ? 74.0F :
                            35.0F
    );
    const auto back     = framing_.offset - center * scale;
    const float32 reach = (cells_ == 10000 ? 154.0F : 2.0F * ecs::chunk::size) * scale;
    if (wide_layer_()) {
        const auto axis          = math::normalize(back);
        const float32 tangent    = std::tan(math::radians(stand().camera().get_fov() * 0.5F));
        const float32 horizontal = half.x / stand().camera().get_aspect_ratio();
        float32 distance         = 0.0F;
        for (const float32 y : {-half.y, half.y}) {
            for (const float32 z : {-half.z, half.z}) {
                const float32 along    = y * axis.y + z * axis.z;
                const float32 vertical = std::abs(y * axis.z - z * axis.y);
                distance =
                    std::max(distance, along + 1.05F * std::max(horizontal, vertical) / tangent);
            }
        }
        framing_.offset            = (center + axis * distance) * scale;
        const float32 required_far = math::length(half + axis * distance) * scale;
        stand().pin_viewer(layer_radius, center * scale, required_far);
    } else if (formation_) {
        const auto axis       = math::normalize(back);
        const float32 nearest = half.z * axis.z + half.y * axis.y;
        const float32 extent  = std::max(
            half.x / stand().camera().get_aspect_ratio(), half.y * axis.z + half.z * axis.y
        );
        const float32 tangent = std::tan(math::radians(stand().camera().get_fov() * 0.5F));
        framing_.offset       = (center + axis * (nearest + 1.08F * extent / tangent)) * scale;
    } else if (math::length(back) > reach) {
        framing_.offset = center * scale + math::normalize(back) * reach;
    }
    armed_at_ = stand().world().tick_count() + period_;
}

auto falling_cells_scene::tick(
    float32
) -> void {
    if (!stand().world_ready()) {
        return;
    }
    auto& world       = stand().world();
    const auto& stats = world.system<ecs::cell_simulation_system>().stats();
    const auto now    = world.tick_count();
    missed_           = false;
    step_             = {};
    if (failed_) {
        previous_ = stats;
        return;
    }
    if (!started_) {
        if (now < armed_at_ || stats.ready_pages != 0 ||
            (stand().benching() && now % period_ != 0) || !stand().streaming_settled()) {
            return;
        }
        if (wide_layer_()) {
            if (stand().world_waiting() || stand().renderer().get_stats().occupancy.queued != 0) {
                return;
            }
            if (!layer_resident_()) {
                failed_ = true;
                return;
            }
        }
        baseline_                 = stats;
        previous_                 = stats;
        peaks_                    = {};
        moving_peak_              = 0;
        instances_peak_           = 0;
        instances_at_moving_peak_ = 0;
        started_at_               = now;
        wake_tick_                = 0;
        completion_tick_          = 0;
        started_                  = true;
        next_lift_                = now + (formation_ ? preview_ticks : 0U);
        static_cast<void>(stand().is_bench_ready());
    }
    step_.moves           = stats.moves - previous_.moves;
    step_.pages           = stats.pages - previous_.pages;
    step_.jobs            = stats.jobs - previous_.jobs;
    step_.checks          = stats.checks - previous_.checks;
    step_.starts          = stats.starts - previous_.starts;
    peaks_.moves          = std::max(peaks_.moves, step_.moves);
    peaks_.pages          = std::max(peaks_.pages, step_.pages);
    peaks_.checks         = std::max(peaks_.checks, step_.checks);
    peaks_.starts         = std::max(peaks_.starts, step_.starts);
    peaks_.deferred_pages = std::max(peaks_.deferred_pages, stats.deferred_pages);
    const auto moving     = static_cast<uint64>(stand().grid().moving_cells().size());
    if (moving > moving_peak_) {
        moving_peak_              = moving;
        instances_at_moving_peak_ = 0;
    }
    previous_ = stats;
    if (idle_) {
        return;
    }
    if (step_.moves > 0) {
        if (step_.moves > remaining_moves_ || (stress_ && step_.moves % cells_ != 0)) {
            failed_ = true;
            return;
        }
        remaining_moves_ -= step_.moves;
        expected_step_ = now + period_;
        if (remaining_moves_ == 0) {
            next_lift_ = now + period_ + 1;
        }
    } else if (stress_ && remaining_moves_ > 0 && now >= expected_step_) {
        missed_        = true;
        expected_step_ = now + period_;
    }
    if (single_drop_ && !formation_ && lifts_ && !landed_) {
        const auto started = stats.starts - starts_at_wake_;
        const auto elapsed = now - started_at_ - wake_tick_;
        if (step_.starts) {
            ++ticks_with_starts_;
        }
        if (!last_start_tick_ && started >= cells_) {
            last_start_tick_ = elapsed;
        }
        if (!first_landing_tick_ && moving < started) {
            first_landing_tick_ = elapsed;
        }
    }
    const bool settled = stats.ready_pages == 0 && moving == 0;
    if (single_drop_ && lifts_ && !landed_ && remaining_moves_ == 0 && settled) {
        landed_ = (!formation_ || landed_formation_()) && count_layer_() == cells_;
        failed_ = !landed_;
        if (landed_) {
            completion_tick_ = now - started_at_;
        }
    }
    if (remaining_moves_ == 0 && now >= next_lift_ && (!single_drop_ || lifts_ == 0) &&
        (stress_ || settled)) {
        if (single_drop_) {
            wake_tick_          = now - started_at_;
            starts_at_wake_     = stats.starts;
            ticks_with_starts_  = 0;
            last_start_tick_    = 0;
            first_landing_tick_ = 0;
            const vec3i low{-width_ / 2, floor_ + 1 + height_, -depth_ / 2};
            const int32 top = formation_ ? formation_->bounds.high.y : 0;
            stand().grid().wake_cells(low, low + vec3i{width_ - 1, top, depth_ - 1});
        } else if (!lift_layer_()) {
            failed_ = true;
            return;
        }
        remaining_moves_ = drop_moves_;
        expected_step_   = now + period_ - now % period_;
        ++lifts_;
    }
}

auto falling_cells_scene::on_bench_sample() -> void {
    ++samples_;
    const uint64 instances = stand().renderer().get_particle_stats().cells;
    instances_peak_        = std::max(instances_peak_, instances);
    if (moving_peak_ && stand().grid().moving_cells().size() == moving_peak_) {
        instances_at_moving_peak_ = std::max(instances_at_moving_peak_, instances);
    }
    measured_.moves += step_.moves;
    measured_.pages += step_.pages;
    measured_.jobs += step_.jobs;
    measured_.checks += step_.checks;
    measured_.starts += step_.starts;
    deferred_peak_ = std::max(deferred_peak_, static_cast<uint64>(previous_.deferred_pages));
    loading_frames_ += stand().world_waiting() ? 1U : 0U;
    if (step_.moves > 0) {
        ++motion_steps_;
        smallest_step_ = motion_steps_ == 1 ? step_.moves : std::min(smallest_step_, step_.moves);
        largest_step_  = std::max(largest_step_, step_.moves);
    }
    const auto& world = stand().world();
    missed_steps_ += missed_ ? 1U : 0U;
    const auto meshes = stand().renderer().get_mesh_backlog();
    const auto& grid  = world.system<ecs::world_grid_system>().get_stats();
    mesh_lag_ +=
        !meshes.waiting.empty() || !meshes.meshing.empty() || !meshes.writing.empty() ? 1U : 0U;
    light_lag_ += grid.light_backlog > 0 || grid.light_waiting > 0 ? 1U : 0U;
}

auto falling_cells_scene::collect_report(
    gfx::report& out
) const -> void {
    const auto& settings = stand().world().system<ecs::cell_simulation_system>().settings();
    auto& report         = out.section(name());
    const uint64 count   = count_layer_(!stress_);
    const uint64 completed =
        single_drop_ ? static_cast<uint64>(landed_) : lifts_ - (remaining_moves_ ? 1U : 0U);
    if (!formation_) {
        report.value("layer_width", static_cast<int64>(width_))
            .value("layer_depth", static_cast<int64>(depth_))
            .value("layer_resident", layer_resident_());
    }
    if (single_drop_) {
        if (!formation_) {
            report.value("ticks_with_starts", ticks_with_starts_)
                .value("last_start_tick", last_start_tick_)
                .value("first_landing_tick", first_landing_tick_)
                .value(
                    "all_started_before_first_landing",
                    last_start_tick_ != 0 && last_start_tick_ < first_landing_tick_
                );
        }
        report.value("preview_ticks", formation_ ? preview_ticks : 0U)
            .value("wake_tick", wake_tick_)
            .value("completion_tick", completion_tick_)
            .value("drop_ticks", landed_ ? completion_tick_ - wake_tick_ : 0U)
            .value(
                "complete",
                landed_ && !failed_ && count == cells_ && (!formation_ || landed_formation_())
            );
    }
    report.value("ready", started_ && !failed_)
        .value("shape", shape_)
        .value("idle", idle_)
        .value("single_drop", single_drop_)
        .value("stagger", stagger_)
        .value("stress", stress_)
        .value("target_cells", static_cast<uint64>(cells_))
        .value("target_moves", drop_moves_)
        .value("pages_per_tick", static_cast<uint64>(settings.pages_per_tick))
        .value("checks_per_tick", static_cast<uint64>(settings.checks_per_tick))
        .value("starts_per_tick", static_cast<uint64>(settings.starts_per_tick))
        .value("moves_per_tick", static_cast<uint64>(settings.moves_per_tick))
        .value("layer_cells", count)
        .value("mass_conserved", count == cells_)
        .value("drop_height", static_cast<int64>(height_))
        .value("period_ticks", static_cast<uint64>(period_))
        .value("lifts_including_warmup", lifts_)
        .value("checks_including_warmup", previous_.checks - baseline_.checks)
        .value("starts_including_warmup", previous_.starts - baseline_.starts)
        .value("moves_including_warmup", previous_.moves - baseline_.moves)
        .value("pages_including_warmup", previous_.pages - baseline_.pages)
        .value("jobs_including_warmup", previous_.jobs - baseline_.jobs)
        .value("late_moves", previous_.late_moves - baseline_.late_moves)
        .value("checks_peak", peaks_.checks)
        .value("starts_peak", peaks_.starts)
        .value("pages_peak", peaks_.pages)
        .value("moves_peak", peaks_.moves)
        .value("moving_cells_peak", moving_peak_)
        .value("instances_peak", instances_peak_)
        .value("instances_at_moving_peak", instances_at_moving_peak_)
        .value("deferred_peak_including_warmup", static_cast<uint64>(peaks_.deferred_pages))
        .value("remaining_moves", remaining_moves_)
        .value("completed_drops", completed)
        .value("moving_cells", static_cast<uint64>(stand().grid().moving_cells().size()))
        .value("instances", static_cast<uint64>(stand().renderer().get_particle_stats().cells))
        .value("samples", samples_)
        .value("steps", motion_steps_)
        .value("checks", measured_.checks)
        .value("starts", measured_.starts)
        .value("moves", measured_.moves)
        .value("min_moves_per_step", smallest_step_)
        .value("max_moves_per_step", largest_step_)
        .value("missed_steps", missed_steps_)
        .value("pages", measured_.pages)
        .value("jobs", measured_.jobs)
        .value("deferred_peak", deferred_peak_)
        .value("frames_loading", loading_frames_)
        .value("frames_waiting_mesh", mesh_lag_)
        .value("frames_waiting_light", light_lag_);
}

auto falling_cells_scene::ui() -> void {
    if (failed_) {
        ImGui::TextUnformatted(
            formation_ ? "Could not keep the falling shape intact." :
                         "Could not keep a full falling layer."
        );
        return;
    }
    const auto& limits = stand().world().system<ecs::cell_simulation_system>().settings();
    ImGui::Text("Per tick  %u checks, %u starts", limits.checks_per_tick, limits.starts_per_tick);
    ImGui::Text("          %u pages, %u moves", limits.pages_per_tick, limits.moves_per_tick);
    ImGui::Text("%u pages ready, %u waiting", previous_.ready_pages, previous_.deferred_pages);
    if (single_drop_) {
        ImGui::Text("%s, %u cells", shape_.data(), cells_);
        if (!lifts_) {
            ImGui::TextUnformatted(idle_ ? "Idle" : "Suspended");
        } else if (landed_) {
            ImGui::Text(
                "Landed in %llu ticks",
                static_cast<unsigned long long>(completion_tick_ - wake_tick_)
            );
            if (formation_ && !stand().benching() && ImGui::Button("Repeat collapse")) {
                if (!repeat_formation_()) {
                    failed_ = true;
                    return;
                }
                started_  = false;
                landed_   = false;
                lifts_    = 0;
                armed_at_ = stand().world().tick_count() + period_;
            }
        } else {
            ImGui::Text("%zu moving", stand().grid().moving_cells().size());
        }
        return;
    }
    ImGui::Text(
        "%u cells, %.1f voxels above rest", cells_, static_cast<float64>(remaining_moves_) / cells_
    );
    ImGui::TextUnformatted(stagger_ ? "Staggered starts" : "Synchronized starts");
}

}  // namespace vw::testbed
