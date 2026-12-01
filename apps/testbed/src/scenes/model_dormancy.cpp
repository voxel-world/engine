module vw.testbed;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

namespace vw::testbed {

model_dormancy_scene::model_dormancy_scene(
    testbed_app& stand, const arg_reader& args
)
    : scene{stand}
    , phase_{args.text("--dormancy-phase").value_or("resumed")}
    , count_{std::clamp(args.count("--groups", 16), uint32{1}, uint32{1024})}
    , loose_{args.text("--dormancy-motion").value_or("fixed") == "loose"}
    , driven_{args.flag("--dormancy-driven")} {
    const auto motion = args.text("--dormancy-motion").value_or("fixed");
    if (motion != "fixed" && motion != "loose") {
        throw std::invalid_argument("dormancy motion must be fixed or loose");
    }
    if (phase_ != "resident" && phase_ != "parked" && phase_ != "resumed" && phase_ != "cycle") {
        throw std::invalid_argument("dormancy phase must be resident, parked, resumed or cycle");
    }
}

auto model_dormancy_scene::spawn_() -> void {
    auto& grid       = stand().grid();
    const auto side  = static_cast<int32>(std::ceil(std::sqrt(static_cast<float32>(count_))));
    const auto scale = static_cast<float32>(stand().world_units_per_voxel());
    std::vector<vec3f> positions;
    positions.reserve(count_);
    for (uint32 index = 0; index < count_; ++index) {
        const int32 x      = (static_cast<int32>(index) % side - side / 2) * 6;
        const int32 z      = (static_cast<int32>(index) / side - side / 2) * 6;
        const auto surface = grid.get_surface_voxel_y(x, z);
        if (!surface) {
            return;
        }
        positions.push_back(
            {static_cast<float32>(x) * scale,
             static_cast<float32>(*surface + 1) * scale + (loose_ ? 64.0F : 0.0F),
             static_cast<float32>(z) * scale}
        );
    }
    auto& world = stand().world();
    if (loose_) {
        world.system<ecs::physics_system>().set_gravity(0.0F);
    }
    auto& models      = world.system<ecs::model_system>();
    auto pole_content = vw::content::model_draft::create({12, 32, 12}).value();
    pole_content.fill(color_ids::red[12]).value();
    const auto pole  = models.publish_static(std::move(pole_content)).value();
    auto cap_content = vw::content::model_draft::create({8, 8, 8}).value();
    cap_content.fill(color_ids::blue[12]).value();
    const auto cap = models.publish_static(std::move(cap_content)).value();
    vec3f low      = positions.front();
    vec3f high     = low;
    groups_.reserve(count_);
    for (const auto& position : positions) {
        const auto root =
            world.create()
                .with<ecs::hierarchy_component>()
                .with<ecs::transform_component>()
                .with<ecs::spatial_component>()
                .with<ecs::collider_component>()
                .get_entity();
        models.assign_static(root, pole).value();
        world.edit<ecs::transform_component>(root).set_position(position);
        world.edit<ecs::collider_component>(root).set_body(
            {12.0F, 32.0F, 12.0F}, {6.0F, 16.0F, 6.0F}
        );
        if (loose_) {
            world.modify(root).with<ecs::rigid_body_component>();
            auto& body         = world.edit<ecs::rigid_body_component>(root);
            body.gravity_scale = 0.0F;
            body.drag          = 0.0F;
            body.velocity      = {4.0F, 0.0F, 0.0F};
            world.system<ecs::physics_system>().make_loose(root, 1.0F);
            world.system<ecs::physics_system>().set_spin(root, {0.0F, 0.1F, 0.0F});
        }
        const auto part =
            world.create()
                .with<ecs::hierarchy_component>()
                .with<ecs::transform_component>()
                .with<ecs::spatial_component>()
                .get_entity();
        models.assign_copy(part, cap).value();
        world.edit<ecs::transform_component>(part).set_position({16.0F, 24.0F, 0.0F});
        world.system<ecs::hierarchy_system>().set_parent(part, root);
        groups_.push_back(
            {root, part, world.get<ecs::model_component>(part).handle.id(), position}
        );
        low  = math::min(low, position - vec3f{8.0F, 8.0F, 8.0F});
        high = math::max(high, position + vec3f{loose_ ? 64.0F : 32.0F, 48.0F, 24.0F});
    }
    framing_ = frame_camera(
        (low + high) * 0.5F,
        (high - low) * 0.5F,
        stand().camera().get_fov(),
        stand().camera().get_aspect_ratio(),
        70.0F
    );
    seeded_ = true;
}

auto model_dormancy_scene::drive_parts_() -> void {
    if (!driven_) {
        return;
    }
    auto& world   = stand().world();
    auto& physics = world.system<ecs::physics_system>();
    for (const auto& group : groups_) {
        if (!world.registry().alive(group.root)) {
            continue;
        }
        const auto& root = world.get<ecs::transform_component>(group.root);
        const auto axes  = physics::axes_of(root.get_rotation());
        physics.drive_box(
            group.part,
            0,
            {.center = root.get_position() + axes[0] * 20.0F + axes[1] * 28.0F + axes[2] * 4.0F,
             .axes   = axes,
             .half   = {4.0F, 4.0F, 4.0F}},
            ecs::spatial_layer::prop,
            group.root
        );
    }
}

auto model_dormancy_scene::transition_(
    bool restore
) -> void {
    auto& world      = stand().world();
    using clock      = std::chrono::steady_clock;
    const auto began = clock::now();
    for (const auto& group : groups_) {
        const auto result = restore ? world.reactivate(group.root) : world.deactivate(group.root);
        if (!result) {
            ++errors_;
            log::error(
                "model-dormancy: transition failed for {}: {}",
                group.root.index,
                static_cast<uint32>(result.error())
            );
        } else if (restore) {
            ++restored_;
        } else {
            ++parked_;
        }
    }
    const auto elapsed = std::chrono::duration<float64, std::micro>(clock::now() - began).count();
    if (restore) {
        restore_us_ += elapsed;
    } else {
        park_us_ += elapsed;
    }
    dormant_ = !restore;
}

auto model_dormancy_scene::update(
    float32 delta_time
) -> void {
    if (!seeded_) {
        spawn_();
        return;
    }
    ++frame_;
    if (frame_ == 180 && phase_ != "resident") {
        transition_(false);
    }
    if (frame_ == 360 && (phase_ == "resumed" || phase_ == "cycle")) {
        transition_(true);
    }
    if (phase_ == "cycle" && frame_ > 360) {
        cycle_seconds_ += delta_time;
        if (cycle_seconds_ >= 2.0F) {
            cycle_seconds_ -= 2.0F;
            transition_(dormant_);
        }
    }
    complete_ = frame_ >= (phase_ == "resident" ? 180U : phase_ == "parked" ? 240U : 420U);
    drive_parts_();
}

auto model_dormancy_scene::collect_report(
    gfx::report& out
) const -> void {
    auto& world            = stand().world();
    uint32 resident        = 0;
    uint32 invalid_models  = 0;
    uint32 physical_bodies = 0;
    float32 max_travel     = 0.0F;
    const auto& physics    = world.system<ecs::physics_system>();
    for (const auto& group : groups_) {
        if (world.registry().alive(group.root)) {
            ++resident;
            physical_bodies += physics.body_of(group.root).is_valid() ? 1U : 0U;
            max_travel = std::max(
                max_travel,
                math::length(
                    world.get<ecs::transform_component>(group.root).get_position() -
                    group.initial_position
                )
            );
            invalid_models +=
                world.get<ecs::model_component>(group.part).handle.id() != group.reference ?
                1U :
                0U;
        }
    }
    out.section("model dormancy")
        .value("phase", std::string_view{phase_})
        .value("motion", loose_ ? std::string_view{"loose"} : std::string_view{"fixed"})
        .value("driven", static_cast<uint64>(driven_))
        .value("physical_bodies", static_cast<uint64>(physical_bodies))
        .value("space_bodies", static_cast<uint64>(physics.space().body_count()))
        .value("max_travel", static_cast<float64>(max_travel), 3)
        .value("groups", static_cast<uint64>(groups_.size()))
        .value("members", static_cast<uint64>(groups_.size() * 2))
        .value("resident_groups", static_cast<uint64>(resident))
        .value("parked", static_cast<uint64>(parked_))
        .value("restored", static_cast<uint64>(restored_))
        .value("errors", static_cast<uint64>(errors_))
        .value("invalid_models", static_cast<uint64>(invalid_models))
        .value("park_us", park_us_, 2)
        .value("restore_us", restore_us_, 2);
}

}  // namespace vw::testbed
