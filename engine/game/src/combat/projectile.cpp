module vw.game;

import std;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::game {
namespace {

auto facing_along(
    const vec3f& direction
) -> quat {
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

auto facing_along(
    const vec3f& direction, const vec3f& side
) -> quat {
    const quat facing  = facing_along(direction);
    const vec3f across = turned(facing, {1.0f, 0.0f, 0.0f});
    const vec3f above  = turned(facing, {0.0f, 1.0f, 0.0f});
    const float32 half = std::atan2(math::dot(side, above), math::dot(side, across)) * 0.5f;
    return math::normalize(facing * quat{0.0f, 0.0f, std::sin(half), std::cos(half)});
}

auto tip_reach(
    const ecs::model_component& shape
) -> float32 {
    const auto model = shape.read();
    if (!model.valid()) {
        return 0.0f;
    }
    const float32 unit = static_cast<float32>(model.world_units_per_voxel());
    return (static_cast<float32>(model.size().z) - model.pivot().z) * unit;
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
        top = links->parent;
    }
}

auto projectile_system::first_hit(
    const vec3f& from, const vec3f& to, ecs::entity ignored_owner
) -> std::optional<projectile_hit> {
    return first_hit_(from, to, ignored_owner, nullptr);
}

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
    const auto* fighter = world_->try_get<body_status_component>(holder);
    return fighter == nullptr || !fighter->dead;
}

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
    const physics::body_filter counts  = [&](physics::body_id body) {
        return counts_(body, ignored_owner);
    };
    const auto struck = static_cast<physics::layer_mask>(
        world_->resource<game_layers>().limb | ecs::spatial_layer::prop |
        ecs::spatial_layer::fixture
    );

    std::optional<physics::query_hit> nearest =
        physics.space().cast_ray(voxels, from, to, struck, counts);
    float32 along = nearest ? nearest->share * length : length;
    if (head != nullptr) {
        auto swept =
            physics.space().sweep(voxels, head->box, direction * head->travel, struck, counts);
        if (swept && swept->is_voxel() && !voxels->solid_at(swept->cell)) {
            swept.reset();
        }
        if (swept) {
            const float32 reach =
                math::clamp(math::dot(swept->point - from, direction), 0.0f, length);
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
        const ecs::entity ent =
            ecs::physics_system::owner_entity(physics.space().owner_of(nearest->body));
        const auto* box = world_->try_get<hurtbox_component>(ent);
        found.target    = box != nullptr ? box->get_owner() : root_of_(ent);
        found.part      = ent;
        found.zone      = box != nullptr ? box->get_zone() : body_zone::none;
    }
    return found;
}

auto projectile_system::launch(
    const projectile_launch& shot
) -> ecs::entity {
    if (shot.model.id() != ::vw::content::model_id{} && !shot.model.valid()) {
        return ecs::invalid_entity;
    }
    const auto ent =
        world_->create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .with<ecs::model_component>()
            .get_entity();

    if (shot.model.valid() && !world_->system<ecs::model_system>().assign_static(ent, shot.model)) {
        world_->destroy(ent);
        return ecs::invalid_entity;
    }
    world_->edit<ecs::spatial_component>(ent).layer = world_->resource<game_layers>().projectile;
    world_->edit<ecs::transform_component>(ent).set_position(shot.position);
    world_->edit<ecs::transform_component>(ent).set_rotation(facing_along(shot.velocity));

    if (!shot.boxes.empty()) {
        world_->modify(ent).with(ecs::collider_component{shot.boxes});
    }

    projectile_component flying;
    flying.owner          = shot.owner;
    flying.weight         = shot.weight;
    flying.velocity       = shot.velocity;
    flying.leaves         = shot.leaves;
    flying.keep_in_ground = shot.keep_in_ground;
    flying.keep_in_body   = shot.keep_in_body;
    world_->modify(ent).with<projectile_component>(std::move(flying));

    ++launched_count_;
    return ent;
}

auto projectile_system::fly_(
    ecs::entity ent, projectile_component& shot, float32 delta_time
) -> void {
    shot.age_seconds += delta_time;
    if (shot.age_seconds > tuning_.flight_seconds) {
        drop_(ent);
        return;
    }
    ++flying_count_;

    const float32 gravity =
        world_->system<ecs::physics_system>().get_gravity() * tuning_.gravity_scale;
    shot.velocity.y += gravity * delta_time;

    const float32 speed = math::length(shot.velocity);
    if (speed <= math::epsilon) {
        return;
    }
    const vec3f heading = shot.velocity / speed;
    const float32 tip   = tip_reach(world_->get<ecs::model_component>(ent));

    const vec3f from = world_->get<ecs::transform_component>(ent).get_position();
    const vec3f to   = from + shot.velocity * delta_time;

    std::optional<flying_head> head;
    if (const auto box = dealing_box(*world_, ent)) {
        head = flying_head{.box = *box, .travel = speed * delta_time};
    }
    auto hit = first_hit_(from, to + heading * tip, shot.owner, head ? &*head : nullptr);
    if (hit) {
        hit->projectile   = ent;
        hit->velocity     = shot.velocity;
        hit->multiplier   = shot.weight.multiplier;
        hit->power        = shot.weight.power;
        hit->root_seconds = shot.weight.root_seconds;
        hit->stun_seconds = shot.weight.stun_seconds;
        world_->edit<ecs::transform_component>(ent).set_position(
            hit->point - heading * (tip - tuning_.sink_units)
        );
        world_->edit<ecs::transform_component>(ent).set_rotation(facing_along(heading));
        stick_(ent, shot, *hit);
        return;
    }

    world_->edit<ecs::transform_component>(ent).set_position(to);
    world_->edit<ecs::transform_component>(ent).set_rotation(facing_along(heading));
}

auto projectile_system::stick_(
    ecs::entity ent, projectile_component& shot, const projectile_hit& hit
) -> void {
    shot.stuck       = true;
    shot.stuck_in    = hit.target;
    shot.velocity    = {0.0f, 0.0f, 0.0f};
    shot.age_seconds = 0.0f;
    if (hit.target.is_valid()) {
        ++entity_hit_count_;
    }
    world_->post_tick_event(hit);

    const float32 keep = hit.target.is_valid() ? shot.keep_in_body : shot.keep_in_ground;
    auto& dice         = world_->system<dice_system>().dice_for(dice_stream::projectile);
    shot.kept          = shot.leaves && keep > 0.0f && dice.chance(keep);
    if (!shot.kept) {
        break_(ent, hit.velocity);
        return;
    }
    if (!hit.target.is_valid()) {
        const projectile_kept pinned{
            .projectile = ent,
            .at         = world_->get<ecs::transform_component>(ent).get_position(),
            .cell       = hit.cell,
            .kind       = *shot.leaves,
            .pinned     = true,
        };
        world_->post_tick_event(pinned);
        return;
    }

    const bool by_part = hit.part.is_valid() && world_->has<ecs::transform_component>(hit.part);
    shot.carried_by    = by_part ? hit.part : hit.target;

    const auto& own = world_->get<ecs::transform_component>(ent);
    const mat4f back =
        math::inverse_matrix(ecs::world_matrix_of(*world_, shot.carried_by))
            .value_or(math::identity_matrix());
    const vec3f ahead = turned(own.get_rotation(), {0.0f, 0.0f, 1.0f});
    const vec3f side  = turned(own.get_rotation(), {1.0f, 0.0f, 0.0f});
    shot.held_at      = back * own.get_position();
    shot.held_heading = (back * (own.get_position() + ahead)) - shot.held_at;
    shot.held_side    = (back * (own.get_position() + side)) - shot.held_at;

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
    if (!shot.stuck_in.is_valid()) {
        return;
    }
    shot.age_seconds += delta_time;
    if (shot.age_seconds > tuning_.stuck_seconds) {
        let_go_(ent, shot);
        return;
    }

    const bool held =
        world_->registry().alive(shot.stuck_in) && world_->registry().alive(shot.carried_by);
    const auto* carrier =
        held ? world_->try_get<ecs::transform_component>(shot.carried_by) : nullptr;
    const auto* body = held ? world_->try_get<body_status_component>(shot.stuck_in) : nullptr;
    if (carrier == nullptr || (body != nullptr && body->dead)) {
        let_go_(ent, shot);
        return;
    }

    const mat4f& placing = ecs::world_matrix_of(*world_, shot.carried_by);
    const vec3f at       = placing * shot.held_at;
    world_->edit<ecs::transform_component>(ent).set_position(at);
    world_->edit<ecs::transform_component>(ent).set_rotation(facing_along(
        (placing * (shot.held_at + shot.held_heading)) - at,
        (placing * (shot.held_at + shot.held_side)) - at
    ));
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
    if (shot.kept && shot.leaves) {
        const projectile_kept fallen{
            .projectile = ent,
            .at         = world_->get<ecs::transform_component>(ent).get_position(),
            .kind       = *shot.leaves,
        };
        world_->post_tick_event(fallen);
    }
    drop_(ent);
}

auto projectile_system::break_(
    ecs::entity ent, const vec3f& velocity
) -> void {
    const auto& shown = world_->get<ecs::model_component>(ent);
    if (auto version = world_->system<ecs::model_system>().capture(ent)) {
        projectile_broken gone{
            .model     = std::move(*version),
            .placement = world_->get<ecs::world_transform_component>(ent).local *
                math::translation_matrix(-shown.get_pivot()),
            .velocity = velocity,
        };
        world_->post_tick_event(std::move(gone));
    }
    drop_(ent);
}

auto projectile_system::update(
    float32 delta_time
) -> void {
    flying_count_ = 0;

    world_->registry().for_each<projectile_component>(
        [&](ecs::entity ent, projectile_component& shot) {
            if (std::ranges::contains(dropped_, ent)) {
                return;
            }
            if (shot.stuck) {
                hold_(ent, shot, delta_time);
            } else {
                fly_(ent, shot, delta_time);
            }
        }
    );

    for (const ecs::entity ent : dropped_) {
        if (world_->registry().alive(ent)) {
            world_->destroy(ent);
        }
    }
    dropped_.clear();
}

}  // namespace vw::game
