module vw.physics;

import std;
import vw.core;

namespace vw::physics {
namespace {

auto tangents_of(const vec3f& normal) -> std::pair<vec3f, vec3f> {
    const vec3f helper = std::abs(normal.y) < 0.9f ? vec3f{0.0f, 1.0f, 0.0f} : vec3f{1.0f, 0.0f, 0.0f};
    const vec3f first  = math::normalize(math::cross(helper, normal));
    return {first, math::cross(normal, first)};
}

auto mixed_key(uint64 seed, uint64 value) -> uint64 {
    return seed ^ (value + 0x9E3779B97F4A7C15ULL + (seed << 6U) + (seed >> 2U));
}

auto shrunk_by(const oriented_box& box, float32 skin) -> oriented_box {
    oriented_box thinner = box;
    thinner.half         = {
        std::max(box.half.x - skin, box.half.x * 0.5f), std::max(box.half.y - skin, box.half.y * 0.5f),
        std::max(box.half.z - skin, box.half.z * 0.5f)
    };
    return thinner;
}

auto thinnest_of(const oriented_box& box) -> float32 {
    return 2.0f * std::min({box.half.x, box.half.y, box.half.z});
}

constexpr float32 even_travel = 0.1f;

auto velocity_of(const std::array<float32, 8>& motion) -> vec3f {
    return {motion[0], motion[1], motion[2]};
}

auto spin_of(const std::array<float32, 8>& motion) -> vec3f {
    return {motion[3], motion[4], motion[5]};
}

auto motion_of(const vec3f& velocity, const vec3f& spin) -> std::array<float32, 8> {
    return {velocity.x, velocity.y, velocity.z, spin.x, spin.y, spin.z, 0.0f, 0.0f};
}

auto inverse_inertia_of(const oriented_box& box, float32 mass) -> vec3f {
    const float32 xx = box.half.x * box.half.x;
    const float32 yy = box.half.y * box.half.y;
    const float32 zz = box.half.z * box.half.z;
    const float32 third = mass / 3.0f;
    const auto inverse  = [](float32 moment) { return moment > 1.0e-6f ? 1.0f / moment : 0.0f; };
    return {inverse(third * (yy + zz)), inverse(third * (xx + zz)), inverse(third * (xx + yy))};
}

}  // namespace

// см. docs/physics-plan.md#7-существа-в-решателе
auto solver::part_walkers(
    space& bodies, const voxel_field* voxels
) -> void {
    auto& slots = bodies.slots_;
    walkers_.clear();
    for (uint32 index = 0; index < slots.size(); ++index) {
        const auto& one = slots[index];
        if (one.alive && one.motion == body_motion::walker && !one.frozen) {
            walkers_.push_back(index);
        }
    }
    pinned_.assign(slots.size(), 0);

    const auto inverse_of = [&](uint32 index) {
        const auto& one = slots[index];
        return one.motion == body_motion::walker && pinned_[index] == 0 ? 1.0f / std::max(one.matter.mass, 1.0e-3f)
                                                                       : 0.0f;
    };
    const auto shares = [&](uint32 a_index, uint32 b_index, bool b_walker) {
        const float32 own   = inverse_of(a_index);
        const float32 their = b_walker ? inverse_of(b_index) : 0.0f;
        if (!b_walker || slots[a_index].matter.shoves == slots[b_index].matter.shoves) {
            return std::pair{own, their};
        }
        const std::pair firm = slots[a_index].matter.shoves ? std::pair{0.0f, their} : std::pair{own, 0.0f};
        return firm.first + firm.second > 0.0f ? firm : std::pair{own, their};
    };
    const auto shift = [&](uint32 index, const vec3f& by) {
        auto& one = slots[index];
        vec3f moved_by = by;
        if (voxels != nullptr) {
            if (const auto hit = bodies.sweep(voxels, one.box, by, 0U)) {
                moved_by        = by * hit->share;
                pinned_[index]  = 1;
            }
        }
        oriented_box moved = one.box;
        moved.center       = one.box.center + moved_by;
        bodies.place({.index = index, .generation = one.generation}, moved);
    };

    for (uint32 round = 0; round < tuning_.crowd_iterations; ++round) {
        for (const uint32 a_index : walkers_) {
            auto& a = slots[a_index];
            static_cast<void>(bodies.overlap(nullptr, a.box, a.collides_with, nearby_));
            for (const body_id near : nearby_) {
                if (near.index == a_index) {
                    continue;
                }
                auto& b             = slots[near.index];
                const bool b_walker = b.motion == body_motion::walker;
                if (b.motion == body_motion::loose || (b_walker && near.index < a_index)) {
                    continue;
                }
                const auto parting = box_parted(a.box, b.box);
                if (!parting || parting->depth <= tuning_.crowd_slop) {
                    continue;
                }
                const auto [inverse_a, inverse_b] = shares(a_index, near.index, b_walker);
                const float32 inverse             = inverse_a + inverse_b;
                if (inverse <= 0.0f) {
                    continue;
                }
                const vec3f apart = parting->normal * (parting->depth - tuning_.crowd_slop);
                if (inverse_a > 0.0f) {
                    shift(a_index, apart * (inverse_a / inverse));
                }
                if (inverse_b > 0.0f) {
                    shift(near.index, apart * -(inverse_b / inverse));
                }

                const auto [after_a, after_b] = shares(a_index, near.index, b_walker);
                const float32 resists         = after_a + after_b;
                const vec3f other     = b_walker ? b.velocity : vec3f{0.0f, 0.0f, 0.0f};
                const float32 closing = math::dot(a.velocity - other, parting->normal);
                if (closing < 0.0f && resists > 0.0f) {
                    const float32 change = -closing / resists;
                    a.velocity           = a.velocity + parting->normal * (change * after_a);
                    if (b_walker) {
                        b.velocity = b.velocity - parting->normal * (change * after_b);
                    }
                }
            }
        }
    }
}

auto solver::root_(
    uint32 index
) -> uint32 {
    while (parent_[index] != index) {
        parent_[index] = parent_[parent_[index]];
        index          = parent_[index];
    }
    return index;
}

auto solver::turned_impulse_(
    uint32 body, float32 scale, const vec3f& torque
) const -> vec3f {
    const body_frame& frame = frames_[body];
    vec3f turned{0.0f, 0.0f, 0.0f};
    const std::array<float32, 3> inverse{frame.inverse_inertia.x, frame.inverse_inertia.y, frame.inverse_inertia.z};
    for (std::size_t index = 0; index < 3; ++index) {
        turned = turned + frame.axes[index] * (inverse[index] * math::dot(frame.axes[index], torque));
    }
    return turned * scale;
}

// см. docs/physics-plan.md#строка-с-готовыми-рычагами
auto solver::lever_of_(
    const contact_row& row, const vec3f& direction
) const -> row_lever {
    row_lever made;
    made.lever_a = math::cross(row.arm_a, direction);
    made.turn_a  = turned_impulse_(row.a, row.turning_a, made.lever_a);
    if (row.b != body_id::no_index) {
        made.lever_b = math::cross(row.arm_b, direction);
        made.turn_b  = turned_impulse_(row.b, row.turning_b, made.lever_b);
    }
    return made;
}

auto solver::lever_mass_(
    const contact_row& row, std::size_t axis
) const -> float32 {
    const row_lever& lever = row.levers[axis];
    float32 resisting      = row.inverse_a + math::dot(lever.turn_a, lever.lever_a);
    if (row.b != body_id::no_index) {
        resisting += row.inverse_b + math::dot(lever.turn_b, lever.lever_b);
    }
    return resisting > 1.0e-9f ? 1.0f / resisting : 0.0f;
}

// см. docs/physics-plan.md#строка-с-готовыми-рычагами
auto solver::carried_of_(
    uint64 key
) const -> const carried_impulse* {
    if (carried_.empty()) {
        return nullptr;
    }
    const std::size_t mask = carried_.size() - 1;
    for (std::size_t at = (key ^ (key >> 32U)) & mask;; at = (at + 1) & mask) {
        const carried_slot& one = carried_[at];
        if (one.key == key) {
            return &one.impulse;
        }
        if (one.key == 0) {
            return nullptr;
        }
    }
}

auto solver::keep_carried_() -> void {
    const std::size_t wanted = std::bit_ceil(std::max<std::size_t>(rows_.size() * 2, 16));
    if (next_carried_.size() != wanted) {
        next_carried_.resize(wanted);
    }
    std::ranges::fill(next_carried_, carried_slot{});
    const std::size_t mask = wanted - 1;
    for (const contact_row& row : rows_) {
        const uint64 key = row.key != 0 ? row.key : 1;
        std::size_t at   = (key ^ (key >> 32U)) & mask;
        while (next_carried_[at].key != 0 && next_carried_[at].key != key) {
            at = (at + 1) & mask;
        }
        next_carried_[at] = {
            .key     = key,
            .impulse = {
                .pushed = row.pushed,
                .rubbed = row.first_tangent * row.first_rubbed + row.second_tangent * row.second_rubbed,
            },
        };
    }
    carried_.swap(next_carried_);
}

// см. docs/physics-plan.md#3-решатель-без-вращения
auto solver::step(
    space& bodies, const voxel_field* voxels, float32 delta_seconds, const vec3f& gravity
) -> void {
    report_ = {};
    awake_.clear();
    auto& slots = bodies.slots_;
    held_.assign(slots.size(), 0);
    frames_.resize(slots.size());
    motions_.assign(slots.size() + 1, solver_motion{});
    shifts_.assign(slots.size() + 1, solver_motion{});
    parent_.resize(slots.size());
    before_.resize(slots.size());
    before_spin_.resize(slots.size());

    for (uint32 index = 0; index < slots.size(); ++index) {
        const auto& one = slots[index];
        const float32 waking = moves_itself(one.motion) ? tuning_.sleep_speed : tuning_.wake_speed;
        const bool hurled    = one.motion == body_motion::loose && !one.asleep && !one.frozen;
        if (!one.alive || !(moves_itself(one.motion) || hurled) ||
            math::dot(one.velocity, one.velocity) <= waking * waking) {
            continue;
        }
        const float32 reach = tuning_.contact_margin +
            std::min(math::length(one.velocity) * delta_seconds, tuning_.lookahead_reach);
        static_cast<void>(bodies.overlap(nullptr, grown(one.box, reach), every_layer, nearby_));
        for (const body_id near : nearby_) {
            if (bodies.motion_of(near) == body_motion::loose && bodies.is_asleep(near)) {
                bodies.wake(near);
                ++report_.woken;
            }
        }
    }

    const float32 damping = std::max(1.0f - tuning_.spin_damping * delta_seconds, 0.0f);
    for (uint32 index = 0; index < slots.size(); ++index) {
        auto& one = slots[index];
        if (!one.alive || one.motion != body_motion::loose) {
            continue;
        }
        one.supported = one.asleep && one.supported;
        if (one.frozen) {
            ++report_.frozen;
            continue;
        }
        if (one.asleep) {
            ++report_.asleep;
            continue;
        }
        awake_.push_back(index);
        one.spin            = one.spin * damping;
        before_[index]      = one.velocity + gravity * delta_seconds;
        before_spin_[index] = one.spin;
        motions_[index].at  = motion_of(one.velocity, one.spin);
        frames_[index] = {
            .inverse_inertia = inverse_inertia_of(one.box, std::max(one.matter.mass, 1.0e-3f)),
            .axes            = one.box.axes,
        };
    }
    report_.awake = static_cast<uint32>(awake_.size());
    reach_.assign(slots.size(), 0.0f);
    for (const uint32 index : awake_) {
        const float32 travel = math::length(slots[index].velocity) * delta_seconds;
        reach_[index]        = tuning_.contact_margin + std::clamp(travel, even_travel, tuning_.lookahead_reach);
    }

    gather_rows_(bodies, voxels, delta_seconds);
    bundle_pairs_(slots.size());
    const uint32 substeps = std::max(tuning_.substeps, 1U);
    for (uint32 index = 0; index < substeps; ++index) {
        substep_(delta_seconds / static_cast<float32>(substeps), index, gravity);
    }
    keep_impulses_();
    for (const uint32 index : awake_) {
        slots[index].velocity = velocity_of(motions_[index].at);
        slots[index].spin     = spin_of(motions_[index].at);
    }
    cap_contact_gains_(bodies);

    move_(bodies, voxels);
    settle_(bodies, delta_seconds);
    keep_carried_();
}

// см. docs/physics-plan.md#5-быстрые-тела
auto solver::move_(
    space& bodies, const voxel_field* voxels
) -> void {
    auto& slots = bodies.slots_;
    for (const uint32 index : awake_) {
        auto& one = slots[index];
        if (held_[index] != 0) {
            continue;
        }
        const body_id own{.index = index, .generation = one.generation};
        vec3f travel        = velocity_of(shifts_[index].at);
        oriented_box moved  = one.box;
        moved.axes          = turned_by(one.box.axes, spin_of(shifts_[index].at), 1.0f);
        const float32 limit = tuning_.sweep_share * thinnest_of(one.box);
        if (math::dot(travel, travel) > limit * limit) {
            oriented_box leaving = shrunk_by(one.box, tuning_.contact_margin);
            leaving.axes         = moved.axes;
            if (const auto hit = bodies.sweep(voxels, leaving, travel, one.collides_with, own)) {
                ++report_.swept;
                travel                 = travel * hit->share;
                const float32 closing  = math::dot(one.velocity, hit->normal);
                if (closing < 0.0f) {
                    one.velocity = one.velocity - hit->normal * closing;
                }
            }
        }
        moved.center = one.box.center + travel;
        bodies.place(own, moved);
    }
}

auto solver::gather_rows_(
    space& bodies, const voxel_field* voxels, float32 delta_seconds
) -> void {
    rows_.clear();
    pair_starts_.clear();
    sleeping_touches_.clear();
    auto& slots = bodies.slots_;
    for (const uint32 a_index : awake_) {
        auto& a = slots[a_index];
        const body_id own{.index = a_index, .generation = a.generation};
        solver_motion& a_motion = motions_[a_index];
        const vec3f a_velocity  = velocity_of(a_motion.at);
        const float32 lookahead = reach_[a_index];
        if (!bodies.touching_(voxels, own, a.collides_with, touching_, lookahead, reach_)) {
            held_[a_index] = 1;
            a_motion       = {};
            ++report_.unloaded;
            continue;
        }
        const float32 inverse_a = 1.0f / std::max(a.matter.mass, 1.0e-3f);

        // см. docs/physics-plan.md#5-быстрые-тела
        const auto is_driven = [&](const body_contact& touch) {
            return touch.other.is_valid() && moves_itself(slots[touch.other.index].motion);
        };
        const auto is_firm = [&](const body_contact& touch) {
            if (!touch.other.is_valid()) {
                return true;
            }
            const auto& other = slots[touch.other.index];
            return other.motion == body_motion::fixed ||
                (other.motion == body_motion::loose && (other.asleep || other.frozen));
        };
        bool squeezed = false;
        for (const body_contact& pressing : touching_) {
            if (!is_driven(pressing)) {
                continue;
            }
            for (const body_contact& holding : touching_) {
                if (is_firm(holding) &&
                    math::dot(pressing.manifold.normal, holding.manifold.normal) < -tuning_.squeeze_alignment) {
                    squeezed = true;
                }
            }
        }

        for (const body_contact& touch : touching_) {
            if (squeezed && is_driven(touch)) {
                continue;
            }
            contact_manifold made = touch.manifold;
            uint32 b_index               = body_id::no_index;
            float32 inverse_b            = 0.0f;
            vec3f carried{0.0f, 0.0f, 0.0f};
            uint32 carrier = body_id::no_index;
            float32 friction = a.matter.friction;
            uint64 pair_key  = mixed_key(mixed_key(a_index, a.generation), made.key);

            if (touch.other.is_valid()) {
                auto& other         = slots[touch.other.index];
                const bool solvable = other.motion == body_motion::loose && !other.asleep && !other.frozen;
                const float32 their_reach = reach_[touch.other.index];
                if (solvable &&
                    (their_reach > lookahead || (their_reach == lookahead && touch.other.index < a_index))) {
                    continue;
                }
                friction = std::sqrt(a.matter.friction * other.matter.friction);
                pair_key = mixed_key(mixed_key(pair_key, touch.other.index), other.generation);
                if (solvable) {
                    b_index   = touch.other.index;
                    inverse_b = 1.0f / std::max(other.matter.mass, 1.0e-3f);
                } else if (moves_itself(other.motion)) {
                    carried = other.velocity;
                    carrier = touch.other.index;
                    // см. docs/physics-plan.md#5-быстрые-тела
                    const vec3f stride = other.velocity * delta_seconds;
                    oriented_box before = other.box;
                    before.center       = other.box.center - stride;
                    const float32 pace  = math::length(stride);
                    const bool ahead_of = math::dot(a.box.center - before.center, stride) > 0.0f;
                    if (pace > tuning_.sweep_share * thinnest_of(a.box) && ahead_of) {
                        made = box_contact_facing(a.box, other.box, stride / pace);
                    }
                } else if (other.motion == body_motion::loose && other.asleep) {
                    const float32 closing = -math::dot(a_velocity, made.normal);
                    float32 deepest       = 0.0f;
                    for (uint32 index = 0; index < made.count; ++index) {
                        deepest = std::max(deepest, made.points[index].depth);
                    }
                    sleeping_touches_.push_back({
                        .toucher = a_index,
                        .sleeper = touch.other,
                        .shaken  = closing > tuning_.wake_speed || deepest > tuning_.sleep_depth,
                    });
                }
            } else {
                pair_key = mixed_key(pair_key, 0xFFFFFFFFULL);
            }

            float32 own_inverse = inverse_a;
            float32 their_inverse = inverse_b;
            if (inverse_b > 0.0f) {
                own_inverse   = std::max(inverse_a, inverse_b / tuning_.most_mass_ratio);
                their_inverse = std::max(inverse_b, own_inverse / tuning_.most_mass_ratio);
            }

            const auto [first, second] = tangents_of(made.normal);
            if (made.count > 0) {
                pair_starts_.push_back(static_cast<uint32>(rows_.size()));
            }
            for (uint32 index = 0; index < made.count; ++index) {
                const contact_point& point = made.points[index];
                contact_row row{
                    .a                = a_index,
                    .b                = b_index,
                    .normal           = made.normal,
                    .first_tangent    = first,
                    .second_tangent   = second,
                    .arm_a            = point.position - a.box.center,
                    .arm_b            = b_index != body_id::no_index ? point.position - slots[b_index].box.center
                                                                     : vec3f{0.0f, 0.0f, 0.0f},
                    .carried_velocity = carrier != body_id::no_index
                        ? carried + math::cross(slots[carrier].spin, point.position - slots[carrier].box.center)
                        : carried,
                    .depth            = point.depth,
                    .inverse_a        = own_inverse,
                    .inverse_b        = their_inverse,
                    .turning_a        = own_inverse / inverse_a,
                    .turning_b        = inverse_b > 0.0f ? their_inverse / inverse_b : 1.0f,
                    .friction         = friction,
                    .key              = mixed_key(pair_key, point.key),
                    .driven           = touch.other.is_valid() && moves_itself(slots[touch.other.index].motion),
                };
                row.levers      = {lever_of_(row, row.normal), lever_of_(row, first), lever_of_(row, second)};
                row.normal_mass = lever_mass_(row, 0);
                row.first_mass  = lever_mass_(row, 1);
                row.second_mass = lever_mass_(row, 2);

                if (const carried_impulse* found = carried_of_(row.key != 0 ? row.key : 1)) {
                    row.pushed        = found->pushed;
                    row.first_rubbed  = math::dot(found->rubbed, first);
                    row.second_rubbed = math::dot(found->rubbed, second);
                }
                rows_.push_back(row);
            }
            if (made.normal.y > tuning_.support_slope) {
                a.supported = true;
            } else if (b_index != body_id::no_index && made.normal.y < -tuning_.support_slope) {
                slots[b_index].supported = true;
            }
        }
    }
    report_.contacts = static_cast<uint32>(rows_.size());
}

// см. docs/physics-plan.md#5-быстрые-тела
auto solver::cap_contact_gains_(
    space& bodies
) -> void {
    for (const uint32 index : awake_) {
        auto& one          = bodies.slots_[index];
        const float32 rise = std::max(before_[index].y, tuning_.most_rise_speed);
        if (one.velocity.y > rise) {
            one.velocity.y = rise;
        }
        const float32 turning = math::length(one.spin);
        const float32 allowed = std::max(math::length(before_spin_[index]), tuning_.most_spin);
        if (turning > allowed) {
            one.spin = one.spin * (allowed / turning);
        }
    }
}

auto solver::settle_(
    space& bodies, float32 delta_seconds
) -> void {
    auto& slots = bodies.slots_;
    parent_.resize(slots.size());
    moving_.assign(slots.size(), 0);
    // см. docs/physics-plan.md#5-быстрые-тела
    for (const uint32 index : awake_) {
        parent_[index]        = index;
        const auto& one       = slots[index];
        const float32 reach   = std::max({one.box.half.x, one.box.half.y, one.box.half.z});
        const float32 surface = math::length(one.velocity) + math::length(one.spin) * reach;
        if (surface > tuning_.sleep_speed || held_[index] != 0) {
            moving_[index] = 1;
        }
    }
    // см. docs/physics-plan.md#3-решатель-без-вращения
    for (const contact_row& row : rows_) {
        if (row.depth > tuning_.sleep_depth && !row.driven) {
            moving_[row.a] = 1;
            if (row.b != body_id::no_index) {
                moving_[row.b] = 1;
            }
        }
    }
    // см. docs/physics-plan.md#сон-по-окрестности-движения
    for (const sleeping_touch& touch : sleeping_touches_) {
        if ((touch.shaken || moving_[touch.toucher] != 0) && bodies.is_asleep(touch.sleeper)) {
            bodies.wake(touch.sleeper);
            ++report_.woken;
        }
    }
    for (const contact_row& row : rows_) {
        if (row.b != body_id::no_index && (moving_[row.a] != 0 || moving_[row.b] != 0)) {
            const uint32 left  = root_(row.a);
            const uint32 right = root_(row.b);
            if (left != right) {
                parent_[std::max(left, right)] = std::min(left, right);
            }
        }
    }
    for (const uint32 index : awake_) {
        if (moving_[index] != 0) {
            moving_[root_(index)] = 1;
        }
    }
    for (const uint32 index : awake_) {
        auto& one         = slots[index];
        one.still_seconds = moving_[root_(index)] != 0 ? 0.0f : one.still_seconds + delta_seconds;
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (const contact_row& row : rows_) {
            if (row.b == body_id::no_index || std::abs(row.normal.y) <= tuning_.support_slope) {
                continue;
            }
            const bool a_above = row.normal.y > 0.0f;
            auto& upper        = slots[a_above ? row.a : row.b];
            const auto& lower  = slots[a_above ? row.b : row.a];
            if (upper.still_seconds > lower.still_seconds) {
                upper.still_seconds = lower.still_seconds;
                changed             = true;
            }
        }
    }
    for (const uint32 index : awake_) {
        auto& one = slots[index];
        if (one.still_seconds < tuning_.sleep_seconds) {
            continue;
        }
        one.asleep   = true;
        one.velocity = {0.0f, 0.0f, 0.0f};
        one.spin     = {0.0f, 0.0f, 0.0f};
    }
}

}  // namespace vw::physics
