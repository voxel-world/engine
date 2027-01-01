module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.world;
import vw.gfx;
import vw.testbed.creative;

namespace vw::testbed {

falling_cells_scene::falling_cells_scene(
    testbed_app& stand, const arg_reader& args
)
    : scene{stand}
    , shape_{args.text("--shape").value_or("layer")}
    , idle_{args.flag("--idle")}
    , single_drop_{shape_ != "layer" || args.flag("--single-drop")}
    , stagger_{shape_ != "layer" || args.flag("--stagger")}
    , period_{stand.world().catalog().materials.get(falling_voxel.material).physics.period_ticks} {
    if (shape_ != "layer") {
        formation_ = make_falling_formation(
            shape_ == "mountain" ? falling_shape::mountain : falling_shape::arch
        );
        width_  = formation_->bounds.high.x - formation_->bounds.low.x + 1;
        depth_  = formation_->bounds.high.z - formation_->bounds.low.z + 1;
        height_ = 22;
        cells_  = static_cast<uint32>(formation_->cells.size());
    } else if (args.flag("--large") || args.count("--cells", 1000) == 10000) {
        width_ = 100;
        depth_ = 100;
        cells_ = 10000;
    }
    drop_moves_             = formation_ ?
                    formation_->moves_for(static_cast<uint32>(height_)) :
                    static_cast<uint64>(height_) * cells_;
    auto& settings          = stand.world().system<ecs::cell_simulation_system>().settings();
    settings.stagger        = stagger_;
    const auto pages        = static_cast<uint32>(((width_ + 15) / 16) * ((depth_ + 15) / 16) * 4);
    const auto levels       = formation_ ?
              static_cast<uint32>((height_ + formation_->bounds.high.y + 15) / 8) :
              (stagger_ ? 2U : 1U);
    settings.pages_per_tick = std::max(settings.pages_per_tick, pages * levels);
    settings.moves_per_tick = std::max(settings.moves_per_tick, cells_);
}

auto falling_cells_scene::fill_layer_(
    ecs::world_edit_transaction& edit, int32 y, voxel value
) const -> bool {
    const vec3i low{-width_ / 2, y, -depth_ / 2};
    const vec3i high = low + vec3i{width_ - 1, 0, depth_ - 1};
    return edit.fill_voxels(low, high, value, !value.is_empty()) ==
        static_cast<uint32>(width_ * depth_);
}

auto falling_cells_scene::count_layer_() const -> uint32 {
    const ecs::world_read_context grid{stand().grid()};
    uint32 count      = 0;
    const auto offset = static_cast<int32>(remaining_moves_ / cells_);
    const bool spread = formation_ || (stagger_ && remaining_moves_ > 0);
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
            if (const auto y = grid.get_surface_voxel_y(x - width_ / 2, z - depth_ / 2)) {
                highest = std::max(*y, highest.value_or(*y));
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
        formation_ ? 10.0F : 35.0F
    );
    const auto back     = framing_.offset - center * scale;
    const float32 reach = (cells_ == 10000 ? 154.0F : 2.0F * ecs::chunk::size) * scale;
    if (formation_) {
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
    if (failed_) {
        previous_ = stats;
        moves_    = 0;
        pages_    = 0;
        jobs_     = 0;
        return;
    }
    if (!started_) {
        if (now < armed_at_ || stats.ready_pages != 0 ||
            (stand().benching() && now % period_ != 0) || !stand().streaming_settled()) {
            return;
        }
        previous_  = stats;
        started_   = true;
        next_lift_ = now + (formation_ ? preview_ticks : 0U);
        static_cast<void>(stand().is_bench_ready());
    }
    moves_    = stats.moves - previous_.moves;
    pages_    = stats.pages - previous_.pages;
    jobs_     = stats.jobs - previous_.jobs;
    previous_ = stats;
    if (idle_) {
        return;
    }
    if (moves_ > 0) {
        if (moves_ > remaining_moves_ || (!stagger_ && moves_ % cells_ != 0)) {
            failed_ = true;
            return;
        }
        remaining_moves_ -= moves_;
        expected_step_ = now + period_;
        if (remaining_moves_ == 0) {
            next_lift_ = now + period_ + 1;
        }
    } else if (!stagger_ && remaining_moves_ > 0 && now >= expected_step_) {
        missed_        = true;
        expected_step_ = now + period_;
    }
    if (formation_ && lifts_ && !landed_ && !remaining_moves_ && !stats.ready_pages &&
        stand().grid().moving_cells().empty()) {
        landed_ = landed_formation_() && count_layer_() == cells_;
        failed_ = !landed_;
    }
    if (remaining_moves_ == 0 && now >= next_lift_ && (!single_drop_ || lifts_ == 0)) {
        if (single_drop_) {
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
    measured_moves_ += moves_;
    measured_pages_ += pages_;
    measured_jobs_ += jobs_;
    deferred_peak_ = std::max(deferred_peak_, static_cast<uint64>(previous_.deferred_pages));
    loading_frames_ += stand().world_waiting() ? 1U : 0U;
    if (moves_ > 0) {
        ++motion_steps_;
        smallest_step_ = motion_steps_ == 1 ? moves_ : std::min(smallest_step_, moves_);
        largest_step_  = std::max(largest_step_, moves_);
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
    const uint64 count   = count_layer_();
    const uint64 completed =
        formation_ ? static_cast<uint64>(landed_) : lifts_ - (remaining_moves_ ? 1U : 0U);
    if (formation_) {
        report.value("shape", shape_)
            .value("preview_ticks", preview_ticks)
            .value("target_moves", drop_moves_)
            .value("moves_including_warmup", lifts_ * drop_moves_ - remaining_moves_)
            .value("mass_conserved", count == cells_)
            .value("complete", landed_ && !failed_ && count == cells_ && landed_formation_());
    }
    report.value("ready", started_ && !failed_)
        .value("idle", idle_)
        .value("single_drop", single_drop_)
        .value("stagger", stagger_)
        .value("target_cells", static_cast<uint64>(cells_))
        .value("pages_per_tick", static_cast<uint64>(settings.pages_per_tick))
        .value("moves_per_tick", static_cast<uint64>(settings.moves_per_tick))
        .value("layer_cells", count)
        .value("drop_height", static_cast<int64>(height_))
        .value("period_ticks", static_cast<uint64>(period_))
        .value("lifts_including_warmup", lifts_)
        .value("remaining_moves", remaining_moves_)
        .value("completed_drops", completed)
        .value("moving_cells", static_cast<uint64>(stand().grid().moving_cells().size()))
        .value("instances", static_cast<uint64>(stand().renderer().get_particle_stats().cells))
        .value("samples", samples_)
        .value("steps", motion_steps_)
        .value("moves", measured_moves_)
        .value("min_moves_per_step", smallest_step_)
        .value("max_moves_per_step", largest_step_)
        .value("missed_steps", missed_steps_)
        .value("pages", measured_pages_)
        .value("jobs", measured_jobs_)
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
    if (formation_) {
        ImGui::Text("%s, %u cells", shape_.data(), cells_);
        if (!lifts_) {
            ImGui::TextUnformatted("Suspended");
        } else if (landed_) {
            if (!stand().benching() && ImGui::Button("Repeat collapse")) {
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
    ImGui::Text("%u pages ready, %u deferred", previous_.ready_pages, previous_.deferred_pages);
}

}  // namespace vw::testbed
