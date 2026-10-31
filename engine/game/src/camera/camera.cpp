module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

namespace vw::game {

namespace {

auto arm_share_at(const third_person_camera_params& params, float32 pitch_degrees) -> float32 {
    const bool up       = pitch_degrees > 0.0f;
    const float32 full  = up ? params.look_up_full_degrees : params.look_down_full_degrees;
    const float32 share = up ? params.look_up_arm_share : params.look_down_arm_share;
    if (full <= 0.0f) {
        return 1.0f;
    }

    const float32 along  = math::clamp(std::abs(pitch_degrees) / full, 0.0f, 1.0f);
    const float32 smooth = along * along * (3.0f - (2.0f * along));
    return 1.0f + ((share - 1.0f) * smooth);
}

}  // namespace

third_person_camera_controller::third_person_camera_controller(
    ecs::world& world, third_person_camera_params params
)
    : world_(&world), params_(params), actual_arm_length_(params.arm_length) {}

auto third_person_camera_controller::update(
    ecs::entity target, float32 look_yaw_degrees, float32 look_pitch_degrees, float32 zoom_delta,
    bool over_shoulder, float32 delta_time
) -> void {
    params_.arm_length -= zoom_delta * params_.zoom_speed;
    params_.arm_length =
        math::clamp(params_.arm_length, params_.arm_length_min, params_.arm_length_max);

    auto& registry = world_->registry();
    if (!registry.has<ecs::transform_component>(target)) {
        return;
    }

    target_ = target;

    auto player_pos = ecs::shown_position_of(*world_, target);

    // см. docs/architecture/game-controls.md#ввод-движение-и-камера
    const bool jumped = std::abs(player_pos.y - followed_height_) > params_.height_snap_distance;
    if (!height_known_ || jumped || params_.height_follow_seconds <= 0.0f || delta_time <= 0.0f) {
        followed_height_ = player_pos.y;
        height_known_    = true;
    } else {
        followed_height_ += (player_pos.y - followed_height_) *
                            (1.0f - std::exp(-delta_time / params_.height_follow_seconds));
    }
    player_pos.y = followed_height_;
    const vec3f chest       = player_pos + params_.target_offset * 0.5f;
    const vec3f wanted_head = player_pos + params_.target_offset;
    const float32 neck      = math::length(wanted_head - chest);
    const vec3f head        = neck > math::epsilon
        ? chest + (wanted_head - chest) * (free_length_(chest, wanted_head) / neck)
        : wanted_head;

    const float32 yaw_rad   = math::radians(look_yaw_degrees);
    const float32 pitch_rad = math::radians(look_pitch_degrees);

    const float32 shoulder_goal = over_shoulder ? 1.0f : 0.0f;
    const float32 follow        = params_.shoulder_follow_seconds > 0.0f
        ? 1.0f - std::exp(-delta_time / params_.shoulder_follow_seconds)
        : 1.0f;
    shoulder_share_ += (shoulder_goal - shoulder_share_) * follow;

    const vec3f aside{std::cos(yaw_rad), 0.0f, -std::sin(yaw_rad)};
    const vec3f shoulder = aside * params_.shoulder_offset + vec3f{0.0f, params_.shoulder_rise, 0.0f};

    const vec3f wanted_pivot =
        head + vec3f{0.0f, params_.pivot_rise, 0.0f} + shoulder * shoulder_share_;
    const float32 pivot_reach = math::length(wanted_pivot - head);
    const vec3f pivot = pivot_reach > math::epsilon
        ? head + (wanted_pivot - head) * (free_length_(head, wanted_pivot) / pivot_reach)
        : head;

    const float32 shouldered_arm =
        params_.arm_length +
        (std::min(params_.shoulder_arm_length, params_.arm_length) - params_.arm_length) *
            shoulder_share_;
    const float32 wanted_arm = shouldered_arm * arm_share_at(params_, look_pitch_degrees);

    const vec3f arm_dir{
        -std::sin(yaw_rad) * std::cos(pitch_rad),
        -std::sin(pitch_rad),
        -std::cos(yaw_rad) * std::cos(pitch_rad)
    };
    const vec3f look_dir = arm_dir * -1.0f;
    const vec3f above    = math::cross(aside, look_dir);

    // см. docs/architecture/game-controls.md#ввод-движение-и-камера
    float32 free_arm = free_length_(pivot, pivot + arm_dir * wanted_arm);
    const std::array<vec3f, 4> probes{
        aside * params_.probe_radius, aside * -params_.probe_radius,
        above * params_.probe_radius, above * -params_.probe_radius
    };
    for (const auto& probe : probes) {
        free_arm = std::min(free_arm, free_length_(pivot, pivot + probe + arm_dir * wanted_arm));
    }

    const float32 free_share = wanted_arm > math::epsilon ? free_arm / wanted_arm : 1.0f;
    if (free_share < held_arm_share_ || params_.arm_return_seconds <= 0.0f) {
        held_arm_share_ = free_share;
    } else {
        held_arm_share_ +=
            (free_share - held_arm_share_) * (1.0f - std::exp(-delta_time / params_.arm_return_seconds));
    }

    actual_arm_length_ = wanted_arm * held_arm_share_;
    const float32 horizontal_dist = std::sqrt(look_dir.x * look_dir.x + look_dir.z * look_dir.z);
    pose_.position      = pivot + arm_dir * actual_arm_length_;
    pose_.pitch_degrees = std::atan2(look_dir.y, horizontal_dist) * 180.0f / math::pi;
    pose_.yaw_degrees   = std::atan2(look_dir.x, look_dir.z) * 180.0f / math::pi;
    shake_(delta_time);
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto third_person_camera_controller::shake_(
    float32 delta_time
) -> void {
    constexpr float32 sideways_rate = 61.0f;
    constexpr float32 upward_rate   = 47.0f;
    shown_pose_                     = pose_;
    const auto* impacts             = world_->try_system<impact_system>();
    const float32 shake             = impacts != nullptr ? impacts->shake_of(target_) : 0.0f;
    if (shake <= 0.0f) {
        return;
    }
    shake_clock_ += delta_time;
    const float32 pitch = math::radians(pose_.pitch_degrees);
    const float32 yaw   = math::radians(pose_.yaw_degrees);
    const vec3f forward = math::normalize(
        vec3f{std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)}
    );
    const vec3f right{std::cos(yaw), 0.0f, -std::sin(yaw)};
    const vec3f up       = math::normalize(math::cross(forward, right));
    shown_pose_.position = pose_.position + right * (std::sin(shake_clock_ * sideways_rate) * shake) +
        up * (std::cos(shake_clock_ * upward_rate) * shake);
}

auto third_person_camera_controller::free_length_(const vec3f& from, const vec3f& to) -> float32 {
    const float32 whole = math::length(to - from);
    if (whole <= math::epsilon) {
        return 0.0f;
    }

    // см. docs/architecture/game-controls.md#ввод-движение-и-камера
    constexpr auto camera_layers = static_cast<physics::layer_mask>(ecs::spatial_layer::fixture);
    const auto* grid             = world_->system<ecs::world_grid_system>().grid();
    std::optional<ecs::grid_voxels> ground;
    if (grid != nullptr) {
        ground.emplace(*grid);
    }
    const physics::voxel_field* voxels = ground ? &*ground : nullptr;

    const auto& space = world_->system<ecs::physics_system>().space();
    const auto hit    = space.cast_ray(voxels, from, to, camera_layers);
    if (!hit) {
        return whole;
    }
    return math::clamp((hit->share * whole) - params_.collision_skin, 0.0f, whole);
}

auto third_person_camera_controller::get_pose() const -> const ecs::camera_pose& {
    return pose_;
}

auto third_person_camera_controller::get_shown_pose() const -> const ecs::camera_pose& {
    return shown_pose_;
}

auto third_person_camera_controller::get_params() -> third_person_camera_params& {
    return params_;
}

auto third_person_camera_controller::get_actual_arm_length() const -> float32 {
    return actual_arm_length_;
}

auto third_person_camera_controller::get_shoulder_share() const -> float32 {
    return shoulder_share_;
}

}  // namespace vw::game
