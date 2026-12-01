module vw.testbed;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

namespace vw::testbed {

visual_bounds_scene::visual_bounds_scene(
    testbed_app& stand, const arg_reader& args
)
    : scene{stand}
    , grid_binding_probe_{args.flag("--grid-binding-probe")}
    , clear_model_{args.flag("--bounds-clear")}
    , remove_transform_{args.flag("--bounds-remove-transform")}
    , empty_model_{args.flag("--bounds-empty")}
    , remove_models_{args.flag("--bounds-remove-models")} {
    if (args.text("--bounds-angle")) {
        fixed_angle_ = args.real("--bounds-angle", 0.0F);
    }
}

auto visual_bounds_scene::on_world_ready() -> void {
    if (spawned_) {
        return;
    }
    auto& world         = stand().world();
    auto& models        = world.system<ecs::model_system>();
    const float32 floor = stand().altitude() - 80.0F;
    for (int32 z = 0; z < 160; z += 64) {
        for (int32 x = 0; x < 240; x += 64) {
            auto tile =
                vw::content::model_draft::create({std::min(64, 240 - x), 2, std::min(64, 160 - z)})
                    .value();
            tile.fill(color_ids::gray[10]).value();
            const auto ent = world.create().with<ecs::transform_component>().get_entity();
            models.replace_content(ent, std::move(tile)).value();
            world.edit<ecs::transform_component>(ent).set_position(
                {static_cast<float32>(x - 120), floor, static_cast<float32>(z - 80)}
            );
        }
    }

    constexpr std::array colors{color_ids::red[8], color_ids::blue[8]};
    for (uint32 index = 0; index < bars_.size(); ++index) {
        const bool probe = grid_binding_probe_ && index == 0;
        auto bar =
            vw::content::model_draft::create(probe ? vec3i{16, 16, 16} : vec3i{64, 6, 6}).value();
        bar.fill(colors[index]).value();
        bar.set_pivot(probe ? vec3f{8.0F, 8.0F, 8.0F} : vec3f{32.0F, 3.0F, 3.0F}).value();
        const auto ent =
            world.create()
                .with<ecs::transform_component>()
                .with<ecs::model_component>()
                .with(
                    ecs::blob_shadow_component{
                        .radius           = 18.0F,
                        .fall             = 80.0F,
                        .strength         = 0.6F,
                        .use_model_bounds = true,
                    }
                )
                .get_entity();
        models.replace_content(ent, std::move(bar)).value();
        if (probe) {
            const auto model = world.get<ecs::model_component>(ent).handle;
            probe_volume_    = std::make_shared<vw::content::chunk_volume>(model);
            probe_identity_  = model.id();
        } else {
            world.edit<ecs::transform_component>(ent).set_scale({2.0F, 1.0F, 1.0F});
        }
        world.edit<ecs::transform_component>(ent).set_position(
            {index == 0 ? -72.0F : 72.0F, floor + 48.0F, 0.0F}
        );
        bars_[index] = ent;
    }
    world.modify(bars_[1]).with(
        ecs::collider_component{{
            ecs::collider_box{.name = "oversized_sensor", .size = {800.0F, 800.0F, 800.0F}},
        }}
    );
    spawned_ = true;
}

auto visual_bounds_scene::tick(
    float32 delta_time
) -> void {
    if (!spawned_) {
        return;
    }
    if (++frames_ == 60) {
        if (clear_model_) {
            stand().world().system<ecs::model_system>().clear(bars_[0]).value();
        }
        if (remove_transform_) {
            stand().world().modify(bars_[1]).without<ecs::transform_component>();
        }
        if (empty_model_) {
            stand()
                .world()
                .system<ecs::model_system>()
                .edit(bars_[0], [](auto& edit) { return edit.fill(voxel{}); })
                .value();
        }
        if (remove_models_) {
            for (const auto ent : bars_) {
                stand().world().modify(ent).without<ecs::model_component>();
            }
        }
    }
    if (grid_binding_probe_) {
        tick_grid_probe_();
    }
    if (fixed_angle_ && frames_ > 1) {
        return;
    }
    seconds_ += stand().benching() ? 1.0F / 60.0F : delta_time;
    const float32 angle = math::radians(fixed_angle_.value_or(seconds_ * 45.0F));
    for (const auto ent : bars_) {
        if (auto* placed = stand().world().try_edit<ecs::transform_component>(ent)) {
            placed->set_rotation(math::euler_to_quat({0.0F, angle, angle * 0.35F}));
        }
    }
}

auto visual_bounds_scene::tick_grid_probe_() -> void {
    auto& world = stand().world();
    if (frames_ == 60) {
        world.modify(bars_[0]).with(ecs::world_grid_component{probe_volume_});
    } else if (frames_ == 120) {
        world.edit<ecs::world_grid_component>(bars_[0]).volume.reset();
    } else if (frames_ == 180) {
        world.edit<ecs::world_grid_component>(bars_[0]).volume = probe_volume_;
    } else if (frames_ == 240) {
        world.modify(bars_[0]).without<ecs::world_grid_component>();
    }
    if (frames_ < 30 || frames_ > 270 || (frames_ - 30) % 60 != 0) {
        return;
    }
    const uint32 phase        = (frames_ - 30) / 60;
    probe_volumes_[phase]     = stand().renderer().get_stats().model_volumes.volumes;
    const auto* model         = world.try_get<ecs::model_component>(bars_[0]);
    const bool unchanged      = model != nullptr && model->handle.id() == probe_identity_;
    probe_identity_unchanged_ = probe_identity_unchanged_ && unchanged;
    probe_errors_ += unchanged ? 0U : 1U;
    if (phase == 0) {
        probe_errors_ += probe_volumes_[0] > 0 ? 0U : 1U;
        return;
    }
    const int64 expected = static_cast<int64>(probe_volumes_[0]) - (phase % 2 == 1 ? 1 : 0);
    probe_errors_ += static_cast<int64>(probe_volumes_[phase]) == expected ? 0U : 1U;
    ++probe_checks_;
}

auto visual_bounds_scene::collect_report(
    gfx::report& out
) const -> void {
    out.section("visual-bounds")
        .value("bars", static_cast<uint64>(spawned_ ? bars_.size() : 0))
        .value("model_only", true)
        .value("spatial_components", uint64{0})
        .value("oversized_collider", spawned_);
    if (grid_binding_probe_) {
        out.section("grid-binding-probe")
            .value("baseline_frame30", static_cast<uint64>(probe_volumes_[0]))
            .value("grid_frame90", static_cast<uint64>(probe_volumes_[1]))
            .value("null_frame150", static_cast<uint64>(probe_volumes_[2]))
            .value("restored_frame210", static_cast<uint64>(probe_volumes_[3]))
            .value("removed_frame270", static_cast<uint64>(probe_volumes_[4]))
            .value("identity_unchanged", probe_identity_unchanged_)
            .value("transitions_checked", static_cast<uint64>(probe_checks_))
            .value("errors", static_cast<uint64>(probe_errors_))
            .value("complete", probe_checks_ == 4);
    }
}

}  // namespace vw::testbed
