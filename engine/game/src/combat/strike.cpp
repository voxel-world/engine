module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {
namespace {

constexpr uint32 most_sweep_steps = 16;

auto mixed(const vec3f& a, const vec3f& b, float32 share) -> vec3f {
    return a + (b - a) * share;
}

}  // namespace

// см. docs/ENGINE.md#касания
auto hurtbox_component::fitted(
    const asset::model& shape
) const -> const spatial::aabb& {
    if (fitted_for_ != shape.get_identity()) {
        fitted_for_ = shape.get_identity();
        fitted_     = {};
        if (const auto solid = asset::occupied_bounds(shape)) {
            fitted_.min = vec3f{static_cast<float32>(solid->min.x), static_cast<float32>(solid->min.y),
                                static_cast<float32>(solid->min.z)};
            fitted_.max = vec3f{static_cast<float32>(solid->max.x + 1),
                                static_cast<float32>(solid->max.y + 1),
                                static_cast<float32>(solid->max.z + 1)};
        }
    }
    return fitted_;
}

auto hurtbox_box(
    const ecs::world& w, ecs::entity part
) -> std::optional<spatial::aabb> {
    const auto* shape = w.try_get<ecs::model_component>(part);
    if (shape == nullptr || !shape->get_model()) {
        return std::nullopt;
    }
    if (const auto* box = w.try_get<hurtbox_component>(part)) {
        return box->fitted(*shape->get_model());
    }
    const vec3i size = shape->get_model()->size();
    return spatial::aabb{
        .min = vec3f{0.0f, 0.0f, 0.0f},
        .max = vec3f{static_cast<float32>(size.x), static_cast<float32>(size.y),
                     static_cast<float32>(size.z)},
    };
}

auto hurtbox_entry(
    const ecs::world& w, ecs::entity part, const vec3f& from, const vec3f& to, float32 radius
) -> std::optional<float32> {
    const auto* placed = w.try_get<ecs::transform_component>(part);
    const auto* shape  = w.try_get<ecs::model_component>(part);
    const auto fitted  = hurtbox_box(w, part);
    if (placed == nullptr || shape == nullptr || !fitted || fitted->max.x <= fitted->min.x) {
        return std::nullopt;
    }

    const mat4f placing = ecs::model_matrix(*placed, *shape);
    const auto back     = math::inverse_matrix(placing);
    if (!back) {
        return std::nullopt;
    }

    const vec3f origin   = placing * vec3f{0.0f, 0.0f, 0.0f};
    const float32 unit   = math::length(placing * vec3f{1.0f, 0.0f, 0.0f} - origin);
    const float32 margin = unit > math::epsilon ? radius / unit : 0.0f;
    const vec3f grown{margin, margin, margin};
    const spatial::aabb box{.min = fitted->min - grown, .max = fitted->max + grown};

    const vec3f start = *back * from;
    const vec3f end   = *back * to;
    if (box.intersects(start)) {
        return 0.0f;
    }
    if (math::distance_squared(start, end) <= math::epsilon) {
        return std::nullopt;
    }

    const spatial::ray inside{start, end};
    float32 entered = 0.0f;
    if (!inside.intersects_at(box, entered)) {
        return std::nullopt;
    }
    const vec3f met     = placing * inside.point_at(entered);
    const float32 along = math::length(met - from);
    if (along > math::length(to - from)) {
        return std::nullopt;
    }
    return along;
}

strike_system::strike_system(
    ecs::world& w
)
    : world_{&w} {}

auto strike_system::fit(
    ecs::entity weapon, ecs::entity owner
) -> void {
    const auto* shape = world_->try_get<ecs::model_component>(weapon);
    if (shape == nullptr || !shape->get_model()) {
        return;
    }

    const vec3i size = shape->get_model()->size();
    const std::array<float32, 3> span{
        static_cast<float32>(size.x), static_cast<float32>(size.y), static_cast<float32>(size.z)
    };
    const vec3f pivot = shape->get_pivot();
    const std::array<float32, 3> held{pivot.x, pivot.y, pivot.z};
    const std::size_t along =
        static_cast<std::size_t>(std::ranges::max_element(span) - span.begin());

    std::array<float32, 3> base{span[0] * 0.5f, span[1] * 0.5f, span[2] * 0.5f};
    std::array<float32, 3> tip = base;
    const float32 grip = math::clamp(held[along], 0.0f, span[along]);
    base[along]        = grip;
    tip[along]         = grip > span[along] * 0.5f ? 0.0f : span[along];

    strike_component state;
    state.owner_ = owner;
    state.base_  = {base[0], base[1], base[2]};
    state.tip_   = {tip[0], tip[1], tip[2]};
    world_->modify(weapon).with<strike_component>(std::move(state));
}

auto strike_system::swing(
    ecs::entity weapon, bool open, uint32 swing, const strike_weight& weight
) -> void {
    auto* state = world_->try_get<strike_component>(weapon);
    if (state == nullptr) {
        return;
    }
    if (state->swing_ != swing) {
        state->swing_ = swing;
        state->touched_.clear();
        state->swept_ = false;
    }
    state->open_   = open;
    state->weight_ = weight;
}

auto strike_system::blade_of(
    ecs::entity weapon
) const -> std::optional<blade_segment> {
    const auto* state  = world_->try_get<strike_component>(weapon);
    const auto* placed = world_->try_get<ecs::transform_component>(weapon);
    const auto* shape  = world_->try_get<ecs::model_component>(weapon);
    if (state == nullptr || placed == nullptr || shape == nullptr) {
        return std::nullopt;
    }
    const mat4f placing = ecs::model_matrix(*placed, *shape);
    const auto edge     = trimmed_(*state);
    return blade_segment{.base = placing * edge.base, .tip = placing * edge.tip};
}

auto strike_system::trimmed_(
    const strike_component& state
) const -> blade_segment {
    const vec3f along    = state.tip_ - state.base_;
    const float32 length = math::length(along);
    if (length <= math::epsilon) {
        return {.base = state.base_, .tip = state.tip_};
    }
    const vec3f heading = along / length;
    const float32 start = math::clamp(tuning_.blade_start_voxels, 0.0f, length);
    const float32 trim  = math::clamp(tuning_.blade_trim_voxels, 0.0f, length - start);
    return {.base = state.base_ + heading * start, .tip = state.tip_ - heading * trim};
}

auto strike_system::box_of(
    ecs::entity weapon
) const -> std::optional<blade_box> {
    const auto* state  = world_->try_get<strike_component>(weapon);
    const auto* placed = world_->try_get<ecs::transform_component>(weapon);
    const auto* shape  = world_->try_get<ecs::model_component>(weapon);
    if (state == nullptr || placed == nullptr || shape == nullptr) {
        return std::nullopt;
    }
    const mat4f placing  = ecs::model_matrix(*placed, *shape);
    const vec3f origin   = placing * vec3f{0.0f, 0.0f, 0.0f};
    const float32 unit   = math::length(placing * vec3f{1.0f, 0.0f, 0.0f} - origin);
    const float32 margin = unit > math::epsilon ? tuning_.blade_radius / unit : 0.0f;
    const auto edge      = trimmed_(*state);
    const vec3f grown{margin, margin, margin};
    const vec3f low{
        std::min(edge.base.x, edge.tip.x), std::min(edge.base.y, edge.tip.y),
        std::min(edge.base.z, edge.tip.z)
    };
    const vec3f high{
        std::max(edge.base.x, edge.tip.x), std::max(edge.base.y, edge.tip.y),
        std::max(edge.base.z, edge.tip.z)
    };
    return blade_box{
        .placing = placing * math::translation_matrix(low - grown),
        .size    = high - low + grown * 2.0f,
    };
}

auto strike_system::sweep_(
    ecs::entity weapon, strike_component& state, const blade_segment& now
) -> void {
    const blade_segment before =
        state.swept_ ? blade_segment{.base = state.swept_base_, .tip = state.swept_tip_} : now;
    const float32 radius = std::max(tuning_.blade_radius, 0.1f);
    const float32 travel = std::max(
        math::length(now.base - before.base), math::length(now.tip - before.tip)
    );
    const uint32 steps = std::clamp(
        static_cast<uint32>(std::ceil(travel / radius)), 1U, most_sweep_steps
    );

    spatial::aabb reach{.min = now.base, .max = now.base};
    for (const vec3f& point : {now.base, now.tip, before.base, before.tip}) {
        reach.min = {std::min(reach.min.x, point.x), std::min(reach.min.y, point.y),
                     std::min(reach.min.z, point.z)};
        reach.max = {std::max(reach.max.x, point.x), std::max(reach.max.y, point.y),
                     std::max(reach.max.z, point.z)};
    }
    const vec3f grown{radius, radius, radius};
    reach.min = reach.min - grown;
    reach.max = reach.max + grown;

    candidates_.clear();
    world_->system<ecs::spatial_system>().query_all(
        reach, candidates_, ecs::spatial_layer::character | ecs::spatial_layer::prop
    );

    for (uint32 step = 1; step <= steps; ++step) {
        const float32 share = static_cast<float32>(step) / static_cast<float32>(steps);
        const vec3f base    = mixed(before.base, now.base, share);
        const vec3f tip     = mixed(before.tip, now.tip, share);

        for (const ecs::entity part : candidates_) {
            const auto* box = world_->try_get<hurtbox_component>(part);
            if (box == nullptr || box->get_zone() == body_zone::shield ||
                box->get_owner() == state.owner_ ||
                std::ranges::find(state.touched_, box->get_owner()) != state.touched_.end()) {
                continue;
            }
            const auto entered = hurtbox_entry(*world_, part, base, tip, radius);
            if (!entered) {
                continue;
            }

            const float32 length = math::length(tip - base);
            const vec3f point    =
                length > math::epsilon ? base + (tip - base) * (*entered / length) : base;
            state.touched_.push_back(box->get_owner());
            ++state.touch_count_;
            state.last_zone_ = box->get_zone();
            touches_.push_back({
                .striker = state.owner_,
                .weapon  = weapon,
                .target  = box->get_owner(),
                .part    = part,
                .zone       = box->get_zone(),
                .point      = point,
                .multiplier = state.weight_.multiplier,
                .power      = state.weight_.power,
                .push       = state.weight_.push,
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
        const auto now = blade_of(weapon);
        if (!now) {
            return;
        }
        sweep_(weapon, state, *now);
        state.swept_base_ = now->base;
        state.swept_tip_  = now->tip;
        state.swept_      = true;
    });
}

}  // namespace vw::game
