module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

add_track_operation::add_track_operation(
    engine_type& engine, app_state& state, const add_track_params& params
)
    : base_operation(), engine_(&engine), state_(&state), params_(params) {}

auto add_track_operation::execute() -> void {
    const auto& registry = engine_->get_world().resource<vw::content::animation_clip_registry>();
    const auto clip      = registry.get(params_.clip_name);
    if (!clip) {
        return;
    }

    vw::content::animation_track track(params_.track_name);

    if (params_.property.has_value() && params_.keyframe.has_value()) {
        const auto prop = params_.property.value();
        const auto& kf  = params_.keyframe.value();

        if (prop == vw::content::animation_property::rotation) {
            auto channel =
                vw::content::make_animation_channel<vw::content::animation_property::rotation>();
            channel.add(std::get<vw::content::keyframe_quat>(kf));
            track.add<vw::content::animation_property::rotation>(std::move(channel));
        } else if (prop == vw::content::animation_property::position) {
            auto channel =
                vw::content::make_animation_channel<vw::content::animation_property::position>();
            channel.add(std::get<vw::content::keyframe_vec3f>(kf));
            track.add<vw::content::animation_property::position>(std::move(channel));
        } else if (prop == vw::content::animation_property::scale) {
            auto channel =
                vw::content::make_animation_channel<vw::content::animation_property::scale>();
            channel.add(std::get<vw::content::keyframe_vec3f>(kf));
            track.add<vw::content::animation_property::scale>(std::move(channel));
        }
    }

    clip->add_track(std::move(track));

    if (state_->scene.name_to_entity.contains(params_.track_name)) {
        const auto ent = state_->scene.name_to_entity[params_.track_name];
        auto& world    = engine_->get_world();
        if (!world.has<ecs::animation_target_component>(ent)) {
            added_target_component_ = true;
            world.modify(ent).with<ecs::animation_target_component>();
            auto& target_mod = world.edit<ecs::animation_target_component>(ent);
            target_mod.name  = params_.track_name;
            if (world.has<ecs::transform_component>(ent)) {
                target_mod.rest = world.get<ecs::transform_component>(ent);
            }
        }
    }

    state_->anim.need_apply_pose                  = true;
    state_->anim.unsaved_clips[params_.clip_name] = true;
}

auto add_track_operation::undo() -> void {
    const auto& registry = engine_->get_world().resource<vw::content::animation_clip_registry>();
    const auto clip      = registry.get(params_.clip_name);
    if (!clip) {
        return;
    }

    clip->remove_track(params_.track_name);
    state_->anim.need_apply_pose                  = true;
    state_->anim.unsaved_clips[params_.clip_name] = true;
}

}  // namespace vw::sculptor
