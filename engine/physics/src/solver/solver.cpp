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

// см. docs/physics-plan.md#4-вращение
auto solver::row_mass_(
    const contact_row& row, const vec3f& direction
) const -> float32 {
    const vec3f lever_a = math::cross(row.arm_a, direction);
    float32 resisting   = row.inverse_a + math::dot(turned_impulse_(row.a, row.turning_a, lever_a), lever_a);
    if (row.b != body_id::no_index) {
        const vec3f lever_b = math::cross(row.arm_b, direction);
        resisting += row.inverse_b + math::dot(turned_impulse_(row.b, row.turning_b, lever_b), lever_b);
    }
    return resisting > 1.0e-9f ? 1.0f / resisting : 0.0f;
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

auto solver::closing_(
    const contact_row& row, std::size_t axis, const vec3f& direction
) const -> float32 {
    const row_lever& lever = row.levers[axis];
    const solver_motion& a = motions_[row.a];
    float32 closing = math::dot(a.velocity - row.carried_velocity, direction) + math::dot(a.spin, lever.lever_a);
    if (row.b != body_id::no_index) {
        const solver_motion& b = motions_[row.b];
        closing -= math::dot(b.velocity, direction) + math::dot(b.spin, lever.lever_b);
    }
    return closing;
}

auto solver::push_along_(
    const contact_row& row, std::size_t axis, const vec3f& direction, float32 amount
) -> void {
    const row_lever& lever = row.levers[axis];
    solver_motion& a       = motions_[row.a];
    a.velocity             = a.velocity + direction * (amount * row.inverse_a);
    a.spin                 = a.spin + lever.turn_a * amount;
    if (row.b != body_id::no_index) {
        solver_motion& b = motions_[row.b];
        b.velocity       = b.velocity - direction * (amount * row.inverse_b);
        b.spin           = b.spin - lever.turn_b * amount;
    }
}

auto solver::relative_velocity_(
    const contact_row& row
) const -> vec3f {
    const solver_motion& a = motions_[row.a];
    const vec3f own        = a.velocity + math::cross(a.spin, row.arm_a);
    if (row.b == body_id::no_index) {
        return own - row.carried_velocity;
    }
    const solver_motion& b = motions_[row.b];
    return own - (b.velocity + math::cross(b.spin, row.arm_b));
}

auto solver::push_(
    const contact_row& row, const vec3f& impulse
) -> void {
    solver_motion& a = motions_[row.a];
    a.velocity       = a.velocity + impulse * row.inverse_a;
    a.spin           = a.spin + turned_impulse_(row.a, row.turning_a, math::cross(row.arm_a, impulse));
    if (row.b != body_id::no_index) {
        solver_motion& b = motions_[row.b];
        b.velocity       = b.velocity - impulse * row.inverse_b;
        b.spin           = b.spin - turned_impulse_(row.b, row.turning_b, math::cross(row.arm_b, impulse));
    }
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
    pseudo_.assign(slots.size(), vec3f{0.0f, 0.0f, 0.0f});
    pseudo_spin_.assign(slots.size(), vec3f{0.0f, 0.0f, 0.0f});
    held_.assign(slots.size(), 0);
    frames_.resize(slots.size());
    motions_.resize(slots.size());
    parent_.resize(slots.size());
    before_.resize(slots.size());
    before_spin_.resize(slots.size());

    for (uint32 index = 0; index < slots.size(); ++index) {
        const auto& one = slots[index];
        if (!one.alive || !moves_itself(one.motion) ||
            math::dot(one.velocity, one.velocity) <= tuning_.sleep_speed * tuning_.sleep_speed) {
            continue;
        }
        static_cast<void>(bodies.overlap(nullptr, grown(one.box, tuning_.contact_margin), every_layer, nearby_));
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
        one.velocity        = one.velocity + gravity * delta_seconds;
        one.spin            = one.spin * damping;
        before_[index]      = one.velocity;
        before_spin_[index] = one.spin;
        motions_[index]     = {.velocity = one.velocity, .spin = one.spin};
        frames_[index] = {
            .inverse_inertia = inverse_inertia_of(one.box, std::max(one.matter.mass, 1.0e-3f)),
            .axes            = one.box.axes,
        };
    }
    report_.awake = static_cast<uint32>(awake_.size());

    gather_rows_(bodies, voxels, delta_seconds);
    group_islands_();
    lay_levels_();
    solve_velocities_();
    for (const uint32 index : awake_) {
        slots[index].velocity = motions_[index].velocity;
        slots[index].spin     = motions_[index].spin;
    }
    cap_contact_gains_(bodies);
    for (uint32 round = 0; round < tuning_.position_iterations; ++round) {
        solve_depths_(delta_seconds);
    }

    move_(bodies, voxels, delta_seconds);
    settle_(bodies, delta_seconds);
    keep_carried_();
}

// см. docs/physics-plan.md#5-быстрые-тела
auto solver::move_(
    space& bodies, const voxel_field* voxels, float32 delta_seconds
) -> void {
    auto& slots = bodies.slots_;
    for (const uint32 index : awake_) {
        auto& one = slots[index];
        if (held_[index] != 0) {
            continue;
        }
        const body_id own{.index = index, .generation = one.generation};
        vec3f travel        = (one.velocity + pseudo_[index]) * delta_seconds;
        oriented_box moved  = one.box;
        moved.axes          = turned_by(one.box.axes, one.spin + pseudo_spin_[index], delta_seconds);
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
    sleeping_touches_.clear();
    auto& slots = bodies.slots_;
    for (const uint32 a_index : awake_) {
        auto& a = slots[a_index];
        const body_id own{.index = a_index, .generation = a.generation};
        solver_motion& a_motion = motions_[a_index];
        const float32 lookahead =
            tuning_.contact_margin + std::min(math::length(a_motion.velocity) * delta_seconds, tuning_.lookahead_reach);
        if (!bodies.touching_(voxels, own, a.collides_with, touching_, lookahead, a_index)) {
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
                if (solvable && touch.other.index < a_index) {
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
                    const float32 closing = -math::dot(a_motion.velocity, made.normal);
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
            const std::size_t first_row = rows_.size();
            bool carried_any            = false;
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
                    .rank             = static_cast<uint8>(
                        !touch.other.is_valid() ? 2U : b_index != body_id::no_index ? 1U
                        : moves_itself(slots[touch.other.index].motion) ? 0U : 2U
                    ),
                    .driven           = touch.other.is_valid() && moves_itself(slots[touch.other.index].motion),
                };
                row.levers      = {lever_of_(row, row.normal), lever_of_(row, first), lever_of_(row, second)};
                row.normal_mass = lever_mass_(row, 0);
                row.first_mass  = lever_mass_(row, 1);
                row.second_mass = lever_mass_(row, 2);

                row.target_speed = point.depth < 0.0f ? point.depth / delta_seconds : 0.0f;

                if (const carried_impulse* found = carried_of_(row.key != 0 ? row.key : 1)) {
                    carried_any       = true;
                    row.pushed        = found->pushed;
                    row.first_rubbed  = math::dot(found->rubbed, first);
                    row.second_rubbed = math::dot(found->rubbed, second);
                    push_(row, made.normal * row.pushed + first * row.first_rubbed + second * row.second_rubbed);
                }
                rows_.push_back(row);
            }
            // см. docs/physics-plan.md#5-быстрые-тела
            if (!carried_any && made.count > 1) {
                vec3f middle{0.0f, 0.0f, 0.0f};
                for (uint32 index = 0; index < made.count; ++index) {
                    middle = middle + made.points[index].position;
                }
                contact_row centre = rows_[first_row];
                centre.arm_a       = middle * (1.0f / static_cast<float32>(made.count)) - a.box.center;
                centre.arm_b       = b_index != body_id::no_index
                    ? middle * (1.0f / static_cast<float32>(made.count)) - slots[b_index].box.center
                    : vec3f{0.0f, 0.0f, 0.0f};
                const float32 closing = math::dot(relative_velocity_(centre), made.normal);
                const float32 total   = std::max((centre.target_speed - closing) * row_mass_(centre, made.normal), 0.0f);
                const float32 share   = total / static_cast<float32>(made.count);
                for (std::size_t index = first_row; index < rows_.size(); ++index) {
                    rows_[index].pushed = share;
                    push_(rows_[index], made.normal * share);
                }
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
auto solver::group_islands_() -> void {
    for (const uint32 index : awake_) {
        parent_[index] = index;
    }
    for (const contact_row& row : rows_) {
        if (row.b != body_id::no_index) {
            const uint32 left  = root_(row.a);
            const uint32 right = root_(row.b);
            if (left != right) {
                parent_[std::max(left, right)] = std::min(left, right);
            }
        }
    }
    island_size_.assign(parent_.size(), 0);
    island_ordinal_.resize(parent_.size());
    uint32 islands = 0;
    for (const uint32 index : awake_) {
        const uint32 root = root_(index);
        ++island_size_[root];
        if (root == index) {
            island_ordinal_[index] = islands++;
        }
    }
    constexpr uint32 ranks = 3;
    sort_counts_.assign(static_cast<std::size_t>(islands) * ranks + 1, 0);
    for (contact_row& row : rows_) {
        row.island = root_(row.a);
        ++sort_counts_[island_ordinal_[row.island] * ranks + row.rank + 1];
    }
    for (std::size_t bucket = 1; bucket < sort_counts_.size(); ++bucket) {
        sort_counts_[bucket] += sort_counts_[bucket - 1];
    }
    sorted_rows_.resize(rows_.size());
    for (contact_row& row : rows_) {
        sorted_rows_[sort_counts_[island_ordinal_[row.island] * ranks + row.rank]++] = std::move(row);
    }
    rows_.swap(sorted_rows_);
}

// см. docs/physics-plan.md#5-быстрые-тела
auto solver::lay_levels_() -> void {
    constexpr uint32 unknown = std::numeric_limits<uint32>::max();
    level_.assign(parent_.size(), unknown);
    for (const contact_row& row : rows_) {
        if (row.b == body_id::no_index && row.normal.y > tuning_.support_slope) {
            level_[row.a] = 0;
        }
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (const contact_row& row : rows_) {
            if (row.b == body_id::no_index) {
                continue;
            }
            const auto lift = [&](uint32 above, uint32 below) {
                if (level_[below] != unknown && level_[below] + 1 < level_[above]) {
                    level_[above] = level_[below] + 1;
                    changed       = true;
                }
            };
            if (row.normal.y > tuning_.support_slope) {
                lift(row.a, row.b);
            } else if (row.normal.y < -tuning_.support_slope) {
                lift(row.b, row.a);
            }
        }
    }

    shock_order_.clear();
    for (uint32 index = 0; index < rows_.size(); ++index) {
        contact_row& row = rows_[index];
        row.lower        = 0;
        if (row.b != body_id::no_index) {
            if (row.normal.y > tuning_.support_slope) {
                row.lower = 2;
            } else if (row.normal.y < -tuning_.support_slope) {
                row.lower = 1;
            }
        }
        const uint32 below = row.lower == 2 ? row.b : row.a;
        row.floor_level    = level_[below];
        if (row.lower != 0) {
            row.shock_normal_mass = upper_mass_(row, 0);
            row.shock_first_mass  = upper_mass_(row, 1);
            row.shock_second_mass = upper_mass_(row, 2);
        }
    }
    constexpr uint64 highest_level = (1ULL << 12U) - 1;
    shock_keys_.clear();
    for (uint32 index = 0; index < rows_.size(); ++index) {
        const contact_row& row = rows_[index];
        const uint64 level     = std::min<uint64>(row.floor_level, highest_level);
        shock_keys_.push_back((uint64{island_ordinal_[row.island]} << 44U) | (level << 32U) | index);
    }
    std::ranges::sort(shock_keys_);
    for (const uint64 key : shock_keys_) {
        shock_order_.push_back(static_cast<uint32>(key));
    }
}

auto solver::upper_mass_(
    const contact_row& row, std::size_t axis
) const -> float32 {
    const row_lever& lever  = row.levers[axis];
    const bool upper_is_a   = row.lower == 2;
    const float32 resisting = upper_is_a ? row.inverse_a + math::dot(lever.turn_a, lever.lever_a)
                                         : row.inverse_b + math::dot(lever.turn_b, lever.lever_b);
    return resisting > 1.0e-9f ? 1.0f / resisting : 0.0f;
}

auto solver::push_upper_along_(
    const contact_row& row, std::size_t axis, const vec3f& direction, float32 amount
) -> void {
    const row_lever& lever = row.levers[axis];
    if (row.lower == 2) {
        solver_motion& a = motions_[row.a];
        a.velocity       = a.velocity + direction * (amount * row.inverse_a);
        a.spin           = a.spin + lever.turn_a * amount;
    } else {
        solver_motion& b = motions_[row.b];
        b.velocity       = b.velocity - direction * (amount * row.inverse_b);
        b.spin           = b.spin - lever.turn_b * amount;
    }
}

auto solver::solve_on_lower_(
    contact_row& row
) -> void {
    const float32 closing = closing_(row, 0, row.normal);
    const float32 total   = std::max(row.pushed + (row.target_speed - closing) * row.shock_normal_mass, 0.0f);
    const float32 change  = total - row.pushed;
    row.pushed            = total;
    push_upper_along_(row, 0, row.normal, change);

    const float32 limit = row.friction * row.pushed;
    for (const bool first : {true, false}) {
        const std::size_t axis = first ? 1 : 2;
        const vec3f& tangent   = first ? row.first_tangent : row.second_tangent;
        float32& rubbed        = first ? row.first_rubbed : row.second_rubbed;
        const float32 mass     = first ? row.shock_first_mass : row.shock_second_mass;
        const float32 sliding  = closing_(row, axis, tangent);
        const float32 next     = std::clamp(rubbed - sliding * mass, -limit, limit);
        const float32 applied  = next - rubbed;
        rubbed                 = next;
        push_upper_along_(row, axis, tangent, applied);
    }
}

auto solver::solve_velocities_() -> void {
    for (std::size_t start = 0; start < rows_.size();) {
        std::size_t end = start;
        while (end < rows_.size() && rows_[end].island == rows_[start].island) {
            ++end;
        }
        const float32 size = static_cast<float32>(std::max(island_size_[rows_[start].island], 1U));
        const auto rounds  = std::clamp(
            static_cast<uint32>(static_cast<float32>(tuning_.least_iterations) +
                                tuning_.iterations_per_doubling * std::log2(size)),
            tuning_.least_iterations, tuning_.most_iterations
        );
        for (uint32 round = 0; round < rounds; ++round) {
            for (std::size_t index = start; index < end; ++index) {
                solve_row_(rows_[index]);
            }
        }
        start = end;
    }
    for (uint32 round = 0; round < tuning_.shock_iterations; ++round) {
        for (const uint32 index : shock_order_) {
            contact_row& row = rows_[index];
            if (row.lower != 0) {
                solve_on_lower_(row);
            } else {
                solve_row_(row);
            }
        }
    }
}

// см. docs/physics-plan.md#строка-с-готовыми-рычагами
auto solver::solve_row_(
    contact_row& row
) -> void {
    const float32 closing = closing_(row, 0, row.normal);
    const float32 total   = std::max(row.pushed + (row.target_speed - closing) * row.normal_mass, 0.0f);
    const float32 change  = total - row.pushed;
    row.pushed            = total;
    push_along_(row, 0, row.normal, change);

    const float32 limit = row.friction * row.pushed;
    for (const bool first : {true, false}) {
        const std::size_t axis = first ? 1 : 2;
        const vec3f& tangent   = first ? row.first_tangent : row.second_tangent;
        float32& rubbed        = first ? row.first_rubbed : row.second_rubbed;
        const float32 mass     = first ? row.first_mass : row.second_mass;
        const float32 sliding  = closing_(row, axis, tangent);
        const float32 next     = std::clamp(rubbed - sliding * mass, -limit, limit);
        const float32 applied  = next - rubbed;
        rubbed                 = next;
        push_along_(row, axis, tangent, applied);
    }
}

auto solver::solve_depths_(
    float32 delta_seconds
) -> void {
    for (contact_row& row : rows_) {
        if (row.depth <= tuning_.allowed_depth || row.driven) {
            continue;
        }
        const float32 wanted = std::min(
            tuning_.depth_correction * (row.depth - tuning_.allowed_depth) / delta_seconds,
            tuning_.most_correction_speed
        );
        const row_lever& lever = row.levers[0];
        float32 closing = math::dot(pseudo_[row.a], row.normal) + math::dot(pseudo_spin_[row.a], lever.lever_a);
        if (row.b != body_id::no_index) {
            closing -= math::dot(pseudo_[row.b], row.normal) + math::dot(pseudo_spin_[row.b], lever.lever_b);
        }
        const float32 total  = std::max(row.corrected + (wanted - closing) * row.normal_mass, 0.0f);
        const float32 change = total - row.corrected;
        row.corrected        = total;
        pseudo_[row.a]       = pseudo_[row.a] + row.normal * (change * row.inverse_a);
        pseudo_spin_[row.a]  = pseudo_spin_[row.a] + lever.turn_a * change;
        if (row.b != body_id::no_index) {
            pseudo_[row.b]      = pseudo_[row.b] - row.normal * (change * row.inverse_b);
            pseudo_spin_[row.b] = pseudo_spin_[row.b] - lever.turn_b * change;
        }
    }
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
