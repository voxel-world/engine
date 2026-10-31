module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

namespace vw::game {
brain_system::brain_system(
    ecs::world& w
)
    : world_{&w}, context_{w} {}

auto brain_system::grant(
    ecs::entity fighter, const brain_profile& profile
) -> void {
    if (!world_->has<control_component>(fighter)) {
        return;
    }
    brain_component mind;
    mind.profile = profile;
    if (const auto* placed = world_->try_get<ecs::transform_component>(fighter)) {
        const vec3f facing    = turned(placed->get_rotation(), {0.0f, 0.0f, 1.0f});
        mind.look_yaw_degrees = math::degrees(std::atan2(facing.x, facing.z));
    }
    world_->modify(fighter).with(std::move(mind));
    world_->system<body_drive_system>().keep_watch(fighter, true);
}

auto brain_system::revoke(
    ecs::entity fighter
) -> void {
    const auto* mind = world_->try_edit<brain_component>(fighter);
    if (mind == nullptr) {
        return;
    }
    input_frame rest;
    rest.look_yaw_degrees = mind->look_yaw_degrees;
    rest.released         = mind->held;
    world_->modify(fighter).without<brain_component>();
    world_->system<body_drive_system>().keep_watch(fighter, false);
    world_->system<control_system>().submit(fighter, rest);
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_system::set_asleep(
    ecs::entity fighter, bool asleep
) -> void {
    auto* mind = world_->try_edit<brain_component>(fighter);
    if (mind == nullptr || mind->asleep == asleep) {
        return;
    }
    if (!asleep) {
        mind->asleep = false;
        if (const auto* placed = world_->try_get<ecs::transform_component>(fighter)) {
            const vec3f facing     = turned(placed->get_rotation(), {0.0f, 0.0f, 1.0f});
            mind->look_yaw_degrees = math::degrees(std::atan2(facing.x, facing.z));
        }
        world_->system<body_drive_system>().keep_watch(fighter, true);
        return;
    }
    input_frame rest;
    rest.look_yaw_degrees = mind->look_yaw_degrees;
    rest.released         = mind->held;
    brain_component kept;
    kept.profile       = mind->profile;
    kept.follow.leader = mind->follow.leader;
    kept.follow.rank   = mind->follow.rank;
    kept.asleep        = true;
    *mind              = std::move(kept);
    context_.forget_search(fighter);
    world_->system<body_drive_system>().keep_watch(fighter, false);
    world_->system<control_system>().submit(fighter, rest);
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_system::follow(
    ecs::entity fighter, ecs::entity leader
) -> void {
    auto* mind = world_->try_edit<brain_component>(fighter);
    if (mind == nullptr) {
        return;
    }
    uint32 rank = 0;
    world_->for_each<brain_component>([&](ecs::entity other, const brain_component& theirs) {
        if (other != fighter && leader.is_valid() && theirs.follow.leader == leader) {
            ++rank;
        }
    });
    mind->follow.leader      = leader;
    mind->follow.rank        = rank;
    mind->follow.catching_up = false;
    mind->follow.offset.reset();
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_system::add_tactic(
    brain_behavior behavior, std::unique_ptr<brain_tactic> tactic
) -> void {
    context_.set_tactic(behavior, tactic.get());
    tactics_[std::to_underlying(behavior)] = std::move(tactic);
}

auto brain_system::update(
    float32 delta_time
) -> void {
    context_.look(world_->tick_events<blow_outcome>(blow_cursor_));
    context_.lay_trails();
    world_->for_each<ecs::edit<brain_component>, control_component>(
        [&](ecs::entity ent, brain_component& mind, const control_component&) {
            if (!mind.asleep && !world_->has<surface_placement_component>(ent)) {
                context_.sense(ent, mind, delta_time);
            }
        }
    );
    context_.share_turns(delta_time);

    frames_.clear();
    context_.start_volleys(delta_time);
    context_.start_searches();
    world_->for_each<ecs::edit<brain_component>, control_component>(
        [&](ecs::entity ent, brain_component& mind, const control_component&) {
            if (mind.asleep || world_->has<surface_placement_component>(ent)) {
                return;
            }
            brain_wish wish;
            if (auto* tactic = context_.tactic_of(mind.profile.behavior)) {
                wish = tactic->decide(context_, ent, mind, delta_time);
            }
            context_.choose_skill(ent, mind, wish, delta_time);
            frames_.push_back({ent, context_.steer(ent, mind, wish, delta_time)});
        }
    );

    auto& control = world_->system<control_system>();
    for (const auto& written : frames_) {
        control.submit(written.fighter, written.frame);
    }
}

}  // namespace vw::game
