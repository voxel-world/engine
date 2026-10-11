module vw.game;

import std;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;

namespace vw::game {
namespace {

constexpr std::string_view arrow_socket   = "hand_right";
constexpr float32 aim_origin_height       = 30.0f;
constexpr float32 longest_release_seconds = 2.0f;

auto draw_share(const bow_tuning& tuning, float32 power) -> float32 {
    const float32 weakest = tuning.bow_full_draw_seconds > 0.0f
        ? math::clamp(tuning.bow_quick_draw_seconds / tuning.bow_full_draw_seconds, 0.0f, 1.0f)
        : 1.0f;
    return weakest < 1.0f ? math::clamp((power - weakest) / (1.0f - weakest), 0.0f, 1.0f) : 1.0f;
}

auto arrow_speed(const bow_tuning& tuning, float32 power) -> float32 {
    return tuning.bow_quick_arrow_speed +
        (tuning.bow_full_arrow_speed - tuning.bow_quick_arrow_speed) * draw_share(tuning, power);
}

auto arrow_weight(const bow_tuning& tuning, float32 power) -> strike_weight {
    const float32 share = draw_share(tuning, power);
    return {
        .multiplier = tuning.bow_quick_multiplier +
            (tuning.bow_full_multiplier - tuning.bow_quick_multiplier) * share,
        .power = share >= 1.0f ? strike_power::heavy : strike_power::light,
    };
}

}  // namespace

bow_moves_system::bow_moves_system(
    ecs::world& w, asset::asset_storage& assets
)
    : world_{&w}, assets_{&assets} {}

auto bow_moves_system::grant(
    ecs::entity fighter
) -> void {
    if (!world_->has<bow_moves_component>(fighter)) {
        world_->modify(fighter).with<bow_moves_component>();
    }
}

auto bow_moves_system::revoke(
    ecs::entity fighter
) -> void {
    if (!world_->has<bow_moves_component>(fighter)) {
        return;
    }
    unnock_(fighter);
    world_->modify(fighter).without<bow_moves_component>();
    world_->system<ecs::animation_fsm_system>().modify(fighter).set_parameter("bow_state", 0.0f);
}

auto bow_moves_system::rest_(
    bow_moves_component& state
) -> void {
    state.phase_           = bow_phase::rest;
    state.draw_seconds_    = 0.0f;
    state.draw_share_      = 0.0f;
    state.release_seconds_ = 0.0f;
    state.draw_ready_      = false;
    state.release_fired_   = false;
    state.arrow_loosed_    = false;
    state.cancel_open_     = false;
}

auto bow_moves_system::drop_draw_(
    ecs::entity ent, bow_moves_component& state
) -> void {
    if (state.phase_ == bow_phase::rest) {
        return;
    }
    const bool spent = state.arrow_loosed_;
    state.draw_owed_ = state.phase_ == bow_phase::drawing || state.phase_ == bow_phase::holding;
    rest_(state);
    if (!spent) {
        chores_.push_back({ent, bow_chore::unnock});
    }
}

auto bow_moves_system::nock_(
    ecs::entity fighter
) const -> void {
    const auto* state = world_->try_get<bow_moves_component>(fighter);
    const auto* body  = world_->try_get<humanoid_component>(fighter);
    if (state == nullptr || body == nullptr || state->nocked_arrow_.is_valid() ||
        !body->get_hand_right().is_valid() || state->phase_ == bow_phase::rest) {
        return;
    }

    const auto arrow = world_->system<equipment_system>().attach(
        body->get_hand_right(), arrow_socket, arrow_prefab
    );
    world_->get<bow_moves_component>(fighter).nocked_arrow_ = arrow;
}

auto bow_moves_system::unnock_(
    ecs::entity fighter
) const -> void {
    auto* state      = world_->try_get<bow_moves_component>(fighter);
    const auto* body = world_->try_get<humanoid_component>(fighter);
    if (state == nullptr || body == nullptr || !state->nocked_arrow_.is_valid()) {
        return;
    }

    const auto arrow     = state->nocked_arrow_;
    state->nocked_arrow_ = ecs::invalid_entity;
    world_->system<equipment_system>().detach(body->get_hand_right(), arrow_socket, arrow);
}

// см. docs/ENGINE.md#луч-прицела
auto bow_moves_system::loose_(
    ecs::entity fighter
) const -> void {
    const auto* state = world_->try_get<bow_moves_component>(fighter);
    const auto* body  = world_->try_get<humanoid_component>(fighter);
    const auto* input = world_->try_get<control_component>(fighter);
    if (state == nullptr || body == nullptr || input == nullptr) {
        return;
    }

    const vec3f feet = world_->get<ecs::transform_component>(fighter).get_position();
    const vec3f zero{0.0f, 0.0f, 0.0f};

    vec3f from = feet + vec3f{0.0f, aim_origin_height, 0.0f};
    if (state->nocked_arrow_.is_valid()) {
        from = world_->get<ecs::transform_component>(state->nocked_arrow_).get_world_matrix() * zero;
    } else if (body->get_hand_right().is_valid()) {
        from = world_->get<ecs::transform_component>(body->get_hand_right()).get_world_matrix() * zero;
    }

    const vec3f look   = input->get_frame().look_direction();
    const vec3f origin = input->get_aim_origin().value_or(feet + vec3f{0.0f, aim_origin_height, 0.0f});
    const float32 past = std::max(math::dot(from - origin, look), 0.0f);

    auto& projectiles  = world_->system<projectile_system>();
    const vec3f far    = origin + look * (past + tuning_.bow_aim_reach);
    const auto sighted = projectiles.first_hit(origin + look * past, far, fighter);
    const vec3f target = sighted ? sighted->point : far;

    const vec3f towards = target - from;
    const vec3f heading = math::length(towards) > 1.0f ? math::normalize(towards) : look;
    const float32 speed = arrow_speed(tuning_, state->shot_power_);

    std::vector<ecs::hitbox> boxes;
    if (const auto* authored = world_->try_get<ecs::hitbox_component>(state->nocked_arrow_)) {
        boxes = authored->get_boxes();
    }
    const auto weight = arrow_weight(tuning_, state->shot_power_);

    unnock_(fighter);
    projectiles.launch({
        .model    = assets_->get_model(arrow_prefab, item_model_node),
        .position = from,
        .velocity = heading * speed,
        .owner    = fighter,
        .weight   = weight,
        .boxes    = std::move(boxes),
    });
}

auto bow_moves_system::draw_(
    ecs::entity ent, bow_moves_component& state, const bearing& now, float32 delta_time
) -> void {
    if (!now.on_feet) {
        drop_draw_(ent, state);
    }
    state.draw_owed_ = state.draw_owed_ && now.held;

    const bool rested = state.phase_ == bow_phase::rest;
    const bool chains = state.phase_ == bow_phase::releasing && state.arrow_loosed_ &&
        state.cancel_open_;
    const bool asked  = state.attack_buffered_ >= 0.0f || (state.draw_owed_ && rested);
    if (asked && now.on_feet && (rested || chains)) {
        state.draw_owed_ = false;
        rest_(state);
        state.attack_buffered_ = -1.0f;
        state.phase_           = bow_phase::drawing;
        chores_.push_back({ent, bow_chore::nock});
    }

    const float32 full = std::max(tuning_.bow_full_draw_seconds, math::epsilon);
    const auto let_fly = [&] {
        state.shot_power_      = math::clamp(state.draw_seconds_ / full, 0.0f, 1.0f);
        state.phase_           = bow_phase::releasing;
        state.release_seconds_ = 0.0f;
        state.release_fired_   = false;
        state.arrow_loosed_    = false;
        state.cancel_open_     = false;
    };

    if (now.action_playing && state.phase_ != bow_phase::rest) {
        world_->system<ecs::animation_system>()
            .modify_player(ent)
            .layer(humanoid_action_layer)
            .set_playback_speed(
                state.phase_ == bow_phase::drawing ? tuning_.bow_draw_playback_rate : 1.0f
            );
    }

    if (state.phase_ == bow_phase::drawing) {
        state.draw_seconds_ += delta_time * tuning_.bow_draw_playback_rate;
        if (!now.held && state.draw_seconds_ >= tuning_.bow_quick_draw_seconds) {
            let_fly();
        } else if (state.draw_ready_ || state.draw_seconds_ >= full) {
            state.draw_seconds_ = full;
            state.phase_        = bow_phase::holding;
        }
    } else if (state.phase_ == bow_phase::holding) {
        if (!now.held) {
            let_fly();
        }
    } else if (state.phase_ == bow_phase::releasing) {
        state.release_seconds_ += delta_time;
        const bool clip_silent =
            state.release_seconds_ > tuning_.bow_release_fallback_seconds && !now.action_playing;
        const bool overdue = state.release_seconds_ > longest_release_seconds;
        if (!state.arrow_loosed_ && (state.release_fired_ || clip_silent || overdue)) {
            state.arrow_loosed_ = true;
            ++state.arrows_loosed_;
            chores_.push_back({ent, bow_chore::loose});
        } else if (state.arrow_loosed_ && (clip_silent || overdue)) {
            rest_(state);
        }
    }

    state.draw_share_ = state.phase_ == bow_phase::drawing || state.phase_ == bow_phase::holding
        ? math::clamp(state.draw_seconds_ / full, 0.0f, 1.0f)
        : 0.0f;
}

auto bow_moves_system::update(
    float32 delta_time
) -> void {
    auto& machines = world_->system<ecs::animation_fsm_system>();
    auto& bodies   = world_->system<humanoid_system>();

    chores_.clear();

    world_->for_each<bow_moves_component, humanoid_component, control_component>(
        [&](ecs::entity ent, bow_moves_component& state, humanoid_component& body,
            const control_component& input) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }

            const auto& frame  = input.get_frame();
            const auto& layers = world_->get<ecs::animation_player_component>(ent);
            if (body.is_frozen()) {
                if (frame.was_pressed(input_action::attack)) {
                    state.attack_buffered_ = bodies.tuning().input_buffer_seconds;
                }
                return;
            }

            for (const auto& event : layers.get_fired_events()) {
                if (event.layer != humanoid_action_layer) {
                    continue;
                }
                if (event.name == "cancel.ok" && state.phase_ == bow_phase::releasing) {
                    state.cancel_open_ = true;
                } else if (event.name == "draw.ready" && state.phase_ == bow_phase::drawing) {
                    state.draw_ready_ = true;
                } else if (event.name == "arrow.release" && state.phase_ == bow_phase::releasing) {
                    state.release_fired_ = true;
                }
            }

            if (body.is_struck()) {
                drop_draw_(ent, state);
                state.draw_owed_       = false;
                state.attack_buffered_ = -1.0f;
            }
            if (frame.was_pressed(input_action::attack)) {
                state.attack_buffered_ = bodies.tuning().input_buffer_seconds;
            }

            const auto* dodge  = world_->try_get<dodge_component>(ent);
            const bool dodging = dodge != nullptr && dodge->is_mid_dodge();
            if (dodge != nullptr && dodge->has_just_started()) {
                state.attack_buffered_ = -1.0f;
                drop_draw_(ent, state);
            }

            const bearing now{
                .on_feet        = !dodging && !body.is_body_locked() && !body.has_leapt(),
                .held           = frame.is_held(input_action::attack),
                .action_playing = layers.has_layer(humanoid_action_layer) &&
                    layers.get_layer(humanoid_action_layer).is_active(),
            };
            draw_(ent, state, now, delta_time);

            const bool standing = !dodging && !body.has_leapt() && !body.is_dead();
            state.aiming_       = frame.is_held(input_action::block) && standing;

            const bool drawn = state.phase_ != bow_phase::rest;
            auto& orders     = body.orders();
            orders.stance    = orders.stance || state.aiming_ || drawn;
            orders.busy      = orders.busy || drawn;
            machines.modify(ent).set_parameter(
                "bow_state", static_cast<float32>(std::to_underlying(state.phase_))
            );

            age_input_buffer(state.attack_buffered_, delta_time);
        }
    );

    for (const auto& pending : chores_) {
        switch (pending.chore) {
            case bow_chore::nock:
                nock_(pending.fighter);
                break;
            case bow_chore::unnock:
                unnock_(pending.fighter);
                break;
            case bow_chore::loose:
                loose_(pending.fighter);
                break;
        }
    }
}

}  // namespace vw::game
