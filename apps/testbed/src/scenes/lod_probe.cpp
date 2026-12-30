module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

namespace vw::testbed {

namespace {
constexpr float32 lift            = 2600.0f;
constexpr float32 gap_of_spans    = 1.25f;
constexpr int32 columns_per_chunk = 1;
}  // namespace

lod_probe_scene::lod_probe_scene(
    testbed_app& stand, const arg_reader& args
)
    : scene{stand}, coarsest_{std::clamp(args.integer("--coarsest", 4), 1, 8)} {
    span_ = std::max(coarsest_, 1);
}

auto lod_probe_scene::default_camera() const -> camera_hint {
    return framing_.value_or(camera_hint{});
}

auto lod_probe_scene::build_step_(
    int32 voxels_per_cell, float32 offset_x
) -> step {
    const auto started = std::chrono::steady_clock::now();

    auto& world = stand().world();

    const int32 units_per_cell = stand().world_units_per_voxel() * voxels_per_cell;
    const int32 columns        = std::max(span_ / voxels_per_cell, columns_per_chunk);

    auto& models = world.system<ecs::model_system>();
    std::unordered_map<vec3i, ecs::chunk_data> chunks;

    for (int32 cx = 0; cx < columns; ++cx) {
        for (int32 cz = 0; cz < columns; ++cz) {
            ecs::terrain_context ctx{
                .cx              = cx,
                .cz              = cz,
                .voxels_per_cell = voxels_per_cell,
            };

            stand().terrain().build_column(ctx);

            for (auto& draft : ctx.chunks) {
                auto data = std::move(draft).publish(models.store()).value();
                chunks.emplace(data.coord, std::move(data));
            }
        }
    }

    for (auto& [coord, data] : chunks) {
        for (const auto face : spatial::cube::faces) {
            const auto neighbor = chunks.find(coord + spatial::cube::normal_offset(face));
            if (neighbor != chunks.end()) {
                data.volume->set_boundary_slice(
                    face,
                    neighbor->second.volume->read_voxels(),
                    world.catalog().materials.swaying()
                );
            }
        }
    }

    step made{.voxels_per_cell = voxels_per_cell, .columns = columns * columns};

    for (auto& [coord, data] : chunks) {
        const auto ent =
            world.create()
                .with<ecs::transform_component>()
                .with<ecs::spatial_component>()
                .with<ecs::model_component>()
                .with(ecs::world_grid_component{data.volume})
                .with<ecs::lod_component>()
                .get_entity();

        models.adopt(ent, std::move(data.owner)).value();

        const auto side  = static_cast<float32>(cells_per_chunk * units_per_cell);
        const auto scale = static_cast<float32>(units_per_cell);

        world.edit<ecs::transform_component>(ent).set_position(
            {(static_cast<float32>(coord.x) * side) + offset_x,
             (static_cast<float32>(coord.y) * side) + lift,
             static_cast<float32>(coord.z) * side}
        );
        world.edit<ecs::transform_component>(ent).set_scale({scale, scale, scale});

        const vec3f low{
            static_cast<float32>(coord.x) * side + offset_x,
            static_cast<float32>(coord.y) * side + lift,
            static_cast<float32>(coord.z) * side
        };
        const vec3f high = low + vec3f{side, side, side};
        bounds_low_      = {
            std::min(bounds_low_.x, low.x),
            std::min(bounds_low_.y, low.y),
            std::min(bounds_low_.z, low.z)
        };
        bounds_high_ = {
            std::max(bounds_high_.x, high.x),
            std::max(bounds_high_.y, high.y),
            std::max(bounds_high_.z, high.z)
        };

        ++made.chunks;
    }

    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - started
    );
    made.build_ms = static_cast<float32>(elapsed.count()) / 1000.0f;

    return made;
}

auto lod_probe_scene::place_() -> void {
    if (placed_) {
        return;
    }

    const auto reach =
        static_cast<float32>(span_ * cells_per_chunk * stand().world_units_per_voxel());

    float32 offset_x = 0.0f;
    for (int32 voxels_per_cell = 1; voxels_per_cell <= coarsest_; voxels_per_cell *= 2) {
        steps_.push_back(build_step_(voxels_per_cell, offset_x));
        offset_x += reach * gap_of_spans;
    }

    const vec3f half   = (bounds_high_ - bounds_low_) * 0.5F;
    const vec3f center = (bounds_low_ + bounds_high_) * 0.5F;
    framing_ =
        frame_camera(center, half, stand().camera().get_fov(), stand().camera().get_aspect_ratio());
    required_far_ = math::length(framing_->offset - center) + math::length(half);
    auto& camera  = stand().camera();
    camera.set_far(std::max(camera.get_far(), required_far_));
    auto& fog         = stand().renderer().get_fog_settings();
    fog.near_distance = std::max(fog.near_distance, required_far_);
    fog.far_distance  = std::max(fog.far_distance, required_far_ * 1.1F);
    placed_           = true;

    for (const auto& one : steps_) {
        log::info(
            "lod-probe: step {} built {} columns, {} chunks in {:.1f} ms",
            one.voxels_per_cell,
            one.columns,
            one.chunks,
            one.build_ms
        );
    }
}

auto lod_probe_scene::tick(
    float32
) -> void {
    place_();
}

auto lod_probe_scene::ui() -> void {
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        {viewport->WorkPos.x + viewport->WorkSize.x - 10.0F,
         viewport->WorkPos.y + viewport->WorkSize.y - 10.0F},
        ImGuiCond_FirstUseEver,
        {1.0F, 1.0F}
    );
    if (!ImGui::Begin("lod probe")) {
        ImGui::End();
        return;
    }

    ImGui::Text("same %d columns of world, coarser each time", span_);

    for (const auto& one : steps_) {
        ImGui::Text(
            "step %d: %d columns, %d chunks, %.1f ms",
            one.voxels_per_cell,
            one.columns,
            one.chunks,
            one.build_ms
        );
    }

    ImGui::End();
}

auto lod_probe_scene::collect_report(
    gfx::report& out
) const -> void {
    auto& section = out.section("lod_probe");
    section.value("span_columns", static_cast<uint64>(span_));
    section.value("framing_required_far", static_cast<float64>(required_far_));

    for (const auto& one : steps_) {
        const auto tag = std::format("step_{}", one.voxels_per_cell);
        section.value(tag + "_chunks", static_cast<uint64>(one.chunks));
        section.value(tag + "_build_ms", static_cast<float64>(one.build_ms), 1);
    }
}

}  // namespace vw::testbed
