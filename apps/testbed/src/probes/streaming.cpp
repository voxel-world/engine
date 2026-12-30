module vw.testbed;

import std;
import vw.core;
import vw.world;
import vw.game.worldgen;
import vw.gfx;

namespace vw::testbed {

auto streaming_probe::observe(
    const gfx::renderer& renderer,
    ecs::world& world,
    const gfx::camera& camera,
    const game::relief_noise& terrain,
    uint32 view_distance
) -> void {
    const auto& system = world.system<ecs::world_grid_system>();
    const auto* grid   = system.grid();
    last_              = grid ?
                     look_(renderer, *grid, system.planner(), camera, terrain, view_distance) :
                     streaming_holes{};
}

auto streaming_probe::record(
    const gfx::renderer& renderer, const gfx::camera& camera, bool waiting
) -> void {
    const auto now = std::chrono::steady_clock::now();
    if (!first_frame_) {
        first_frame_ = now;
    }
    last_frame_ = now;

    const vec3f eye = camera.get_position();
    if (last_eye_) {
        travelled_ += static_cast<float64>(math::length(eye - *last_eye_));
    }
    last_eye_ = eye;

    ++frames_;
    missing_columns_.add(last_.missing_columns);
    unwritten_chunks_.add(last_.unwritten_chunks);
    unplaced_chunks_.add(last_.unplaced_chunks);
    frames_waiting_ += waiting ? 1U : 0U;
    if (last_.near_holes > 0 && !waiting) {
        ++frames_near_holed_without_wait_;
    }
    if (last_.nearest_columns && !waiting) {
        ++frames_holed_without_wait_;
        nearest_without_wait_ = std::min(
            nearest_without_wait_.value_or(*last_.nearest_columns), *last_.nearest_columns
        );
    }
    if (last_.nearest_columns) {
        ++frames_holed_;
        nearest_sum_ += static_cast<float64>(*last_.nearest_columns);
        nearest_columns_ =
            std::min(nearest_columns_.value_or(*last_.nearest_columns), *last_.nearest_columns);
    }

    const auto& buffers  = renderer.get_stats().combined_buffers;
    meshes_written_peak_ = std::max(
        meshes_written_peak_, static_cast<uint64>(buffers.meshes_placed) + buffers.meshes_rewritten
    );
    if (frames_ == 1) {
        first_placed_    = buffers.meshes_placed;
        first_rewritten_ = buffers.meshes_rewritten;
    }
    meshes_placed_ += buffers.meshes_placed;
    meshes_rewritten_ += buffers.meshes_rewritten;
    write_ms_ += static_cast<float64>(buffers.timing.meshes_ms);
}

auto streaming_probe::look_(
    const gfx::renderer& renderer,
    const ecs::world_grid& grid,
    const ecs::residency_planner& planner,
    const gfx::camera& camera,
    const game::relief_noise& terrain,
    uint32 view_distance
) -> streaming_holes {
    const gfx::mesh_backlog backlog = renderer.get_mesh_backlog();
    queued_.clear();
    queued_.insert(queued_.end(), backlog.waiting.begin(), backlog.waiting.end());
    queued_.insert(queued_.end(), backlog.meshing.begin(), backlog.meshing.end());
    queued_.insert(queued_.end(), backlog.writing.begin(), backlog.writing.end());
    std::sort(queued_.begin(), queued_.end());

    const int32 scale          = grid.world_units_per_voxel();
    const float32 column_units = static_cast<float32>(ecs::chunk::size * scale);
    const vec3f eye            = camera.get_position();
    const float32 reach        = camera.get_far();
    const auto& sight          = camera.get_frustum();
    const auto radius          = static_cast<int32>(view_distance);

    const vec2i centre{
        static_cast<int32>(std::floor(eye.x / column_units)),
        static_cast<int32>(std::floor(eye.z / column_units)),
    };

    streaming_holes holes;
    const auto note = [&holes, column_units](float32 distance) {
        const float32 columns = distance / column_units;
        holes.nearest_columns = std::min(holes.nearest_columns.value_or(columns), columns);
    };

    for (int32 dz = -radius; dz <= radius; ++dz) {
        for (int32 dx = -radius; dx <= radius; ++dx) {
            const vec2i column{centre.x + dx, centre.y + dz};
            const float32 low_x = static_cast<float32>(column.x) * column_units;
            const float32 low_z = static_cast<float32>(column.y) * column_units;
            const float32 off_x = std::max({low_x - eye.x, 0.0f, eye.x - (low_x + column_units)});
            const float32 off_z = std::max({low_z - eye.z, 0.0f, eye.z - (low_z + column_units)});
            const float32 apart = std::sqrt((off_x * off_x) + (off_z * off_z));
            if (apart > reach) {
                continue;
            }

            if (!grid.has_column(column)) {
                const int32 half   = ecs::chunk::size / 2;
                const auto surface = terrain.surface_height_at(
                    (column.x * ecs::chunk::size) + half, (column.y * ecs::chunk::size) + half
                );
                if (!surface) {
                    continue;
                }
                const spatial::aabb box{
                    .min =
                        {low_x, static_cast<float32>((*surface - ecs::chunk::size) * scale), low_z},
                    .max = {
                        low_x + column_units,
                        static_cast<float32>((*surface + 1) * scale),
                        low_z + column_units
                    },
                };
                if (sight.intersects(box)) {
                    ++holes.missing_columns;
                    note(apart);
                }
                continue;
            }

            const auto eye_level = static_cast<int32>(std::floor(eye.y / column_units));
            for (int32 level = eye_level - radius; level <= eye_level + radius; ++level) {
                const vec3i chunk{column.x, level, column.y};
                if (!planner.is_visible(chunk) ||
                    grid.chunk_kind(chunk) != ecs::world_chunk_kind::unknown) {
                    continue;
                }
                const float32 low_y = static_cast<float32>(level) * column_units;
                const spatial::aabb box{
                    .min = {low_x, low_y, low_z},
                    .max = {low_x + column_units, low_y + column_units, low_z + column_units},
                };
                if (sight.intersects(box)) {
                    ++holes.unplaced_chunks;
                    holes.near_holes += planner.is_near(chunk) ? 1U : 0U;
                    note(apart);
                }
            }

            for (const int32 level : grid.column_levels(column)) {
                const auto* held = grid.find_chunk(vec3i{column.x, level, column.y});
                if (held == nullptr || !held->is_drawn()) {
                    continue;
                }
                const ecs::entity ent = held->get_entity();
                const bool queued     = std::binary_search(queued_.begin(), queued_.end(), ent);
                if (renderer.holds_mesh(ent) || !queued) {
                    continue;
                }
                const float32 low_y = static_cast<float32>(level) * column_units;
                const spatial::aabb box{
                    .min = {low_x, low_y, low_z},
                    .max = {low_x + column_units, low_y + column_units, low_z + column_units},
                };
                if (sight.intersects(box)) {
                    ++holes.unwritten_chunks;
                    holes.near_holes += planner.is_near({column.x, level, column.y}) ? 1U : 0U;
                    note(apart);
                }
            }
        }
    }

    return holes;
}

auto streaming_probe::collect_report(
    gfx::report& out
) const -> void {
    if (!wanted_) {
        return;
    }

    auto& section = out.section("streaming");
    section.value("frames", frames_).value("frames_with_holes", frames_holed_);
    if (frames_ == 0) {
        return;
    }

    const auto frames = static_cast<float64>(frames_);
    const auto mean   = [frames](const tally& counted) -> float64 {
        return static_cast<float64>(counted.sum) / frames;
    };
    const float64 seconds =
        first_frame_ ? std::chrono::duration<float64>(last_frame_ - *first_frame_).count() : 0.0;
    const auto written = static_cast<float64>(meshes_placed_ + meshes_rewritten_);

    const uint64 without_wait = frames_ - frames_waiting_;
    section.value("frames_waiting", frames_waiting_)
        .value("frames_without_wait", without_wait)
        .value("frames_with_holes_without_wait", frames_holed_without_wait_)
        .value("frames_with_near_holes_without_wait", frames_near_holed_without_wait_)
        .value("frames_with_holes_percent", 100.0 * static_cast<float64>(frames_holed_) / frames, 1)
        .value("frames_waiting_percent", 100.0 * static_cast<float64>(frames_waiting_) / frames, 1);
    if (without_wait != 0) {
        const auto active = static_cast<float64>(without_wait);
        section
            .value(
                "frames_with_holes_without_wait_percent",
                100.0 * static_cast<float64>(frames_holed_without_wait_) / active,
                1
            )
            .value(
                "frames_with_near_holes_without_wait_percent",
                100.0 * static_cast<float64>(frames_near_holed_without_wait_) / active,
                1
            );
    }
    if (nearest_without_wait_) {
        section.value(
            "nearest_hole_without_wait_columns", static_cast<float64>(*nearest_without_wait_), 2
        );
    }
    if (nearest_columns_) {
        section.value("nearest_hole_columns", static_cast<float64>(*nearest_columns_), 2)
            .value(
                "nearest_hole_columns_mean", nearest_sum_ / static_cast<float64>(frames_holed_), 2
            );
    }
    section.value("missing_columns_per_frame", mean(missing_columns_), 2)
        .value("missing_columns_peak", missing_columns_.peak)
        .value("unwritten_chunks_per_frame", mean(unwritten_chunks_), 2)
        .value("unwritten_chunks_peak", unwritten_chunks_.peak)
        .value("unplaced_chunks_per_frame", mean(unplaced_chunks_), 2)
        .value("unplaced_chunks_peak", unplaced_chunks_.peak)
        .value("seconds", seconds, 6)
        .value("meshes_placed", meshes_placed_)
        .value("meshes_rewritten", meshes_rewritten_)
        .value("meshes_written_peak", meshes_written_peak_)
        .value("write_ms_per_frame", write_ms_ / frames, 3);
    if (written > 0.0) {
        section.value("write_us_per_mesh", 1000.0 * write_ms_ / written, 1);
    }
    if (seconds > 0.0) {
        section.value("units_per_second", travelled_ / seconds, 0)
            .value(
                "meshes_placed_per_second",
                static_cast<float64>(meshes_placed_ - first_placed_) / seconds,
                0
            )
            .value(
                "meshes_rewritten_per_second",
                static_cast<float64>(meshes_rewritten_ - first_rewritten_) / seconds,
                0
            );
    }
}

}  // namespace vw::testbed
