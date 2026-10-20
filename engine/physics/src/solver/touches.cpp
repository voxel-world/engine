module vw.physics;

import std;
import vw.core;

namespace vw::physics {
namespace {

auto carried_by(const vec3f& point, const vec3f& center, const std::array<vec3f, 3>& axes, const oriented_box& now)
    -> vec3f {
    const vec3f offset = point - center;
    return now.center + now.axes[0] * math::dot(offset, axes[0]) + now.axes[1] * math::dot(offset, axes[1]) +
        now.axes[2] * math::dot(offset, axes[2]);
}

auto bounds_meet(const spatial::aabb& a, const spatial::aabb& b) -> bool {
    return a.min.x <= b.max.x && a.max.x >= b.min.x && a.min.y <= b.max.y && a.max.y >= b.min.y &&
        a.min.z <= b.max.z && a.max.z >= b.min.z;
}

auto widened(const spatial::aabb& bounds, float32 by) -> spatial::aabb {
    return {.min = bounds.min - vec3f{by, by, by}, .max = bounds.max + vec3f{by, by, by}};
}

}  // namespace

// см. docs/physics-plan.md#касания-из-прошлого-шага
auto solver::forget_moved_touches_(
    space& bodies
) -> void {
    auto& slots          = bodies.slots_;
    const float32 slack  = tuning_.touch_slack;
    const float32 widest = tuning_.contact_margin + std::max(even_travel, slack) + slack;
    const auto forget_near = [&](uint32 index) {
        caches_[index].bodies.step = 0;
        const auto& one            = slots[index];
        if (!one.alive) {
            return;
        }
        bodies.gather_(widened(one.bounds, widest), every_layer);
        for (const uint32 near : bodies.gathered_) {
            if (bounds_meet(caches_[near].reached, one.bounds)) {
                caches_[near].bodies.step = 0;
            }
        }
    };
    for (const uint32 index : bodies.moved_) {
        forget_near(index);
    }
    bodies.clear_moved_();
    for (uint32 index = 0; index < slots.size(); ++index) {
        const auto& one = slots[index];
        if (one.alive && moves_itself(one.motion) && math::dot(one.velocity, one.velocity) > 0.0f) {
            forget_near(index);
        }
    }
}

auto solver::part_kept_(
    const touch_part& part, const space& bodies, uint32 index
) const -> bool {
    return part.step != 0 && part.step + 1 == touch_step_ && touch_step_ - part.since <= most_kept_steps &&
        reach_[index] <= part.reach && drift_between(part.box, bodies.slots_[index].box) <= tuning_.touch_slack;
}

auto solver::bodies_kept_(
    const space& bodies, uint32 index
) const -> bool {
    const auto& slots        = bodies.slots_;
    const touch_cache& cache = caches_[index];
    if (cache.generation != slots[index].generation || !part_kept_(cache.bodies, bodies, index)) {
        return false;
    }
    const float32 own_drift = drift_between(cache.bodies.box, slots[index].box);
    for (uint32 at = cache.bodies.first; at < cache.bodies.first + cache.bodies.count; ++at) {
        const cached_touch& kept = cached_touches_[at];
        const body_id other      = kept.touch.other;
        if (!bodies.contains(other)) {
            return false;
        }
        const auto& them    = slots[other.index];
        const bool solvable = them.motion == body_motion::loose && !them.asleep && !them.frozen;
        const float32 their = reach_[other.index];
        const bool passes   = solvable && (their > reach_[index] || (their == reach_[index] && other.index < index));
        if (kept.touch.manifold.count == 0) {
            if (!passes) {
                return false;
            }
            continue;
        }
        const oriented_box then{.center = kept.other_center, .axes = kept.other_axes, .half = them.box.half};
        if (own_drift + drift_between(then, them.box) > tuning_.touch_slack) {
            return false;
        }
    }
    return true;
}

auto solver::voxels_kept_(
    const space& bodies, const voxel_field* voxels, uint32 index
) const -> bool {
    const touch_cache& cache = caches_[index];
    return cache.generation == bodies.slots_[index].generation && cache.field == voxels &&
        part_kept_(cache.voxels, bodies, index) &&
        (voxels == nullptr || !voxels->changed_since(cache.revision, cache.cells));
}

auto solver::refresh_bodies_(
    space& bodies, uint32 index, float32 delta_seconds
) -> void {
    auto& slots         = bodies.slots_;
    const auto& one     = slots[index];
    const float32 slack = tuning_.touch_slack;
    const bool lasting  = slack > 0.0f && math::length(one.velocity) * delta_seconds <= slack;
    const float32 reach = reach_[index];
    const body_id own{.index = index, .generation = one.generation};
    touching_.clear();
    bodies.touching_bodies_(own, one.collides_with, touching_, reach, reach, reach_);
    touch_cache& cache   = caches_[index];
    bodies_state_[index] = 2;
    if (cache.generation != one.generation) {
        cache = {.generation = one.generation};
    }
    cache.reached = bounds_of(grown(one.box, reach));
    cache.bodies  = {
        .box   = one.box,
        .reach = reach,
        .step  = lasting ? touch_step_ : 0,
        .since = touch_step_,
        .first = static_cast<uint32>(fresh_touches_.size()),
        .count = static_cast<uint32>(touching_.size()),
    };
    for (const body_contact& touch : touching_) {
        const auto& them = slots[touch.other.index];
        fresh_touches_.push_back({.touch = touch, .other_center = them.box.center, .other_axes = them.box.axes});
        if (touch.manifold.count != 0 || bodies_state_[touch.other.index] != 0) {
            continue;
        }
        const touch_part& theirs = caches_[touch.other.index].bodies;
        bool knows_us            = false;
        for (uint32 at = theirs.first; at < theirs.first + theirs.count; ++at) {
            const body_contact& seen = cached_touches_[at].touch;
            knows_us                 = knows_us || (seen.other.index == index && seen.manifold.count != 0);
        }
        if (!knows_us) {
            bodies_state_[touch.other.index] = 1;
            refreshing_.push_back(touch.other.index);
        }
    }
}

auto solver::refresh_voxels_(
    space& bodies, const voxel_field* voxels, uint32 index, float32 delta_seconds
) -> void {
    auto& slots           = bodies.slots_;
    const auto& one       = slots[index];
    const float32 slack   = tuning_.touch_slack;
    const bool lasting    = slack > 0.0f && math::length(one.velocity) * delta_seconds <= slack;
    const float32 reach   = reach_[index];
    const uint64 revision = voxels != nullptr ? voxels->revision() : 0;
    const body_id own{.index = index, .generation = one.generation};
    touching_.clear();
    touch_cache& cache   = caches_[index];
    voxels_fresh_[index] = 1;
    if (!bodies.touching_voxels_(voxels, own, touching_, reach)) {
        held_[index]      = 1;
        motions_[index]   = {};
        cache.bodies.step = 0;
        cache.voxels.step = 0;
        ++report_.unloaded;
        return;
    }
    cache.generation = one.generation;
    cache.field      = voxels;
    cache.revision   = revision;
    cache.cells      = voxels != nullptr
             ? voxel_contact_finder::region_for(grown(one.box, reach), voxels->cell_units())
             : cell_box{};
    cache.voxels     = {
        .box   = one.box,
        .reach = reach,
        .step  = lasting ? touch_step_ : 0,
        .since = touch_step_,
        .first = static_cast<uint32>(fresh_touches_.size()),
        .count = static_cast<uint32>(touching_.size()),
    };
    for (const body_contact& touch : touching_) {
        fresh_touches_.push_back({.touch = touch});
    }
}

auto solver::replay_part_(
    const space& bodies, uint32 index, touch_part& part, bool fresh
) -> void {
    const auto& slots       = bodies.slots_;
    const auto& pool        = fresh ? fresh_touches_ : cached_touches_;
    const oriented_box& now = slots[index].box;
    const float32 reach     = reach_[index];
    const auto first        = static_cast<uint32>(next_touches_.size());
    for (uint32 at = part.first; at < part.first + part.count; ++at) {
        const cached_touch& kept = pool[at];
        if (part.step != 0) {
            next_touches_.push_back(kept);
        }
        if (kept.touch.manifold.count == 0) {
            continue;
        }
        if (fresh) {
            touches_.push_back(kept.touch);
            continue;
        }
        body_contact made        = kept.touch;
        contact_manifold& shape  = made.manifold;
        const oriented_box* them = made.other.is_valid() ? &slots[made.other.index].box : nullptr;
        uint32 count             = 0;
        for (uint32 point = 0; point < shape.count; ++point) {
            const contact_point& was = shape.points[point];
            const vec3f on_us        = carried_by(was.position, part.box.center, part.box.axes, now);
            const vec3f on_them      = them != nullptr
                     ? carried_by(was.position, kept.other_center, kept.other_axes, *them)
                     : was.position;
            const float32 depth = was.depth - math::dot(shape.normal, on_us - on_them);
            if (depth >= -reach) {
                shape.points[count++] = {.position = on_us, .depth = depth, .key = was.key};
            }
        }
        shape.count = count;
        if (count != 0) {
            touches_.push_back(made);
        }
    }
    if (part.step != 0) {
        part.step  = touch_step_;
        part.first = first;
    }
}

// см. docs/physics-plan.md#касания-из-прошлого-шага
auto solver::collect_touches_(
    space& bodies, const voxel_field* voxels, float32 delta_seconds
) -> void {
    auto& slots = bodies.slots_;
    if (++touch_step_ == 0) {
        caches_.clear();
        touch_step_ = 1;
    }
    caches_.resize(slots.size());
    bodies_state_.assign(slots.size(), 0);
    voxels_fresh_.assign(slots.size(), 0);
    forget_moved_touches_(bodies);
    refreshing_.clear();
    fresh_touches_.clear();
    for (const uint32 index : awake_) {
        if (!bodies_kept_(bodies, index)) {
            bodies_state_[index] = 1;
            refreshing_.push_back(index);
        }
    }
    for (std::size_t at = 0; at < refreshing_.size(); ++at) {
        refresh_bodies_(bodies, refreshing_[at], delta_seconds);
    }
    for (const uint32 index : awake_) {
        if (!voxels_kept_(bodies, voxels, index)) {
            refresh_voxels_(bodies, voxels, index, delta_seconds);
        }
    }

    touches_.clear();
    touch_starts_.clear();
    next_touches_.clear();
    for (const uint32 index : awake_) {
        touch_starts_.push_back(static_cast<uint32>(touches_.size()));
        if (held_[index] != 0) {
            continue;
        }
        touch_cache& cache      = caches_[index];
        const bool bodies_fresh = bodies_state_[index] == 2;
        const bool voxels_fresh = voxels_fresh_[index] != 0;
        report_.reused += (bodies_fresh ? 0U : 1U) + (voxels_fresh ? 0U : 1U);
        replay_part_(bodies, index, cache.bodies, bodies_fresh);
        replay_part_(bodies, index, cache.voxels, voxels_fresh);
    }
    touch_starts_.push_back(static_cast<uint32>(touches_.size()));
    cached_touches_.swap(next_touches_);
}

}  // namespace vw::physics
