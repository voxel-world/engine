module vw.game;

import std;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.physics;

namespace vw::game {
namespace {

constexpr uint32 most_flight_steps = 32;
constexpr float32 thinnest_step   = 0.5f;

constexpr ecs::spatial_layer_mask struck_layers =
    ecs::spatial_layer::terrain | ecs::spatial_layer::character | ecs::spatial_layer::prop |
    ecs::spatial_layer::fixture;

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

auto projectile_system::first_hit_(
    const vec3f& from, const vec3f& to, ecs::entity ignored_owner, const flying_head* head
) -> std::optional<projectile_hit> {
    if (math::distance_squared(from, to) <= math::epsilon) {
        return std::nullopt;
    }

    const auto& tree = world_->system<ecs::spatial_system>();
    const spatial::ray path{from, to};

    candidates_.clear();
    tree.query_all(path, candidates_, struck_layers);
    if (head != nullptr) {
        const vec3f reach = head->box.axes[0] * head->box.half.x + head->box.axes[1] * head->box.half.y +
            head->box.axes[2] * head->box.half.z;
        const float32 wide = math::length(reach);
        const vec3f ends   = head->box.center + path.direction * head->travel;
        const vec3f grown{wide, wide, wide};
        const spatial::aabb swept{
            .min = vec3f{std::min(head->box.center.x, ends.x), std::min(head->box.center.y, ends.y),
                         std::min(head->box.center.z, ends.z)} - grown,
            .max = vec3f{std::max(head->box.center.x, ends.x), std::max(head->box.center.y, ends.y),
                         std::max(head->box.center.z, ends.z)} + grown,
        };
        nearby_.clear();
        tree.query_all(swept, nearby_, ecs::spatial_layer::character | ecs::spatial_layer::prop);
        for (const ecs::entity ent : nearby_) {
            if (world_->has<hurtbox_component>(ent) &&
                std::ranges::find(candidates_, ent) == candidates_.end()) {
                candidates_.push_back(ent);
            }
        }
    }
    if (ignored_owner.is_valid()) {
        std::erase_if(candidates_, [&](ecs::entity ent) { return root_of_(ent) == ignored_owner; });
    }
    // см. docs/ENGINE.md#снаряды
    std::erase_if(candidates_, [&](ecs::entity ent) {
        const auto* body = world_->try_get<humanoid_component>(root_of_(ent));
        return body != nullptr && body->is_dead();
    });

    // см. docs/ENGINE.md#касания
    std::optional<projectile_hit> boxed;
    float32 boxed_along = std::numeric_limits<float32>::max();
    std::erase_if(candidates_, [&](ecs::entity ent) {
        const auto* box = world_->try_get<hurtbox_component>(ent);
        if (box == nullptr) {
            return false;
        }
        if (box->get_owner() == ignored_owner) {
            return true;
        }

        target_boxes_.clear();
        hurtbox_boxes(*world_, ent, target_boxes_);
        for (const auto& target : target_boxes_) {
            std::optional<float32> entered;
            if (head == nullptr) {
                entered = box_entry(target, from, to);
            } else {
                const float32 thin = std::max(
                    2.0f * std::min({head->box.half.x, head->box.half.y, head->box.half.z}),
                    thinnest_step
                );
                const uint32 steps = std::clamp(
                    static_cast<uint32>(std::ceil(head->travel / thin)), 1U, most_flight_steps
                );
                for (uint32 step = 0; step <= steps && !entered; ++step) {
                    physics::oriented_box moved = head->box;
                    moved.center       = head->box.center + path.direction *
                        (head->travel * static_cast<float32>(step) / static_cast<float32>(steps));
                    if (boxes_overlap(moved, target)) {
                        const vec3f met = closest_point(target, moved.center);
                        entered = math::clamp(math::dot(met - from, path.direction), 0.0f, path.length());
                    }
                }
            }
            if (entered && *entered < boxed_along) {
                boxed_along = *entered;
                boxed       = projectile_hit{
                    .projectile = ecs::invalid_entity,
                    .owner      = ignored_owner,
                    .target     = box->get_owner(),
                    .part       = ent,
                    .point      = from + path.direction * *entered,
                    .velocity   = {0.0f, 0.0f, 0.0f},
                    .zone       = box->get_zone(),
                };
            }
        }
        return true;
    });

    const auto struck = tree.closest_voxel_hit(path, candidates_);
    if (!struck) {
        return boxed;
    }

    const auto& placed = world_->get<ecs::transform_component>(struck->ent);
    const auto& shape  = world_->get<ecs::model_component>(struck->ent);
    const mat4f placing = ecs::model_matrix(placed, shape);
    const mat4f back    = math::inverse_matrix(placing).value_or(math::identity_matrix());

    const vec3f corner{
        static_cast<float32>(struck->voxel_pos.x), static_cast<float32>(struck->voxel_pos.y),
        static_cast<float32>(struck->voxel_pos.z)
    };
    const spatial::aabb cell{.min = corner, .max = corner + vec3f{1.0f, 1.0f, 1.0f}};
    const spatial::ray inside{back * from, back * to};

    // см. docs/ENGINE.md#снаряды
    float32 entered  = 0.0f;
    const vec3f met  = inside.intersects_at(cell, entered) ? inside.point_at(entered) : cell.center();
    const float32 length = path.length();
    const float32 reach  = math::dot(placing * met - from, path.direction);
    if (reach > length) {
        return boxed;
    }
    const float32 along = math::clamp(reach, 0.0f, length);
    if (boxed && boxed_along <= along) {
        return boxed;
    }

    const auto* bounds = world_->try_get<ecs::spatial_component>(struck->ent);
    const bool ground  = bounds != nullptr && (bounds->get_layer() & ecs::spatial_layer::terrain) != 0;

    return projectile_hit{
        .projectile = ecs::invalid_entity,
        .owner      = ignored_owner,
        .target     = ground ? ecs::invalid_entity : root_of_(struck->ent),
        .part       = struck->ent,
        .point      = from + path.direction * along,
        .velocity   = {0.0f, 0.0f, 0.0f},
        .zone       = body_zone::none,
    };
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

    // см. docs/ENGINE.md#стрела-остаётся
    const float32 keep = hit.target.is_valid() ? shot.keep_in_body_ : shot.keep_in_ground_;
    shot.kept_         = shot.leaves_ && keep > 0.0f && std::bernoulli_distribution{std::min(keep, 1.0f)}(dice_);
    if (!shot.kept_) {
        break_(ent, hit.velocity);
        return;
    }
    if (!hit.target.is_valid()) {
        kept_.push_back({
            .projectile = ent,
            .at         = world_->get<ecs::transform_component>(ent).get_position(),
            .kind       = *shot.leaves_,
            .pinned     = true,
        });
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
        kept_.push_back({
            .projectile = ent,
            .at         = world_->get<ecs::transform_component>(ent).get_position(),
            .kind       = *shot.leaves_,
        });
    }
    drop_(ent);
}

auto projectile_system::break_(
    ecs::entity ent, const vec3f& velocity
) -> void {
    const auto& shown = world_->get<ecs::model_component>(ent);
    if (shown.has_model()) {
        broken_.push_back({
            .model     = shown.get_model(),
            .placement = world_->get<ecs::transform_component>(ent).get_local_matrix() *
                math::translation_matrix(-shown.get_pivot()),
            .velocity  = velocity,
        });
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
