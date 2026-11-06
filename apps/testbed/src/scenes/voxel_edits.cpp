module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.gfx;

namespace vw::testbed {

voxel_edits_scene::voxel_edits_scene(
    testbed_app& stand, const arg_reader& args
)
    : scene{stand}
    , per_frame_{args.integer("--voxels-per-frame", 1)}
    , build_known_air_{args.flag("--build-known-air")} {}

auto voxel_edits_scene::default_camera() const -> camera_hint {
    return framing_.value_or(camera_hint{});
}

auto voxel_edits_scene::choose_top_() -> bool {
    if (build_known_air_) {
        int32 highest = std::numeric_limits<int32>::min();
        for (int32 x = -1; x <= 0; ++x) {
            for (int32 z = -1; z <= 0; ++z) {
                if (!stand().grid().has_column({x, z})) {
                    return false;
                }
                const auto levels = stand().grid().column_levels({x, z});
                if (levels.empty()) {
                    return false;
                }
                highest = std::max(highest, *std::ranges::max_element(levels));
            }
        }
        top_voxel_             = ((highest + 2) * ecs::chunk::size) + side - 1;
        initial_target_chunks_ = target_chunk_count_();
        return initial_target_chunks_ == 0;
    }
    const auto surface = stand().grid().get_surface_voxel_y(0, 0);
    if (!surface) {
        return false;
    }
    top_voxel_ = *surface;
    return true;
}

auto voxel_edits_scene::target_chunk_count_() const -> uint64 {
    uint64 count = 0;
    for (int32 x = -1; x <= 0; ++x) {
        for (int32 z = -1; z <= 0; ++z) {
            count += stand().grid().find_chunk({x, top_voxel_ >> 6, z}) != nullptr ? 1U : 0U;
        }
    }
    return count;
}

auto voxel_edits_scene::on_world_ready() -> void {
    target_ready_ = choose_top_();
    if (!target_ready_) {
        if (build_known_air_) {
            ++build_failures_;
            build_failed_ = true;
        }
        return;
    }
    const float32 scale = static_cast<float32>(stand().world_units_per_voxel());
    const float32 half  = static_cast<float32>(side) * 0.5F * scale;
    const vec3f center{0.0F, (static_cast<float32>(top_voxel_) + 1.0F) * scale - half, 0.0F};
    framing_ = frame_camera(
        center,
        {half, half, half},
        stand().camera().get_fov(),
        stand().camera().get_aspect_ratio(),
        80.0F
    );
    build_arming_ = build_known_air_;
}

auto voxel_edits_scene::start_() -> void {
    if (!target_ready_) {
        return;
    }
    if (build_known_air_) {
        for (int32 x = -1; x <= 0; ++x) {
            for (int32 z = -1; z <= 0; ++z) {
                if (!stand().grid().has_column({x, z})) {
                    ++build_failures_;
                    build_failed_ = true;
                    return;
                }
            }
        }
        if (target_chunk_count_() != 0) {
            ++build_failures_;
            build_failed_ = true;
            return;
        }
    }
    started_ = true;

    mesh_base_ = stand().renderer().get_mesh_pool().get_gen_stats().chunks;
}

auto voxel_edits_scene::tick(
    float32
) -> void {
    if (!stand().is_bench_ready()) {
        return;
    }
    if (build_failed_) {
        return;
    }
    if (build_arming_) {
        build_arming_ = false;
        return;
    }

    if (!started_) {
        start_();
        if (!started_) {
            return;
        }
    }

    const int32 scale = stand().world_units_per_voxel();

    for (int32 done = 0; done < per_frame_ && cursor_ < cells; ++cursor_) {
        const int32 x     = (cursor_ % side) - (side / 2);
        const int32 z     = ((cursor_ / side) % side) - (side / 2);
        const int32 layer = cursor_ / (side * side);
        const int32 y     = build_known_air_ ? top_voxel_ - (side - 1) + layer : top_voxel_ - layer;

        if (build_known_air_) {
            auto edit = stand().grid().begin_edit();
            if (!edit || !edit->set_voxel({x, y, z}, voxels::gray[8]) || !edit->commit()) {
                ++build_failures_;
                build_failed_ = true;
                return;
            }
            ++edits_;
            ++done;
            continue;
        }

        const vec3i at{x * scale, y * scale, z * scale};

        if (stand().grid().get_voxel(at).is_empty()) {
            continue;
        }

        stand().grid().set_voxel(at, voxels::air);
        ++edits_;
        ++done;
    }
}

auto voxel_edits_scene::collect_report(
    gfx::report& out
) const -> void {
    if (build_known_air_) {
        const auto meshed =
            started_ ? stand().renderer().get_mesh_pool().get_gen_stats().chunks - mesh_base_ : 0;
        out.section(name())
            .value("voxels_built", edits_)
            .value("build_failures", build_failures_)
            .value("initial_target_chunks", initial_target_chunks_)
            .value("created_target_chunks", target_ready_ ? target_chunk_count_() : 0)
            .value("chunk_meshes", meshed)
            .value("box_side", static_cast<int64>(side))
            .value("voxels_per_frame", static_cast<int64>(per_frame_))
            .value("target_top", static_cast<int64>(top_voxel_))
            .value("cursor", static_cast<int64>(cursor_))
            .value("cells", static_cast<int64>(cells));
        return;
    }
    if (!started_ || edits_ == 0) {
        return;
    }

    const auto meshed = stand().renderer().get_mesh_pool().get_gen_stats().chunks - mesh_base_;

    const auto per = [this](uint64 n) -> float64 {
        return static_cast<float64>(n) / static_cast<float64>(edits_);
    };

    out.section(name())
        .value("voxels_removed", edits_)
        .value("chunk_meshes", meshed)
        .value("meshes_per_edit", per(meshed), 2)
        .value("box_side", static_cast<int64>(side))
        .value("voxels_per_frame", static_cast<int64>(per_frame_))
        .value("cursor", static_cast<int64>(cursor_))
        .value("cells", static_cast<int64>(cells));
}

auto voxel_edits_scene::ui() -> void {
    if (build_known_air_) {
        ImGui::Text(
            "voxel-edits: %llu voxels built, %llu failures, cursor %d of %d",
            static_cast<unsigned long long>(edits_),
            static_cast<unsigned long long>(build_failures_),
            cursor_,
            cells
        );
        return;
    }
    ImGui::Text(
        "voxel-edits: %llu voxels removed, cursor %d of %d",
        static_cast<unsigned long long>(edits_),
        cursor_,
        cells
    );
}

}  // namespace vw::testbed
