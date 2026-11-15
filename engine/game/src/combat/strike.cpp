module vw.game;

import std;
import vw.core;
import vw.world;

namespace vw::game {
namespace {

constexpr uint32 most_sweep_steps = 16;
constexpr float32 thinnest_step   = 0.5f;

auto between(
    const physics::oriented_box& before, const physics::oriented_box& now, float32 share
) -> physics::oriented_box {
    physics::oriented_box mixed = now;
    mixed.center                = before.center + (now.center - before.center) * share;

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
        const vec3f along =
            (node * (box.position + turned(box.rotation, units[index]))) - placed.center;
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
        for (const auto& shape : authored->boxes) {
            if ((shape.layers & w.resource<game_layers>().hurtbox) != 0) {
                out.push_back(placed_box(ecs::world_matrix_of(w, part), shape));
            }
        }
        return;
    }

    const auto* shape = w.try_get<ecs::model_component>(part);
    if (shape == nullptr || !shape->resource) {
        return;
    }
    const vec3i size = shape->resource.read().size();
    const vec3f full{
        static_cast<float32>(size.x), static_cast<float32>(size.y), static_cast<float32>(size.z)
    };
    out.push_back(placed_box(
        ecs::model_matrix(ecs::world_matrix_of(w, part), *shape),
        ecs::collider_box{.position = full * 0.5f, .size = full}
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
    for (const auto& shape : authored->boxes) {
        if ((shape.layers & w.resource<game_layers>().hitbox) != 0 &&
            (name.empty() || shape.name == name)) {
            return placed_box(ecs::world_matrix_of(w, item), shape);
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
    state.owner = owner;
    world_->modify(weapon).with<strike_component>(std::move(state));
}

auto strike_system::swing(
    ecs::entity weapon, bool open, uint32 swing, const strike_weight& weight, std::string_view box
) -> void {
    auto* state = world_->registry().try_get<strike_component>(weapon);
    if (state == nullptr) {
        return;
    }
    if (state->swing != swing || state->box != box) {
        state->swing = swing;
        state->box   = box;
        state->touched.clear();
        state->swept = false;
    }
    state->open   = open;
    state->weight = weight;
}

auto strike_system::box_of(
    ecs::entity weapon
) const -> std::optional<physics::oriented_box> {
    const auto* state = world_->try_get<strike_component>(weapon);
    if (state == nullptr) {
        return std::nullopt;
    }
    const auto box = dealing_box(*world_, weapon, state->box);
    return box ? std::optional{grown(*box, tuning_.padding)} : std::nullopt;
}

auto strike_system::sweep_(
    ecs::entity weapon, strike_component& state, const physics::oriented_box& now
) -> void {
    const physics::oriented_box before = state.swept ? state.swept_from : now;
    const auto was                     = corners_of(before);
    const auto is                      = corners_of(now);

    float32 travel = 0.0f;
    spatial::aabb reach{.min = is[0], .max = is[0]};
    for (std::size_t index = 0; index < is.size(); ++index) {
        travel = std::max(travel, math::length(is[index] - was[index]));
        for (const vec3f& point : {was[index], is[index]}) {
            reach.min = {
                std::min(reach.min.x, point.x),
                std::min(reach.min.y, point.y),
                std::min(reach.min.z, point.z)
            };
            reach.max = {
                std::max(reach.max.x, point.x),
                std::max(reach.max.y, point.y),
                std::max(reach.max.z, point.z)
            };
        }
    }
    const float32 thin =
        std::max(2.0f * std::min({now.half.x, now.half.y, now.half.z}), thinnest_step);
    const uint32 steps =
        std::clamp(static_cast<uint32>(std::ceil(travel / thin)), 1U, most_sweep_steps);

    const auto& space = world_->system<ecs::physics_system>().space();
    met_bodies_.clear();
    static_cast<void>(space.overlap(
        nullptr,
        physics::upright_box(reach.min, reach.max),
        world_->resource<game_layers>().limb,
        met_bodies_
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
                box->get_owner() == state.owner ||
                std::ranges::find(state.touched, box->get_owner()) != state.touched.end()) {
                continue;
            }

            target_boxes_.clear();
            hurtbox_boxes(*world_, part, target_boxes_);
            const auto met =
                std::ranges::find_if(target_boxes_, [&](const physics::oriented_box& target) {
                    return boxes_overlap(blade, target);
                });
            if (met == target_boxes_.end()) {
                continue;
            }

            state.touched.push_back(box->get_owner());
            ++state.touch_count;
            state.last_zone = box->get_zone();
            const strike_touch touch{
                .striker      = state.owner,
                .weapon       = weapon,
                .target       = box->get_owner(),
                .part         = part,
                .zone         = box->get_zone(),
                .point        = closest_point(*met, blade.center),
                .multiplier   = state.weight.multiplier,
                .power        = state.weight.power,
                .push         = state.weight.push,
                .recoils      = state.weight.recoils,
                .unarmed      = state.weight.unarmed,
                .stun_seconds = state.weight.stun_seconds,
                .manner       = state.weight.manner,
                .travel       = now.center - before.center,
            };
            world_->post_tick_event(touch);
        }
    }
}

auto strike_system::update(
    float32
) -> void {
    world_->registry().for_each<strike_component>([&](ecs::entity weapon, strike_component& state) {
        if (!state.open) {
            state.swept = false;
            return;
        }
        const auto now = box_of(weapon);
        if (!now) {
            return;
        }
        sweep_(weapon, state, *now);
        state.swept_from = *now;
        state.swept      = true;
    });
}

}  // namespace vw::game
