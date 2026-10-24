module vw.game;

import std;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.physics;

namespace vw::game {
namespace {

constexpr auto struck_layers = static_cast<physics::layer_mask>(
    ecs::spatial_layer::limb | ecs::spatial_layer::prop | ecs::spatial_layer::fixture
);

auto reversed(const quat& q) -> quat {
    return {-q.x, -q.y, -q.z, q.w};
}

auto facing_along(const vec3f& direction) -> quat {
    const vec3f ahead{0.0f, 0.0f, 1.0f};
    const float32 length = math::length(direction);
    if (length <= math::epsilon) {
        return {0.0f, 0.0f, 0.0f, 1.0f};
    }
    const vec3f towards  = direction / length;
    const float32 cosine = math::dot(ahead, towards);
    if (cosine < -1.0f + 1.0e-5f) {
        return {0.0f, 1.0f, 0.0f, 0.0f};
    }
    const vec3f axis = math::cross(ahead, towards);
    return math::normalize(quat{axis.x, axis.y, axis.z, 1.0f + cosine});
}

auto tip_reach(const ecs::model_component& shape) -> float32 {
    const auto& model = shape.get_model();
    if (!model) {
        return 0.0f;
    }
    const float32 unit = static_cast<float32>(model->world_units_per_voxel());
    return (static_cast<float32>(model->size().z) - model->pivot().z) * unit;
}

}  // namespace

projectile_system::projectile_system(
    ecs::world& w
)
    : world_{&w} {}

auto projectile_system::root_of_(
    ecs::entity ent
) const -> ecs::entity {
    ecs::entity top = ent;
    while (true) {
        const auto* links = world_->try_get<ecs::hierarchy_component>(top);
        if (links == nullptr || !links->has_parent()) {
            return top;
        }
        top = links->get_parent();
    }
}

auto projectile_system::first_hit(
    const vec3f& from, const vec3f& to, ecs::entity ignored_owner
) -> std::optional<projectile_hit> {
    return first_hit_(from, to, ignored_owner, nullptr);
}

// см. docs/ENGINE.md#снаряды
auto projectile_system::counts_(
    physics::body_id body, ecs::entity shooter
) const -> bool {
    const auto& space     = world_->system<ecs::physics_system>().space();
    const ecs::entity ent = ecs::physics_system::owner_entity(space.owner_of(body));
    if (!world_->registry().alive(ent)) {
        return false;
    }
    const ecs::entity root   = root_of_(ent);
    const auto* box          = world_->try_get<hurtbox_component>(ent);
    const ecs::entity holder = box != nullptr ? box->get_owner() : root;
    if (shooter.is_valid() && (root == shooter || holder == shooter)) {
        return false;
    }
    const auto* fighter = world_->try_get<humanoid_component>(holder);
    return fighter == nullptr || !fighter->is_dead();
}

// см. docs/ENGINE.md#касания
auto projectile_system::first_hit_(
    const vec3f& from, const vec3f& to, ecs::entity ignored_owner, const flying_head* head
) -> std::optional<projectile_hit> {
    const float32 length = math::distance(from, to);
    if (length <= math::epsilon) {
        return std::nullopt;
    }
    const vec3f direction = (to - from) / length;

    const auto& physics = world_->system<ecs::physics_system>();
    const auto* grid    = world_->system<ecs::world_grid_system>().grid();
    std::optional<ecs::grid_voxels> ground;
    if (grid != nullptr) {
        ground.emplace(*grid);
    }
    const physics::voxel_field* voxels = ground ? &*ground : nullptr;
    const physics::body_filter counts  = [&](physics::body_id body) { return counts_(body, ignored_owner); };

    std::optional<physics::query_hit> nearest = physics.space().cast_ray(voxels, from, to, struck_layers, counts);
    float32 along = nearest ? nearest->share * length : length;
    if (head != nullptr) {
        auto swept = physics.space().sweep(voxels, head->box, direction * head->travel, struck_layers, counts);
        if (swept && swept->is_voxel() && !voxels->solid_at(swept->cell)) {
            swept.reset();
        }
        if (swept) {
            const float32 reach = math::clamp(math::dot(swept->point - from, direction), 0.0f, length);
            if (!nearest || reach < along) {
                nearest = swept;
                along   = reach;
            }
        }
    }
    if (!nearest) {
        return std::nullopt;
    }

    projectile_hit found{
        .projectile = ecs::invalid_entity,
        .owner      = ignored_owner,
        .point      = from + direction * along,
        .velocity   = {0.0f, 0.0f, 0.0f},
        .cell       = nearest->cell,
    };
    if (!nearest->is_voxel()) {
        const ecs::entity ent = ecs::physics_system::owner_entity(physics.space().owner_of(nearest->body));
        const auto* box       = world_->try_get<hurtbox_component>(ent);
        found.target          = box != nullptr ? box->get_owner() : root_of_(ent);
        found.part            = ent;
        found.zone            = box != nullptr ? box->get_zone() : body_zone::none;
    }
    return found;
}

auto projectile_system::launch(
    const projectile_launch& shot
) -> ecs::entity {
    const auto ent = world_->create()
        .with<ecs::hierarchy_component>()
        .with<ecs::transform_component>()
        .with<ecs::spatial_component>()
        .with<ecs::model_component>()
        .get_entity();

    world_->system<ecs::model_system>().modify(ent).set_model(shot.model);
    world_->system<ecs::spatial_system>().modify(ent).set_layer(ecs::spatial_layer::projectile);
    world_->system<ecs::transform_system>()
        .modify(ent)
        .set_position(shot.position)
        .set_rotation(facing_along(shot.velocity));

    if (!shot.boxes.empty()) {
        world_->modify(ent).with(ecs::collider_component{shot.boxes});
    }

    projectile_component flying;
    flying.owner_          = shot.owner;
    flying.weight_         = shot.weight;
    flying.velocity_       = shot.velocity;
    flying.leaves_         = shot.leaves;
    flying.keep_in_ground_ = shot.keep_in_ground;
    flying.keep_in_body_   = shot.keep_in_body;
    world_->modify(ent).with<projectile_component>(std::move(flying));

    ++launched_count_;
    return ent;
}

auto projectile_system::fly_(
    ecs::entity ent, projectile_component& shot, float32 delta_time
) -> void {
    shot.age_seconds_ += delta_time;
    if (shot.age_seconds_ > tuning_.flight_seconds) {
        drop_(ent);
        return;
    }
    ++flying_count_;

    const float32 gravity =
        world_->system<ecs::physics_system>().get_gravity() * tuning_.gravity_scale;
    shot.velocity_.y += gravity * delta_time;

    const float32 speed = math::length(shot.velocity_);
    if (speed <= math::epsilon) {
        return;
    }
    const vec3f heading = shot.velocity_ / speed;
    const float32 tip   = tip_reach(world_->get<ecs::model_component>(ent));

    const vec3f from = world_->get<ecs::transform_component>(ent).get_position();
    const vec3f to   = from + shot.velocity_ * delta_time;

    // см. docs/ENGINE.md#касания
    std::optional<flying_head> head;
    if (const auto box = dealing_box(*world_, ent)) {
        head = flying_head{.box = *box, .travel = speed * delta_time};
    }
    auto hit = first_hit_(from, to + heading * tip, shot.owner_, head ? &*head : nullptr);
    if (hit) {
        hit->projectile = ent;
        hit->velocity   = shot.velocity_;
        hit->multiplier = shot.weight_.multiplier;
        hit->power      = shot.weight_.power;
        hit->root_seconds = shot.weight_.root_seconds;
        hit->stun_seconds = shot.weight_.stun_seconds;
        world_->system<ecs::transform_system>()
            .modify(ent)
            .set_position(hit->point - heading * (tip - tuning_.sink_units))
            .set_rotation(facing_along(heading));
        stick_(ent, shot, *hit);
        return;
    }

    world_->system<ecs::transform_system>()
        .modify(ent)
        .set_position(to)
        .set_rotation(facing_along(heading));
}

auto projectile_system::stick_(
    ecs::entity ent, projectile_component& shot, const projectile_hit& hit
) -> void {
    shot.stuck_       = true;
    shot.stuck_in_    = hit.target;
    shot.velocity_    = {0.0f, 0.0f, 0.0f};
    shot.age_seconds_ = 0.0f;
    if (hit.target.is_valid()) {
        ++entity_hit_count_;
    }
    hits_.push_back(hit);
    world_->post_tick_event(hit);

    // см. docs/ENGINE.md#стрела-остаётся
    const float32 keep = hit.target.is_valid() ? shot.keep_in_body_ : shot.keep_in_ground_;
    auto& dice         = world_->system<dice_system>().dice_for(dice_stream::projectile);
    shot.kept_         = shot.leaves_ && keep > 0.0f && dice.chance(keep);
    if (!shot.kept_) {
        break_(ent, hit.velocity);
        return;
    }
    if (!hit.target.is_valid()) {
        const projectile_kept pinned{
            .projectile = ent,
            .at         = world_->get<ecs::transform_component>(ent).get_position(),
            .cell       = hit.cell,
            .kind       = *shot.leaves_,
            .pinned     = true,
        };
        kept_.push_back(pinned);
        world_->post_tick_event(pinned);
        return;
    }

    // см. docs/ENGINE.md#снаряды
    const bool by_part = hit.part.is_valid() && world_->has<ecs::transform_component>(hit.part);
    shot.carried_by_   = by_part ? hit.part : hit.target;

    const auto& carrier = world_->get<ecs::transform_component>(shot.carried_by_);
    const auto& own     = world_->get<ecs::transform_component>(ent);
    const mat4f back    =
        math::inverse_matrix(carrier.get_world_matrix()).value_or(math::identity_matrix());
    const vec3f ahead   = turned(own.get_rotation(), {0.0f, 0.0f, 1.0f});
    shot.held_at_       = back * own.get_position();
    shot.held_heading_  = (back * (own.get_position() + ahead)) - shot.held_at_;

    stuck_.push_back(ent);
    while (stuck_.size() > tuning_.stuck_limit) {
        const ecs::entity oldest = stuck_.front();
        if (const auto* held = world_->try_get<projectile_component>(oldest)) {
            let_go_(oldest, *held);
        } else {
            drop_(oldest);
        }
    }
}

auto projectile_system::hold_(
    ecs::entity ent, projectile_component& shot, float32 delta_time
) -> void {
    if (!shot.stuck_in_.is_valid()) {
        return;
    }
    shot.age_seconds_ += delta_time;
    if (shot.age_seconds_ > tuning_.stuck_seconds) {
        let_go_(ent, shot);
        return;
    }

    const bool held = world_->registry().alive(shot.stuck_in_) &&
        world_->registry().alive(shot.carried_by_);
    const auto* carrier = held ? world_->try_get<ecs::transform_component>(shot.carried_by_) : nullptr;
    const auto* body    = held ? world_->try_get<humanoid_component>(shot.stuck_in_) : nullptr;
    if (carrier == nullptr || (body != nullptr && body->is_dead())) {
        let_go_(ent, shot);
        return;
    }

    const mat4f& placing = carrier->get_world_matrix();
    const vec3f at       = placing * shot.held_at_;
    world_->system<ecs::transform_system>()
        .modify(ent)
        .set_position(at)
        .set_rotation(facing_along((placing * (shot.held_at_ + shot.held_heading_)) - at));
}

auto projectile_system::drop_(
    ecs::entity ent
) -> void {
    dropped_.push_back(ent);
    std::erase(stuck_, ent);
}

auto projectile_system::let_go_(
    ecs::entity ent, const projectile_component& shot
) -> void {
    if (shot.kept_ && shot.leaves_) {
        const projectile_kept fallen{
            .projectile = ent,
            .at         = world_->get<ecs::transform_component>(ent).get_position(),
            .kind       = *shot.leaves_,
        };
        kept_.push_back(fallen);
        world_->post_tick_event(fallen);
    }
    drop_(ent);
}

auto projectile_system::break_(
    ecs::entity ent, const vec3f& velocity
) -> void {
    const auto& shown = world_->get<ecs::model_component>(ent);
    if (shown.has_model()) {
        const projectile_broken gone{
            .model     = shown.get_model(),
            .placement = world_->get<ecs::transform_component>(ent).get_local_matrix() *
                math::translation_matrix(-shown.get_pivot()),
            .velocity  = velocity,
        };
        broken_.push_back(gone);
        world_->post_tick_event(gone);
    }
    drop_(ent);
}

auto projectile_system::update(
    float32 delta_time
) -> void {
    hits_.clear();
    kept_.clear();
    broken_.clear();
    flying_count_ = 0;

    world_->for_each<projectile_component>([&](ecs::entity ent, projectile_component& shot) {
        if (std::ranges::contains(dropped_, ent)) {
            return;
        }
        if (shot.stuck_) {
            hold_(ent, shot, delta_time);
        } else {
            fly_(ent, shot, delta_time);
        }
    });

    for (const ecs::entity ent : dropped_) {
        if (world_->registry().alive(ent)) {
            world_->destroy(ent);
        }
    }
    dropped_.clear();
}

}  // namespace vw::game
