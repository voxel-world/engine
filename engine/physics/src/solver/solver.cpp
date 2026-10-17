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

auto inverse_inertia_of(const oriented_box& box, float32 mass) -> vec3f {
    const float32 xx = box.half.x * box.half.x;
    const float32 yy = box.half.y * box.half.y;
    const float32 zz = box.half.z * box.half.z;
    const float32 third = mass / 3.0f;
    const auto inverse  = [](float32 moment) { return moment > 1.0e-6f ? 1.0f / moment : 0.0f; };
    return {inverse(third * (yy + zz)), inverse(third * (xx + zz)), inverse(third * (xx + yy))};
}

struct flat_point final {
    float32 x = 0.0f;
    float32 z = 0.0f;
};

auto turn(const flat_point& o, const flat_point& a, const flat_point& b) -> float32 {
    return (a.x - o.x) * (b.z - o.z) - (a.z - o.z) * (b.x - o.x);
}

struct support_shape final {
    float32 area = 0.0f;
    flat_point middle;
};

auto shape_of_support(std::span<flat_point> points) -> support_shape {
    std::ranges::sort(points, [](const flat_point& l, const flat_point& r) { return l.x != r.x ? l.x < r.x : l.z < r.z; });
    std::array<flat_point, 130> hull{};
    std::size_t count = 0;
    for (const flat_point& p : points) {
        while (count >= 2 && turn(hull[count - 2], hull[count - 1], p) <= 0.0f) {
            --count;
        }
        hull[count++] = p;
    }
    const std::size_t lower = count + 1;
    for (std::size_t index = points.size(); index-- > 1;) {
        const flat_point& p = points[index - 1];
        while (count >= lower && turn(hull[count - 2], hull[count - 1], p) <= 0.0f) {
            --count;
        }
        hull[count++] = p;
    }
    if (points.size() > 1) {
        --count;
    }
    support_shape made;
    const std::size_t corners = std::max<std::size_t>(count, 1);
    for (std::size_t index = 0; index < corners; ++index) {
        made.middle.x += hull[index].x / static_cast<float32>(corners);
        made.middle.z += hull[index].z / static_cast<float32>(corners);
    }
    for (std::size_t index = 1; index + 1 < count; ++index) {
        made.area += 0.5f * turn(hull[0], hull[index], hull[index + 1]);
    }
    return made;
}

}  // namespace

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

auto solver::relative_velocity_(
    const space& bodies, const contact_row& row
) const -> vec3f {
    const auto& a     = bodies.slots_[row.a];
    const vec3f own   = a.velocity + math::cross(a.spin, row.arm_a);
    if (row.b == body_id::no_index) {
        return own - row.carried_velocity;
    }
    const auto& b = bodies.slots_[row.b];
    return own - (b.velocity + math::cross(b.spin, row.arm_b));
}

auto solver::push_(
    space& bodies, const contact_row& row, const vec3f& impulse
) -> void {
    auto& a    = bodies.slots_[row.a];
    a.velocity = a.velocity + impulse * row.inverse_a;
    a.spin     = a.spin + turned_impulse_(row.a, row.turning_a, math::cross(row.arm_a, impulse));
    if (row.b != body_id::no_index) {
        auto& b    = bodies.slots_[row.b];
        b.velocity = b.velocity - impulse * row.inverse_b;
        b.spin     = b.spin - turned_impulse_(row.b, row.turning_b, math::cross(row.arm_b, impulse));
    }
}

auto solver::push_depth_(
    const contact_row& row, const vec3f& impulse
) -> void {
    pseudo_[row.a]      = pseudo_[row.a] + impulse * row.inverse_a;
    pseudo_spin_[row.a] = pseudo_spin_[row.a] + turned_impulse_(row.a, row.turning_a, math::cross(row.arm_a, impulse));
    if (row.b != body_id::no_index) {
        pseudo_[row.b]      = pseudo_[row.b] - impulse * row.inverse_b;
        pseudo_spin_[row.b] =
            pseudo_spin_[row.b] - turned_impulse_(row.b, row.turning_b, math::cross(row.arm_b, impulse));
    }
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

    for (uint32 index = 0; index < slots.size(); ++index) {
        const auto& one = slots[index];
        if (!one.alive || one.motion != body_motion::driven ||
            math::dot(one.velocity, one.velocity) <= tuning_.sleep_speed * tuning_.sleep_speed) {
            continue;
        }
        static_cast<void>(bodies.overlap(nullptr, grown(one.box, tuning_.contact_margin), every_layer, nearby_));
        for (const body_id near : nearby_) {
            if (bodies.motion_of(near) == body_motion::loose && bodies.is_asleep(near)) {
                bodies.wake(near);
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
        one.velocity   = one.velocity + gravity * delta_seconds;
        one.spin       = one.spin * damping;
        frames_[index] = {
            .inverse_inertia = inverse_inertia_of(one.box, std::max(one.matter.mass, 1.0e-3f)),
            .axes            = one.box.axes,
        };
    }
    report_.awake = static_cast<uint32>(awake_.size());

    gather_rows_(bodies, voxels, delta_seconds);
    nudge_off_small_supports_(bodies);
    for (uint32 round = 0; round < tuning_.velocity_iterations; ++round) {
        solve_velocities_(bodies);
    }
    for (uint32 round = 0; round < tuning_.position_iterations; ++round) {
        solve_depths_(delta_seconds);
    }

    for (const uint32 index : awake_) {
        auto& one = slots[index];
        if (held_[index] != 0) {
            continue;
        }
        oriented_box moved = one.box;
        moved.center       = one.box.center + (one.velocity + pseudo_[index]) * delta_seconds;
        moved.axes         = turned_by(one.box.axes, one.spin + pseudo_spin_[index], delta_seconds);
        bodies.place({.index = index, .generation = one.generation}, moved);
    }

    settle_(bodies, delta_seconds);

    next_carried_.clear();
    for (const contact_row& row : rows_) {
        next_carried_[row.key] = {
            .pushed = row.pushed,
            .rubbed = row.first_tangent * row.first_rubbed + row.second_tangent * row.second_rubbed,
        };
    }
    carried_.swap(next_carried_);
}

auto solver::gather_rows_(
    space& bodies, const voxel_field* voxels, float32 delta_seconds
) -> void {
    rows_.clear();
    auto& slots = bodies.slots_;
    for (const uint32 a_index : awake_) {
        auto& a = slots[a_index];
        const body_id own{.index = a_index, .generation = a.generation};
        if (!bodies.touching(voxels, own, a.collides_with, touching_, tuning_.contact_margin)) {
            held_[a_index] = 1;
            a.velocity     = {0.0f, 0.0f, 0.0f};
            a.spin         = {0.0f, 0.0f, 0.0f};
            ++report_.unloaded;
            continue;
        }
        const float32 inverse_a = 1.0f / std::max(a.matter.mass, 1.0e-3f);

        for (const body_contact& touch : touching_) {
            const contact_manifold& made = touch.manifold;
            uint32 b_index               = body_id::no_index;
            float32 inverse_b            = 0.0f;
            vec3f carried{0.0f, 0.0f, 0.0f};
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
                } else if (other.motion == body_motion::driven) {
                    carried = other.velocity;
                } else if (other.motion == body_motion::loose && other.asleep) {
                    const float32 closing = -math::dot(a.velocity, made.normal);
                    if (closing > tuning_.wake_speed) {
                        bodies.wake(touch.other);
                    }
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
                    .carried_velocity = carried,
                    .depth            = point.depth,
                    .inverse_a        = own_inverse,
                    .inverse_b        = their_inverse,
                    .turning_a        = own_inverse / inverse_a,
                    .turning_b        = inverse_b > 0.0f ? their_inverse / inverse_b : 1.0f,
                    .friction         = friction,
                    .key              = mixed_key(pair_key, point.key),
                    .on_voxels        = !touch.other.is_valid(),
                };
                row.normal_mass = row_mass_(row, row.normal);
                row.first_mass  = row_mass_(row, first);
                row.second_mass = row_mass_(row, second);

                const float32 closing = math::dot(relative_velocity_(bodies, row), row.normal);
                const float32 bounce  = -closing > tuning_.bounce_speed ? -closing * a.matter.restitution : 0.0f;
                row.target_speed      = point.depth < 0.0f ? point.depth / delta_seconds : bounce;

                if (const auto found = carried_.find(row.key); found != carried_.end()) {
                    row.pushed        = found->second.pushed;
                    row.first_rubbed  = math::dot(found->second.rubbed, first);
                    row.second_rubbed = math::dot(found->second.rubbed, second);
                    push_(bodies, row, made.normal * row.pushed + first * row.first_rubbed + second * row.second_rubbed);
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

// см. docs/physics-plan.md#4-вращение
auto solver::nudge_off_small_supports_(
    space& bodies
) -> void {
    supports_.clear();
    for (const contact_row& row : rows_) {
        const vec3f point = bodies.slots_[row.a].box.center + row.arm_a;
        if (row.normal.y > tuning_.support_slope) {
            supports_.push_back({.body = row.a, .point = point, .on_voxels = row.on_voxels});
        } else if (row.b != body_id::no_index && row.normal.y < -tuning_.support_slope) {
            supports_.push_back({.body = row.b, .point = point});
        }
    }
    std::ranges::sort(supports_, {}, &support_point::body);

    auto& slots = bodies.slots_;
    std::array<flat_point, 64> points{};
    for (std::size_t start = 0; start < supports_.size();) {
        const uint32 owner = supports_[start].body;
        std::size_t end    = start;
        std::size_t count  = 0;
        bool on_voxels     = false;
        while (end < supports_.size() && supports_[end].body == owner) {
            if (count < points.size()) {
                points[count++] = {supports_[end].point.x, supports_[end].point.z};
            }
            on_voxels = on_voxels || supports_[end].on_voxels;
            ++end;
        }
        start = end;
        if (on_voxels) {
            continue;
        }

        auto& one                = slots[owner];
        const support_shape held = shape_of_support({points.data(), count});
        const spatial::aabb seat = bounds_of(one.box);
        const float32 base       = (seat.max.x - seat.min.x) * (seat.max.z - seat.min.z);
        if (held.area >= tuning_.least_support_share * base) {
            continue;
        }
        vec3f away{one.box.center.x - held.middle.x, 0.0f, one.box.center.z - held.middle.z};
        const float32 length = math::length(away);
        const float32 spin   = static_cast<float32>(owner % 8U) * (std::numbers::pi_v<float32> / 4.0f);
        away                 = length > 1.0e-3f ? away / length : vec3f{std::cos(spin), 0.0f, std::sin(spin)};
        const float32 going  = math::dot(one.velocity, away);
        if (going < tuning_.slide_speed) {
            one.velocity = one.velocity + away * (tuning_.slide_speed - going);
        }
    }
}

auto solver::solve_velocities_(
    space& bodies
) -> void {
    for (contact_row& row : rows_) {
        const float32 closing = math::dot(relative_velocity_(bodies, row), row.normal);
        const float32 total   = std::max(row.pushed + (row.target_speed - closing) * row.normal_mass, 0.0f);
        const float32 change  = total - row.pushed;
        row.pushed            = total;
        push_(bodies, row, row.normal * change);

        const float32 limit = row.friction * row.pushed;
        for (const bool first : {true, false}) {
            const vec3f& tangent  = first ? row.first_tangent : row.second_tangent;
            float32& rubbed       = first ? row.first_rubbed : row.second_rubbed;
            const float32 mass    = first ? row.first_mass : row.second_mass;
            const float32 sliding = math::dot(relative_velocity_(bodies, row), tangent);
            const float32 next    = std::clamp(rubbed - sliding * mass, -limit, limit);
            const float32 applied = next - rubbed;
            rubbed                = next;
            push_(bodies, row, tangent * applied);
        }
    }
}

auto solver::solve_depths_(
    float32 delta_seconds
) -> void {
    for (contact_row& row : rows_) {
        if (row.depth <= tuning_.allowed_depth) {
            continue;
        }
        const float32 wanted = tuning_.depth_correction * (row.depth - tuning_.allowed_depth) / delta_seconds;
        vec3f closing_velocity = pseudo_[row.a] + math::cross(pseudo_spin_[row.a], row.arm_a);
        if (row.b != body_id::no_index) {
            closing_velocity = closing_velocity - (pseudo_[row.b] + math::cross(pseudo_spin_[row.b], row.arm_b));
        }
        const float32 closing = math::dot(closing_velocity, row.normal);
        const float32 total   = std::max(row.corrected + (wanted - closing) * row.normal_mass, 0.0f);
        const float32 change  = total - row.corrected;
        row.corrected         = total;
        push_depth_(row, row.normal * change);
    }
}

auto solver::settle_(
    space& bodies, float32 delta_seconds
) -> void {
    auto& slots = bodies.slots_;
    parent_.resize(slots.size());
    moving_.assign(slots.size(), 0);
    stillest_.assign(slots.size(), std::numeric_limits<float32>::max());
    group_of_root_.assign(slots.size(), 0);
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
    for (const contact_row& row : rows_) {
        if (row.depth > tuning_.sleep_depth) {
            moving_[root_(row.a)] = 1;
        }
    }
    const float32 still_squared = tuning_.sleep_speed * tuning_.sleep_speed;
    const float32 calm_squared  = tuning_.sleep_spin * tuning_.sleep_spin;
    for (const uint32 index : awake_) {
        const auto& one = slots[index];
        if (math::dot(one.velocity, one.velocity) > still_squared || math::dot(one.spin, one.spin) > calm_squared ||
            held_[index] != 0) {
            moving_[root_(index)] = 1;
        }
    }
    for (const uint32 index : awake_) {
        auto& one          = slots[index];
        const uint32 group = root_(index);
        one.still_seconds  = moving_[group] != 0 ? 0.0f : one.still_seconds + delta_seconds;
        stillest_[group]   = std::min(stillest_[group], one.still_seconds);
    }
    for (const uint32 index : awake_) {
        auto& one          = slots[index];
        const uint32 group = root_(index);
        if (stillest_[group] < tuning_.sleep_seconds) {
            continue;
        }
        if (group_of_root_[group] == 0) {
            group_of_root_[group] = next_sleep_group_++;
            if (next_sleep_group_ == 0) {
                next_sleep_group_ = 1;
            }
        }
        one.asleep      = true;
        one.sleep_group = group_of_root_[group];
        one.velocity    = {0.0f, 0.0f, 0.0f};
        one.spin        = {0.0f, 0.0f, 0.0f};
    }
}

}  // namespace vw::physics
