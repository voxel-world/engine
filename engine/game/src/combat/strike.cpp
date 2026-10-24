module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

namespace vw::game {
namespace {

constexpr uint32 most_sweep_steps  = 16;
constexpr float32 thinnest_step    = 0.5f;
constexpr auto struck_layers       = static_cast<physics::layer_mask>(ecs::spatial_layer::limb);

auto between(const physics::oriented_box& before, const physics::oriented_box& now, float32 share) -> physics::oriented_box {
    physics::oriented_box mixed = now;
    mixed.center       = before.center + (now.center - before.center) * share;

    const vec3f first  = before.axes[0] + (now.axes[0] - before.axes[0]) * share;
    const vec3f second = before.axes[1] + (now.axes[1] - before.axes[1]) * share;
    if (math::length(first) <= math::epsilon) {
        return mixed;
    }
    mixed.axes[0]     = math::normalize(first);
    const vec3f level = second - mixed.axes[0] * math::dot(second, mixed.axes[0]);
    if (math::length(level) <= math::epsilon) {
        return now;
    }
    mixed.axes[1]      = math::normalize(level);
    const vec3f third  = math::cross(mixed.axes[0], mixed.axes[1]);
    const bool flipped = math::dot(third, now.axes[2]) < 0.0f;
    mixed.axes[2]      = flipped ? third * -1.0f : third;
    return mixed;
}

}  // namespace

// см. docs/ENGINE.md#коллайдер
auto placed_box(
    const mat4f& node, const ecs::collider_box& box
) -> physics::oriented_box {
    physics::oriented_box placed;
    placed.center = node * box.position;

    const std::array<vec3f, 3> units{
        vec3f{1.0f, 0.0f, 0.0f}, vec3f{0.0f, 1.0f, 0.0f}, vec3f{0.0f, 0.0f, 1.0f}
    };
    const std::array<float32, 3> sizes{box.size.x, box.size.y, box.size.z};
    std::array<float32, 3> halves{};
    for (std::size_t index = 0; index < units.size(); ++index) {
        const vec3f along    = (node * (box.position + turned(box.rotation, units[index]))) - placed.center;
        const float32 length = math::length(along);
        placed.axes[index]   = length > math::epsilon ? along / length : units[index];
        halves[index]        = 0.5f * sizes[index] * length;
    }
    placed.half = {halves[0], halves[1], halves[2]};
    return placed;
}

auto hurtbox_boxes(
    const ecs::world& w, ecs::entity part, std::vector<physics::oriented_box>& out
) -> void {
    const auto* placed = w.try_get<ecs::transform_component>(part);
    const auto* box    = w.try_get<hurtbox_component>(part);
    if (placed == nullptr || box == nullptr) {
        return;
    }

    if (box->get_shape() == hurtbox_shape::authored) {
        const auto* authored = w.try_get<ecs::collider_component>(part);
        if (authored == nullptr) {
            return;
        }
        for (const auto& shape : authored->get_boxes()) {
            if (ecs::has_flag(shape.flags, ecs::collider_flags::takes_hits)) {
                out.push_back(placed_box(placed->get_world_matrix(), shape));
            }
        }
        return;
    }

    const auto* shape = w.try_get<ecs::model_component>(part);
    if (shape == nullptr || !shape->get_model()) {
        return;
    }
    const vec3i size = shape->get_model()->size();
    const vec3f full{static_cast<float32>(size.x), static_cast<float32>(size.y), static_cast<float32>(size.z)};
    out.push_back(placed_box(
        ecs::model_matrix(*placed, *shape), ecs::collider_box{.position = full * 0.5f, .size = full}
    ));
}

auto dealing_box(
    const ecs::world& w, ecs::entity item, std::string_view name
) -> std::optional<physics::oriented_box> {
    const auto* placed   = w.try_get<ecs::transform_component>(item);
    const auto* authored = w.try_get<ecs::collider_component>(item);
    if (placed == nullptr || authored == nullptr) {
        return std::nullopt;
    }
    for (const auto& shape : authored->get_boxes()) {
        if (ecs::has_flag(shape.flags, ecs::collider_flags::deals_hits) &&
            (name.empty() || shape.name == name)) {
            return placed_box(placed->get_world_matrix(), shape);
        }
    }
    return std::nullopt;
}

auto hurtbox_entry(
    const ecs::world& w, ecs::entity part, const vec3f& from, const vec3f& to, float32 radius
) -> std::optional<float32> {
    std::vector<physics::oriented_box> boxes;
    hurtbox_boxes(w, part, boxes);

    std::optional<float32> nearest;
    for (const auto& box : boxes) {
        const auto entered = box_entry(grown(box, radius), from, to);
        if (entered && (!nearest || *entered < *nearest)) {
            nearest = entered;
        }
    }
    return nearest;
}

strike_system::strike_system(
    ecs::world& w
)
    : world_{&w} {}

auto strike_system::fit(
    ecs::entity weapon, ecs::entity owner
) -> void {
    if (!weapon.is_valid()) {
        return;
    }
    strike_component state;
    state.owner_ = owner;
    world_->modify(weapon).with<strike_component>(std::move(state));
}

auto strike_system::swing(
    ecs::entity weapon, bool open, uint32 swing, const strike_weight& weight, std::string_view box
) -> void {
    auto* state = world_->try_get<strike_component>(weapon);
    if (state == nullptr) {
        return;
    }
    if (state->swing_ != swing || state->box_ != box) {
        state->swing_ = swing;
        state->box_   = box;
        state->touched_.clear();
        state->swept_ = false;
    }
    state->open_   = open;
    state->weight_ = weight;
}

auto strike_system::box_of(
    ecs::entity weapon
) const -> std::optional<physics::oriented_box> {
    const auto* state = world_->try_get<strike_component>(weapon);
    if (state == nullptr) {
        return std::nullopt;
    }
    const auto box = dealing_box(*world_, weapon, state->box_);
    return box ? std::optional{grown(*box, tuning_.padding)} : std::nullopt;
}

// см. docs/ENGINE.md#касания
auto strike_system::sweep_(
    ecs::entity weapon, strike_component& state, const physics::oriented_box& now
) -> void {
    const physics::oriented_box before = state.swept_ ? state.swept_from_ : now;
    const auto was            = corners_of(before);
    const auto is             = corners_of(now);

    float32 travel = 0.0f;
    spatial::aabb reach{.min = is[0], .max = is[0]};
    for (std::size_t index = 0; index < is.size(); ++index) {
        travel = std::max(travel, math::length(is[index] - was[index]));
        for (const vec3f& point : {was[index], is[index]}) {
            reach.min = {std::min(reach.min.x, point.x), std::min(reach.min.y, point.y),
                         std::min(reach.min.z, point.z)};
            reach.max = {std::max(reach.max.x, point.x), std::max(reach.max.y, point.y),
                         std::max(reach.max.z, point.z)};
        }
    }
    const float32 thin = std::max(
        2.0f * std::min({now.half.x, now.half.y, now.half.z}), thinnest_step
    );
    const uint32 steps = std::clamp(
        static_cast<uint32>(std::ceil(travel / thin)), 1U, most_sweep_steps
    );

    const auto& space = world_->system<ecs::physics_system>().space();
    met_bodies_.clear();
    static_cast<void>(space.overlap(
        nullptr, physics::upright_box(reach.min, reach.max), struck_layers, met_bodies_
    ));
    candidates_.clear();
    for (const physics::body_id body : met_bodies_) {
        candidates_.push_back(ecs::physics_system::owner_entity(space.owner_of(body)));
    }
    std::sort(candidates_.begin(), candidates_.end());
    candidates_.erase(std::unique(candidates_.begin(), candidates_.end()), candidates_.end());

    for (uint32 step = 1; step <= steps; ++step) {
        const float32 share = static_cast<float32>(step) / static_cast<float32>(steps);
        const auto blade    = between(before, now, share);

        for (const ecs::entity part : candidates_) {
            const auto* box = world_->try_get<hurtbox_component>(part);
            if (box == nullptr || box->get_zone() == body_zone::shield ||
                box->get_owner() == state.owner_ ||
                std::ranges::find(state.touched_, box->get_owner()) != state.touched_.end()) {
                continue;
            }

            target_boxes_.clear();
            hurtbox_boxes(*world_, part, target_boxes_);
            const auto met = std::ranges::find_if(target_boxes_, [&](const physics::oriented_box& target) {
                return boxes_overlap(blade, target);
            });
            if (met == target_boxes_.end()) {
                continue;
            }

            state.touched_.push_back(box->get_owner());
            ++state.touch_count_;
            state.last_zone_ = box->get_zone();
            const strike_touch touch{
                .striker    = state.owner_,
                .weapon     = weapon,
                .target     = box->get_owner(),
                .part       = part,
                .zone       = box->get_zone(),
                .point      = closest_point(*met, blade.center),
                .multiplier = state.weight_.multiplier,
                .power      = state.weight_.power,
                .push       = state.weight_.push,
                .recoils    = state.weight_.recoils,
                .unarmed    = state.weight_.unarmed,
                .stun_seconds = state.weight_.stun_seconds,
                .manner     = state.weight_.manner,
                .travel     = now.center - before.center,
            };
            touches_.push_back(touch);
            world_->post_tick_event(touch);
        }
    }
}

auto strike_system::update(float32) -> void {
    touches_.clear();

    world_->for_each<strike_component>([&](ecs::entity weapon, strike_component& state) {
        if (!state.open_) {
            state.swept_ = false;
            return;
        }
        const auto now = box_of(weapon);
        if (!now) {
            return;
        }
        sweep_(weapon, state, *now);
        state.swept_from_ = *now;
        state.swept_      = true;
    });
}

}  // namespace vw::game
