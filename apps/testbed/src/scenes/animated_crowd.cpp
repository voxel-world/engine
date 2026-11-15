module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

namespace vw::testbed {

animated_crowd_scene::animated_crowd_scene(
    testbed_app& stand, const arg_reader& args
)
    : scene{stand}
    , size_{args.count("--bodies", 50)}
    , bones_{args.count("--bones", 0)}
    , blend_{args.count("--blend", 0)} {}

auto animated_crowd_scene::default_camera() const -> camera_hint {
    return framing_.value_or(camera_hint{});
}

auto animated_crowd_scene::on_world_ready() -> void {
    if (spawned_ || size_ == 0) {
        return;
    }

    spawn_();
    spawned_ = true;
}

auto animated_crowd_scene::tick(
    float32
) -> void {
    if (bodies_.empty()) {
        return;
    }
    if (settle_frames_ < settle_target) {
        ++settle_frames_;
    }

    if (blend_ == 0) {
        return;
    }

    if (++blend_frames_ < blend_) {
        return;
    }

    blend_frames_ = 0;
    blend_slot_   = 1 - blend_slot_;

    auto& anim_sys = stand().world().system<ecs::animation_system>();
    const vw::content::transition fade{.duration = blend_seconds};
    for (const body& b : bodies_) {
        anim_sys.blend_to(b.ent, 0, clips_[blend_slot_], fade);
    }
}

auto animated_crowd_scene::is_ready() const -> bool {
    if (!spawned_) {
        return false;
    }

    return settle_frames_ >= settle_target || grounded_() == bodies_.size();
}

auto animated_crowd_scene::grounded_() const -> std::size_t {
    auto& world = stand().world();

    return static_cast<std::size_t>(std::ranges::count_if(bodies_, [&world](const body& b) {
        return world.has<ecs::rigid_body_component>(b.ent) &&
            world.get<ecs::rigid_body_state_component>(b.ent).grounded;
    }));
}

auto animated_crowd_scene::drift_() const -> float32 {
    auto& world = stand().world();

    float32 worst = 0.0f;
    for (const body& b : bodies_) {
        if (!world.has<ecs::transform_component>(b.ent)) {
            continue;
        }

        const auto at = world.get<ecs::transform_component>(b.ent).get_position();
        worst         = std::max(worst, math::length(vec2f{at.x, at.z} - b.home));
    }

    return worst;
}

auto animated_crowd_scene::ground_at_(
    float32 x, float32 z
) const -> float32 {
    const auto scale = static_cast<float32>(stand().world_units_per_voxel());
    const auto& grid = stand().grid();

    std::optional<int32> top;
    for (const float32 dz : {-collider_half_width, collider_half_width}) {
        for (const float32 dx : {-collider_half_width, collider_half_width}) {
            const auto column = grid.get_surface_voxel_y(
                static_cast<int32>(std::floor((x + dx) / scale)),
                static_cast<int32>(std::floor((z + dz) / scale))
            );
            if (column && (!top || *column > *top)) {
                top = column;
            }
        }
    }

    return top ? static_cast<float32>(*top + 1) * scale : stand().altitude();
}

auto animated_crowd_scene::make_clip_(
    ecs::world& world, std::string_view name, float32 swing
) const -> std::shared_ptr<vw::content::animation_clip> {
    auto& clips = world.resource<vw::content::animation_clip_registry>();
    auto clip   = clips.create(name);

    for (const auto& part : parts) {
        vw::content::animation_track track{std::string{part.target}, 60.0f};

        vw::content::animation_channel<vec3f> channel{vw::content::animation_property::position};
        channel.add(vw::content::keyframe_vec3f{0.0f, part.rest});
        channel.add(
            vw::content::keyframe_vec3f{part.peak, part.rest + vec3f{0.0f, part.lift, 0.0f}}
        );
        channel.add(vw::content::keyframe_vec3f{wave_seconds, part.rest});
        track.add<vw::content::animation_property::position>(std::move(channel));

        clip->add_track(std::move(track));
    }

    for (uint32 bone = 0; bone < bones_; ++bone) {
        vw::content::animation_track track{std::format("bone_{}", bone), 60.0f};

        const auto phase = static_cast<float32>(bone) / static_cast<float32>(bones_ + 1);
        const vec3f rest{0.0f, bone_spacing, 0.0f};

        vw::content::animation_channel<vec3f> channel{vw::content::animation_property::position};
        channel.add(vw::content::keyframe_vec3f{0.0f, rest});
        channel.add(
            vw::content::keyframe_vec3f{
                wave_seconds * (0.2f + (0.6f * phase)), rest + vec3f{0.0f, 0.0f, swing}
            }
        );
        channel.add(vw::content::keyframe_vec3f{wave_seconds, rest});
        track.add<vw::content::animation_property::position>(std::move(channel));

        clip->add_track(std::move(track));
    }

    return clip;
}

auto animated_crowd_scene::spawn_bone_chain_(
    ecs::entity root
) -> void {
    auto& world = stand().world();

    auto& hierarchy_sys = world.system<ecs::hierarchy_system>();

    auto parent = root;
    for (uint32 bone = 0; bone < bones_; ++bone) {
        const auto ent =
            world.create()
                .with<ecs::hierarchy_component>()
                .with<ecs::transform_component>()
                .with<ecs::animation_target_component>()
                .get_entity();

        hierarchy_sys.set_parent(ent, parent);

        transform rest;
        rest.set_position({0.0f, bone_spacing, 0.0f});
        world.edit<ecs::transform_component>(ent) = rest;

        auto& target = world.edit<ecs::animation_target_component>(ent);
        target.name  = std::format("bone_{}", bone);
        target.rest  = rest;

        parent = ent;
    }
}

auto animated_crowd_scene::spawn_() -> void {
    auto& world        = stand().world();
    auto& model_system = world.system<ecs::model_system>();

    std::array<vw::content::model_resource, parts.size()> models;
    for (std::size_t part = 0; part < parts.size(); ++part) {
        const auto earlier = std::span{parts}.first(part);
        const auto shared  = std::ranges::find(earlier, parts[part].model, &body_part::model);
        if (shared != earlier.end()) {
            models[part] = models[static_cast<std::size_t>(shared - earlier.begin())];
            continue;
        }
        auto content = model_system.store().create_builder(parts[part].size).value();
        content.fill(parts[part].fill).value();
        models[part] = model_system.publish_static(std::move(content)).value();
    }

    clips_[0] = make_clip_(world, "crowd_wave", bone_swing);
    clips_[1] = blend_ > 0 ? make_clip_(world, "crowd_wave_alt", -bone_swing) : clips_[0];

    const auto clip = clips_[0];

    const auto side      = static_cast<int32>(std::ceil(std::sqrt(static_cast<float32>(size_))));
    const float32 origin = -0.5f * static_cast<float32>(side - 1) * spacing;

    auto& hierarchy_sys = world.system<ecs::hierarchy_system>();
    auto& anim_sys      = world.system<ecs::animation_system>();

    bodies_.reserve(size_);
    float32 low_ground  = std::numeric_limits<float32>::max();
    float32 high_ground = std::numeric_limits<float32>::lowest();

    for (uint32 i = 0; i < size_; ++i) {
        const auto col = static_cast<int32>(i) % side;
        const auto row = static_cast<int32>(i) / side;

        const float32 x = origin + (static_cast<float32>(col) * spacing);
        const float32 z = origin + (static_cast<float32>(row) * spacing);

        const auto root =
            world.create()
                .with<ecs::hierarchy_component>()
                .with<ecs::transform_component>()
                .with<ecs::spatial_component>()
                .with<ecs::rigid_body_component>()
                .with<ecs::collider_component>()
                .with<ecs::animation_player_component>()
                .with(
                    ecs::blob_shadow_component{
                        .radius   = 8.0F,
                        .fall     = 20.0F,
                        .strength = 0.55F,
                        .height   = collider_extents.y,
                    }
                )
                .get_entity();

        const float32 ground = ground_at_(x, z);
        low_ground           = std::min(low_ground, ground);
        high_ground          = std::max(high_ground, ground);
        world.edit<ecs::transform_component>(root).set_position({x, ground + drop_height, z});
        world.edit<ecs::collider_component>(root).set_body(
            collider_extents, {0.0f, collider_extents.y * 0.5f, 0.0f}
        );
        world.edit<ecs::spatial_component>(root).layer = ecs::spatial_layer::character;

        for (std::size_t part = 0; part < parts.size(); ++part) {
            const auto ent =
                world.create()
                    .with<ecs::hierarchy_component>()
                    .with<ecs::transform_component>()
                    .with<ecs::spatial_component>()
                    .with<ecs::model_component>()
                    .with<ecs::animation_target_component>()
                    .get_entity();

            hierarchy_sys.set_parent(ent, root);

            transform rest;
            rest.set_position(parts[part].rest);
            world.edit<ecs::transform_component>(ent) = rest;
            world.system<ecs::model_system>().bind(ent, models[part]).value();

            auto& target = world.edit<ecs::animation_target_component>(ent);
            target.name  = std::string{parts[part].target};
            target.rest  = rest;
        }

        spawn_bone_chain_(root);

        auto& player = world.edit<ecs::animation_player_component>(root);
        player.add_layer(0);
        anim_sys.blend_to(root, 0, clip);
        player.layer(0).loop_mode = vw::content::animation_loop_mode::loop;
        player.layer(0).play();

        bodies_.push_back(body{.ent = root, .home = {x, z}});
    }

    const float32 half = -origin + spacing * 0.5F;
    const float32 top  = high_ground + collider_extents.y + drop_height;
    framing_           = frame_camera(
        {0.0F, (low_ground + top) * 0.5F, 0.0F},
        {half, (top - low_ground) * 0.5F, half},
        stand().camera().get_fov(),
        stand().camera().get_aspect_ratio(),
        80.0F
    );

    log::info(
        "animated-crowd: {} bodies of {} parts and {} chained bones each, dropped {} units onto "
        "their own columns",
        bodies_.size(),
        parts.size(),
        bones_,
        drop_height
    );
}

auto animated_crowd_scene::collect_report(
    gfx::report& out
) const -> void {
    out.section("crowd")
        .value("bodies", static_cast<uint64>(bodies_.size()))
        .value("bones", static_cast<uint64>(bones_))
        .value("blend_period", static_cast<uint64>(blend_))
        .value("entities", static_cast<uint64>(bodies_.size() * (1 + parts.size() + bones_)))
        .value("grounded", static_cast<uint64>(grounded_()))
        .value("settle_frames", static_cast<uint64>(settle_frames_))
        .value("drift", static_cast<float64>(drift_()), 2);
}

auto animated_crowd_scene::ui() -> void {
    ImGui::Text(
        "animated-crowd: %u bodies, %zu grounded, drift %.2f, settled %u/%u",
        size_,
        grounded_(),
        static_cast<float64>(drift_()),
        settle_frames_,
        settle_target
    );
}

}  // namespace vw::testbed
