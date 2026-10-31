module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

namespace vw::game {
namespace {

constexpr uint32 searches_per_tick = 2;
constexpr uint32 nodes_per_tick = 400;
constexpr float32 min_turning_pace = 0.2f;

}  // namespace

auto brain_context::walker_of(
    ecs::entity ent
) const -> walker_shape {
    walker_shape walker;
    if (const auto* box = ecs::body_box_of(*world_, ent)) {
        walker.half_width = box->size.x * 0.5f;
        walker.height     = box->size.y;
    }
    if (const auto* legs = world_->try_get<ecs::walker_gait_component>(ent)) {
        walker.leg_voxels = legs->gait.leg_voxels;
    }

    // см. docs/architecture/game-ai.md#ии-и-арена
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    const auto* mind = world_->try_get<brain_component>(ent);
    if (grid != nullptr && mind != nullptr) {
        const float32 unit    = static_cast<float32>(grid->world_units_per_voxel());
        const float32 impulse = world_->system<body_air_system>().tuning().jump_impulse;
        const float32 pull    = std::abs(world_->system<ecs::physics_system>().get_gravity());
        const float32 rise    = pull > math::epsilon ? (impulse * impulse) / (2.0f * pull) : 0.0f;
        if (mind->profile.legs.jumps) {
            walker.jump_voxels =
                std::max(static_cast<int32>(std::floor((rise - mind->profile.legs.jump_clearance) / unit)), 0);
        }
        walker.drop_voxels = static_cast<int32>(std::floor(mind->profile.legs.drop_height / unit));
    }
    return walker;
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_context::way_to_(
    ecs::entity ent, brain_component& mind, const vec3f& goal, float32 delta_time
) -> std::optional<vec3f> {
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    const auto* self = place_of(ent);
    if (grid == nullptr || self == nullptr) {
        return goal;
    }
    const float32 unit = static_cast<float32>(grid->world_units_per_voxel());

    const walker_shape walker = walker_of(ent);

    mind.path.wait -= delta_time;
    const float32 shift = mind.path.cut_short ? 4.0f : 1.5f;
    const bool moved    = flat_distance(mind.path.goal, goal) > unit * shift ||
        std::abs(mind.path.goal.y - goal.y) > unit;
    if ((!mind.path.known || mind.path.wait <= 0.0f || moved) && searches_left_ > 0 &&
        !searching_.is_valid()) {
        --searches_left_;
        const bool was_known = mind.path.known;
        mind.path.known      = true;
        mind.path.wait       = mind.profile.legs.path_seconds;
        mind.path.goal       = goal;
        if (paths_.walks_straight(*grid, walker, self->position, goal)) {
            mind.path.direct    = true;
            mind.path.cut_short = false;
            mind.path.at        = 0;
            mind.path.points.clear();
        } else if (paths_.begin(*grid, walker, self->position, goal)) {
            mind.path.direct = mind.path.direct || !was_known;
            searching_       = ent;
            run_search_();
        } else {
            mind.path.direct    = false;
            mind.path.cut_short = true;
            mind.path.at        = 0;
            mind.path.wait      = mind.profile.legs.lost_path_seconds;
            mind.path.points.clear();
        }
    }
    if (!mind.path.known || mind.path.direct) {
        return goal;
    }

    const float32 arrive = unit * 0.45f;
    while (mind.path.at < mind.path.points.size() &&
           flat_distance(self->position, mind.path.points[mind.path.at]) < arrive &&
           std::abs(self->position.y - mind.path.points[mind.path.at].y) < unit) {
        ++mind.path.at;
    }
    if (mind.path.at + 1 < mind.path.points.size() &&
        paths_.walks_straight(*grid, walker, self->position, mind.path.points[mind.path.at + 1])) {
        ++mind.path.at;
    }
    if (mind.path.at >= mind.path.points.size()) {
        return std::nullopt;
    }
    return mind.path.points[mind.path.at];
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_context::steer(
    ecs::entity ent, brain_component& mind, const brain_wish& wish, float32 delta_time
) -> input_frame {
    input_frame frame;
    std::optional<vec3f> aim;
    bool leaps = false;
    note_crowd_(ent);
    if (wish.go_to) {
        aim = way_to_(ent, mind, *wish.go_to, delta_time);
    } else {
        mind.path.known = false;
    }

    const auto* self = place_of(ent);
    paths_.set_crowd({});
    std::optional<float32> wanted_yaw;
    float32 pace = 0.0f;
    bool sharp   = false;
    if (aim && self != nullptr && flat_distance(self->position, *aim) > math::epsilon) {
        const float32 run = flat_distance(self->position, *aim);
        vec3f heading{(aim->x - self->position.x) / run, 0.0f, (aim->z - self->position.z) / run};

        // см. docs/architecture/game-ai.md#ии-и-арена
        vec3f push{0.0f, 0.0f, 0.0f};
        for (const auto& other : seen_) {
            if (other.side != self->side || other.fighter == ent) {
                continue;
            }
            const float32 near = flat_distance(other.position, self->position);
            if (near > math::epsilon && near < crowd_.spacing.separation_range) {
                const float32 press = (1.0f - (near / crowd_.spacing.separation_range)) / near;
                push = push + vec3f{
                    self->position.x - other.position.x, 0.0f, self->position.z - other.position.z
                } * press;
            }
        }
        const vec3f mixed    = heading + push * crowd_.spacing.separation_weight;
        const float32 length = math::length(mixed);
        const auto* grid     = world_->system<ecs::world_grid_system>().grid();
        if (length > math::epsilon && math::dot(mixed, heading) / length > 0.2f) {
            const vec3f aside = mixed * (1.0f / length);
            const float32 unit =
                grid != nullptr ? static_cast<float32>(grid->world_units_per_voxel()) : 0.0f;
            if (grid == nullptr || math::length(push) <= math::epsilon ||
                paths_.walks_straight(*grid, walker_of(ent), self->position, self->position + aside * unit)) {
                heading = aside;
            }
        }
        wanted_yaw = math::degrees(std::atan2(heading.x, heading.z));
        pace       = pace_behind_(ent, mind, *self, heading, delta_time);
        sharp      = grid != nullptr && !mind.path.direct &&
            run < static_cast<float32>(grid->world_units_per_voxel());

        // см. docs/architecture/game-ai.md#ии-и-арена
        if (grid != nullptr && !mind.path.direct) {
            const float32 unit = static_cast<float32>(grid->world_units_per_voxel());
            const float32 legs = walker_of(ent).leg_voxels * unit;
            const auto* body   = world_->try_get<ecs::rigid_body_state_component>(ent);
            leaps              = aim->y - self->position.y > legs + (unit * 0.25f) && run < unit * 1.75f &&
                body != nullptr && body->grounded;
        }
    } else if (wish.face) {
        wanted_yaw = math::degrees(std::atan2(wish.face->x, wish.face->z));
    }
    mind.look_pitch_degrees = 0.0f;
    if (wish.aim_at && self != nullptr && !wish.go_to) {
        constexpr float32 eye_above_feet = 30.0f;
        const vec3f from = self->position + vec3f{0.0f, eye_above_feet, 0.0f};
        const vec3f line = *wish.aim_at - from;
        const float32 flat = std::sqrt((line.x * line.x) + (line.z * line.z));
        if (flat > math::epsilon) {
            wanted_yaw              = math::degrees(std::atan2(line.x, line.z));
            mind.look_pitch_degrees = math::degrees(std::atan2(line.y, flat));
        }
    }
    // см. docs/architecture/game-ai.md#ии-и-арена
    if (wanted_yaw) {
        const float32 turn = *wanted_yaw - mind.look_yaw_degrees;
        const float32 left = math::degrees(wrapped(math::radians(turn)));
        const float32 step = mind.profile.legs.turn_degrees_per_second * delta_time;
        mind.look_yaw_degrees = sharp || std::abs(left) <= step
            ? *wanted_yaw
            : mind.look_yaw_degrees + (left > 0.0f ? step : -step);
        if (pace > 0.0f) {
            const float32 still = math::radians(*wanted_yaw - mind.look_yaw_degrees);
            frame.move_forward  = pace * std::max(std::cos(still), min_turning_pace);
        }
    }
    if (wish.back_off && wish.face && self != nullptr) {
        const auto* grid   = world_->system<ecs::world_grid_system>().grid();
        const float32 run  = math::length(vec3f{wish.face->x, 0.0f, wish.face->z});
        const float32 unit = grid != nullptr ? static_cast<float32>(grid->world_units_per_voxel()) : 0.0f;
        if (run > math::epsilon) {
            const vec3f behind = self->position -
                vec3f{wish.face->x, 0.0f, wish.face->z} * (unit * 1.5f / run);
            if (grid == nullptr || paths_.walks_straight(*grid, walker_of(ent), self->position, behind)) {
                frame.move_forward = -1.0f;
            }
        }
    }
    frame.look_yaw_degrees   = mind.look_yaw_degrees;
    frame.look_pitch_degrees = mind.look_pitch_degrees;

    input_action_mask held = 0;
    if (wish.draw) {
        held |= action_bit(input_action::attack);
    }
    if (wish.guard) {
        held |= action_bit(input_action::block);
    }
    if (wish.strike) {
        held |= action_bit(input_action::attack);
    }
    if (wish.heavy) {
        held |= action_bit(input_action::ability_1);
    }
    if (wish.charge) {
        held |= action_bit(input_action::attack);
    }
    if (wish.skill) {
        held |= action_bit(*wish.skill);
    }
    if (wish.dodge_from && self != nullptr) {
        const vec3f from{
            self->position.x - wish.dodge_from->x, 0.0f, self->position.z - wish.dodge_from->z
        };
        const float32 length = math::length(from);
        const vec3f away =
            length > math::epsilon ? from * (1.0f / length) : vec3f{0.0f, 0.0f, -1.0f};
        const vec3f left{-away.z, 0.0f, away.x};
        const auto* grid   = world_->system<ecs::world_grid_system>().grid();
        const float32 unit =
            grid != nullptr ? static_cast<float32>(grid->world_units_per_voxel()) : 0.0f;
        const vec3f aside = self->position + left * (unit * 3.0f);
        const bool room   = grid == nullptr ||
            paths_.walks_straight(*grid, walker_of(ent), self->position, aside);
        const vec3f way    = room ? left : left * -1.0f;
        const float32 yaw  = math::radians(frame.look_yaw_degrees);
        frame.move_forward = (way.x * std::sin(yaw)) + (way.z * std::cos(yaw));
        frame.move_right   = (way.x * std::cos(yaw)) - (way.z * std::sin(yaw));
        held |= action_bit(input_action::dodge);
    }
    if (leaps) {
        held |= action_bit(input_action::jump);
    }
    frame.held     = held;
    frame.pressed  = held & ~mind.held;
    frame.released = mind.held & ~held;
    mind.held      = held;
    return frame;
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_context::run_search_() -> void {
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    auto* mind       = world_->try_edit<brain_component>(searching_);
    if (grid == nullptr || mind == nullptr) {
        searching_ = {};
        return;
    }
    if (nodes_left_ == 0) {
        return;
    }

    const uint32 before = paths_.get_last_expanded();
    const auto outcome  = paths_.advance(*grid, nodes_left_, found_path_);
    nodes_left_ -= std::min(nodes_left_, paths_.get_last_expanded() - before);
    if (!outcome) {
        return;
    }

    searching_ = {};
    mind->path.points.assign(found_path_.begin(), found_path_.end());
    mind->path.at        = 0;
    mind->path.direct    = false;
    mind->path.cut_short = *outcome != path_outcome::reached;
    if (mind->path.cut_short) {
        mind->path.wait = mind->profile.legs.lost_path_seconds;
    }
}

auto brain_context::start_searches() -> void {
    searches_left_ = searches_per_tick;
    nodes_left_    = nodes_per_tick;
    if (searching_.is_valid()) {
        run_search_();
    }
}

auto brain_context::forget_search(
    ecs::entity ent
) -> void {
    if (searching_ == ent) {
        searching_ = ecs::invalid_entity;
    }
}

}  // namespace vw::game
