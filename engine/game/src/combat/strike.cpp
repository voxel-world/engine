module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {
namespace {

constexpr uint32 most_sweep_steps  = 16;
constexpr float32 thinnest_step    = 0.5f;

auto component(const vec3f& v, std::size_t index) -> float32 {
    return index == 0 ? v.x : index == 1 ? v.y : v.z;
}

auto corners_of(const oriented_box& box) -> std::array<vec3f, 8> {
    std::array<vec3f, 8> corners{};
    for (std::size_t index = 0; index < corners.size(); ++index) {
        const float32 x = (index & 1U) != 0 ? box.half.x : -box.half.x;
        const float32 y = (index & 2U) != 0 ? box.half.y : -box.half.y;
        const float32 z = (index & 4U) != 0 ? box.half.z : -box.half.z;
        corners[index]  = box.center + box.axes[0] * x + box.axes[1] * y + box.axes[2] * z;
    }
    return corners;
}

auto between(const oriented_box& before, const oriented_box& now, float32 share) -> oriented_box {
    oriented_box mixed = now;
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

// см. docs/ENGINE.md#коробки-попаданий
auto placed_box(
    const mat4f& node, const ecs::hitbox& box
) -> oriented_box {
    oriented_box placed;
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

auto grown(
    const oriented_box& box, float32 margin
) -> oriented_box {
    oriented_box wider = box;
    wider.half         = box.half + vec3f{margin, margin, margin};
    return wider;
}

auto box_placing(
    const oriented_box& box
) -> mat4f {
    const vec3f corner =
        box.center - box.axes[0] * box.half.x - box.axes[1] * box.half.y - box.axes[2] * box.half.z;
    mat4f placing = math::identity_matrix();
    for (int32 column = 0; column < 3; ++column) {
        const vec3f& axis  = box.axes[static_cast<std::size_t>(column)];
        placing[0, column] = axis.x;
        placing[1, column] = axis.y;
        placing[2, column] = axis.z;
    }
    placing[0, 3] = corner.x;
    placing[1, 3] = corner.y;
    placing[2, 3] = corner.z;
    return placing;
}

auto boxes_overlap(
    const oriented_box& a, const oriented_box& b
) -> bool {
    constexpr float32 slack = 1.0e-4f;

    std::array<std::array<float32, 3>, 3> turn{};
    std::array<std::array<float32, 3>, 3> spread{};
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            turn[i][j]   = math::dot(a.axes[i], b.axes[j]);
            spread[i][j] = std::abs(turn[i][j]) + slack;
        }
    }

    const vec3f apart = b.center - a.center;
    const std::array<float32, 3> gap{
        math::dot(apart, a.axes[0]), math::dot(apart, a.axes[1]), math::dot(apart, a.axes[2])
    };
    const std::array<float32, 3> ha{a.half.x, a.half.y, a.half.z};
    const std::array<float32, 3> hb{b.half.x, b.half.y, b.half.z};

    for (std::size_t i = 0; i < 3; ++i) {
        const float32 reach = ha[i] + hb[0] * spread[i][0] + hb[1] * spread[i][1] + hb[2] * spread[i][2];
        if (std::abs(gap[i]) > reach) {
            return false;
        }
    }
    for (std::size_t j = 0; j < 3; ++j) {
        const float32 reach = ha[0] * spread[0][j] + ha[1] * spread[1][j] + ha[2] * spread[2][j] + hb[j];
        const float32 along = gap[0] * turn[0][j] + gap[1] * turn[1][j] + gap[2] * turn[2][j];
        if (std::abs(along) > reach) {
            return false;
        }
    }
    for (std::size_t i = 0; i < 3; ++i) {
        const std::size_t i1 = (i + 1) % 3;
        const std::size_t i2 = (i + 2) % 3;
        for (std::size_t j = 0; j < 3; ++j) {
            const std::size_t j1 = (j + 1) % 3;
            const std::size_t j2 = (j + 2) % 3;
            const float32 reach  = ha[i1] * spread[i2][j] + ha[i2] * spread[i1][j] +
                hb[j1] * spread[i][j2] + hb[j2] * spread[i][j1];
            const float32 along = gap[i2] * turn[i1][j] - gap[i1] * turn[i2][j];
            if (std::abs(along) > reach) {
                return false;
            }
        }
    }
    return true;
}

auto closest_point(
    const oriented_box& box, const vec3f& point
) -> vec3f {
    const vec3f apart = point - box.center;
    vec3f nearest     = box.center;
    for (std::size_t index = 0; index < 3; ++index) {
        const float32 reach = component(box.half, index);
        nearest = nearest + box.axes[index] * math::clamp(math::dot(apart, box.axes[index]), -reach, reach);
    }
    return nearest;
}

auto box_entry(
    const oriented_box& box, const vec3f& from, const vec3f& to
) -> std::optional<float32> {
    const vec3f path     = to - from;
    const float32 length = math::length(path);
    const vec3f apart    = from - box.center;

    float32 enters = 0.0f;
    float32 leaves = 1.0f;
    for (std::size_t index = 0; index < 3; ++index) {
        const float32 start = math::dot(apart, box.axes[index]);
        const float32 step  = math::dot(path, box.axes[index]);
        const float32 reach = component(box.half, index);
        if (std::abs(step) <= math::epsilon) {
            if (std::abs(start) > reach) {
                return std::nullopt;
            }
            continue;
        }
        float32 near = (-reach - start) / step;
        float32 far  = (reach - start) / step;
        if (near > far) {
            std::swap(near, far);
        }
        enters = std::max(enters, near);
        leaves = std::min(leaves, far);
        if (enters > leaves) {
            return std::nullopt;
        }
    }
    return enters * length;
}

auto hurtbox_boxes(
    const ecs::world& w, ecs::entity part, std::vector<oriented_box>& out
) -> void {
    const auto* placed = w.try_get<ecs::transform_component>(part);
    const auto* box    = w.try_get<hurtbox_component>(part);
    if (placed == nullptr || box == nullptr) {
        return;
    }

    if (box->get_shape() == hurtbox_shape::authored) {
        const auto* authored = w.try_get<ecs::hitbox_component>(part);
        if (authored == nullptr) {
            return;
        }
        for (const auto& shape : authored->get_boxes()) {
            if (ecs::has_flag(shape.flags, ecs::hitbox_flags::takes_hits)) {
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
        ecs::model_matrix(*placed, *shape), ecs::hitbox{.position = full * 0.5f, .size = full}
    ));
}

auto dealing_box(
    const ecs::world& w, ecs::entity item, std::string_view name
) -> std::optional<oriented_box> {
    const auto* placed   = w.try_get<ecs::transform_component>(item);
    const auto* authored = w.try_get<ecs::hitbox_component>(item);
    if (placed == nullptr || authored == nullptr) {
        return std::nullopt;
    }
    for (const auto& shape : authored->get_boxes()) {
        if (ecs::has_flag(shape.flags, ecs::hitbox_flags::deals_hits) &&
            (name.empty() || shape.name == name)) {
            return placed_box(placed->get_world_matrix(), shape);
        }
    }
    return std::nullopt;
}

auto hurtbox_entry(
    const ecs::world& w, ecs::entity part, const vec3f& from, const vec3f& to, float32 radius
) -> std::optional<float32> {
    std::vector<oriented_box> boxes;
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
) const -> std::optional<oriented_box> {
    const auto* state = world_->try_get<strike_component>(weapon);
    if (state == nullptr) {
        return std::nullopt;
    }
    const auto box = dealing_box(*world_, weapon, state->box_);
    return box ? std::optional{grown(*box, tuning_.padding)} : std::nullopt;
}

// см. docs/ENGINE.md#касания
auto strike_system::sweep_(
    ecs::entity weapon, strike_component& state, const oriented_box& now
) -> void {
    const oriented_box before = state.swept_ ? state.swept_from_ : now;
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

    candidates_.clear();
    world_->system<ecs::spatial_system>().query_all(
        reach, candidates_, ecs::spatial_layer::character | ecs::spatial_layer::prop
    );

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
            const auto met = std::ranges::find_if(target_boxes_, [&](const oriented_box& target) {
                return boxes_overlap(blade, target);
            });
            if (met == target_boxes_.end()) {
                continue;
            }

            state.touched_.push_back(box->get_owner());
            ++state.touch_count_;
            state.last_zone_ = box->get_zone();
            touches_.push_back({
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
            });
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
