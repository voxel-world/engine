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

struct flat_point final {
    float32 x = 0.0f;
    float32 z = 0.0f;
};

auto turn(const flat_point& o, const flat_point& a, const flat_point& b) -> float32 {
    return (a.x - o.x) * (b.z - o.z) - (a.z - o.z) * (b.x - o.x);
}

auto nearest_on_segment(const flat_point& p, const flat_point& a, const flat_point& b) -> flat_point {
    const float32 dx     = b.x - a.x;
    const float32 dz     = b.z - a.z;
    const float32 length = dx * dx + dz * dz;
    const float32 share  = length > 1.0e-8f ? std::clamp(((p.x - a.x) * dx + (p.z - a.z) * dz) / length, 0.0f, 1.0f)
                                            : 0.0f;
    return {a.x + dx * share, a.z + dz * share};
}

struct support_shape final {
    std::optional<flat_point> nearest_edge;
    float32 area = 0.0f;
    flat_point middle;
};

auto shape_of_support(std::span<flat_point> points, const flat_point& centre) -> support_shape {
    constexpr float32 inside_slack = 1.0e-3f;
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
    for (std::size_t index = 0; index < std::max<std::size_t>(count, 1); ++index) {
        made.middle.x += hull[index].x / static_cast<float32>(std::max<std::size_t>(count, 1));
        made.middle.z += hull[index].z / static_cast<float32>(std::max<std::size_t>(count, 1));
    }
    if (count >= 3) {
        for (std::size_t index = 0; index < count; ++index) {
            made.area += 0.5f * turn(hull[0], hull[index], hull[(index + 1) % count]);
        }
        bool inside = true;
        for (std::size_t index = 0; index < count && inside; ++index) {
            inside = turn(hull[index], hull[(index + 1) % count], centre) >= -inside_slack;
        }
        if (inside) {
            return made;
        }
    }
    flat_point nearest = hull[0];
    float32 closest    = std::numeric_limits<float32>::max();
    const std::size_t edges = std::max<std::size_t>(count, 1);
    for (std::size_t index = 0; index < edges; ++index) {
        const flat_point on = nearest_on_segment(centre, hull[index], hull[(index + 1) % edges]);
        const float32 far   = (on.x - centre.x) * (on.x - centre.x) + (on.z - centre.z) * (on.z - centre.z);
        if (far < closest) {
            closest = far;
            nearest = on;
        }
    }
    if (count >= 3 || closest > inside_slack * inside_slack) {
        made.nearest_edge = nearest;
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

// см. docs/physics-plan.md#3-решатель-без-вращения
auto solver::step(
    space& bodies, const voxel_field* voxels, float32 delta_seconds, const vec3f& gravity
) -> void {
    report_ = {};
    awake_.clear();
    auto& slots = bodies.slots_;
    pseudo_.assign(slots.size(), vec3f{0.0f, 0.0f, 0.0f});
    held_.assign(slots.size(), 0);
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
        one.velocity = one.velocity + gravity * delta_seconds;
    }
    report_.awake = static_cast<uint32>(awake_.size());

    gather_rows_(bodies, voxels, delta_seconds);
    keep_on_support_(bodies);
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
            if (inverse_b > 0.0f) {
                own_inverse = std::max(own_inverse, inverse_b / tuning_.most_mass_ratio);
                inverse_b   = std::max(inverse_b, own_inverse / tuning_.most_mass_ratio);
            }

            const auto [first, second] = tangents_of(made.normal);
            const vec3f other_velocity = b_index != body_id::no_index ? slots[b_index].velocity : carried;
            const float32 closing      = math::dot(a.velocity - other_velocity, made.normal);
            const float32 bounce       = -closing > tuning_.bounce_speed ? -closing * a.matter.restitution : 0.0f;

            for (uint32 index = 0; index < made.count; ++index) {
                const contact_point& point = made.points[index];
                contact_row row{
                    .a                = a_index,
                    .b                = b_index,
                    .normal           = made.normal,
                    .first_tangent    = first,
                    .second_tangent   = second,
                    .point            = point.position,
                    .carried_velocity = carried,
                    .depth            = point.depth,
                    .inverse_a        = own_inverse,
                    .inverse_b        = inverse_b,
                    .mass             = 1.0f / (own_inverse + inverse_b),
                    .target_speed     = point.depth < 0.0f ? point.depth / delta_seconds : bounce,
                    .friction         = friction,
                    .key              = mixed_key(pair_key, point.key),
                    .on_voxels        = !touch.other.is_valid(),
                };
                if (const auto found = carried_.find(row.key); found != carried_.end()) {
                    row.pushed        = found->second.pushed;
                    row.first_rubbed  = math::dot(found->second.rubbed, first);
                    row.second_rubbed = math::dot(found->second.rubbed, second);
                    const vec3f kick  = made.normal * row.pushed + first * row.first_rubbed + second * row.second_rubbed;
                    a.velocity        = a.velocity + kick * own_inverse;
                    if (b_index != body_id::no_index) {
                        slots[b_index].velocity = slots[b_index].velocity - kick * inverse_b;
                    }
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

auto solver::solve_velocities_(
    space& bodies
) -> void {
    auto& slots = bodies.slots_;
    for (contact_row& row : rows_) {
        vec3f& va        = slots[row.a].velocity;
        const bool paired = row.b != body_id::no_index;
        const vec3f vb   = paired ? slots[row.b].velocity : row.carried_velocity;

        const float32 closing = math::dot(va - vb, row.normal);
        const float32 wanted  = (row.target_speed - closing) * row.mass;
        const float32 total   = std::max(row.pushed + wanted, 0.0f);
        const float32 change  = total - row.pushed;
        row.pushed            = total;
        va                    = va + row.normal * (change * row.inverse_a);
        if (paired) {
            slots[row.b].velocity = slots[row.b].velocity - row.normal * (change * row.inverse_b);
        }

        const float32 limit = row.friction * row.pushed;
        for (const bool first : {true, false}) {
            const vec3f& tangent  = first ? row.first_tangent : row.second_tangent;
            float32& rubbed       = first ? row.first_rubbed : row.second_rubbed;
            const vec3f other     = paired ? slots[row.b].velocity : row.carried_velocity;
            const float32 sliding = math::dot(va - other, tangent);
            const float32 next    = std::clamp(rubbed - sliding * row.mass, -limit, limit);
            const float32 applied = next - rubbed;
            rubbed                = next;
            va                    = va + tangent * (applied * row.inverse_a);
            if (paired) {
                slots[row.b].velocity = slots[row.b].velocity - tangent * (applied * row.inverse_b);
            }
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
        const bool paired     = row.b != body_id::no_index;
        const float32 wanted  = tuning_.depth_correction * (row.depth - tuning_.allowed_depth) / delta_seconds;
        const vec3f pb        = paired ? pseudo_[row.b] : vec3f{0.0f, 0.0f, 0.0f};
        const float32 closing = math::dot(pseudo_[row.a] - pb, row.normal);
        const float32 total   = std::max(row.corrected + (wanted - closing) * row.mass, 0.0f);
        const float32 change  = total - row.corrected;
        row.corrected         = total;
        pseudo_[row.a]        = pseudo_[row.a] + row.normal * (change * row.inverse_a);
        if (paired) {
            pseudo_[row.b] = pseudo_[row.b] - row.normal * (change * row.inverse_b);
        }
    }
}

// см. docs/physics-plan.md#3-решатель-без-вращения
auto solver::keep_on_support_(
    space& bodies
) -> void {
    supports_.clear();
    for (const contact_row& row : rows_) {
        if (row.normal.y > tuning_.support_slope) {
            supports_.push_back({.body = row.a, .point = row.point, .on_voxels = row.on_voxels});
        } else if (row.b != body_id::no_index && row.normal.y < -tuning_.support_slope) {
            supports_.push_back({.body = row.b, .point = row.point});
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

        auto& one              = slots[owner];
        const flat_point centre{one.box.center.x, one.box.center.z};
        const support_shape held = shape_of_support({points.data(), count}, centre);
        const spatial::aabb seat = bounds_of(one.box);
        const float32 base       = (seat.max.x - seat.min.x) * (seat.max.z - seat.min.z);
        const bool too_small     = !on_voxels && held.area < tuning_.least_support_share * base;
        if (!held.nearest_edge && !too_small) {
            continue;
        }
        const flat_point from = held.nearest_edge.value_or(held.middle);
        vec3f away{centre.x - from.x, 0.0f, centre.z - from.z};
        const float32 length = math::length(away);
        const float32 spin   = static_cast<float32>(owner % 8U) * (std::numbers::pi_v<float32> / 4.0f);
        away                 = length > 1.0e-3f ? away / length : vec3f{std::cos(spin), 0.0f, std::sin(spin)};
        const float32 going  = math::dot(one.velocity, away);
        if (going < tuning_.slide_speed) {
            one.velocity = one.velocity + away * (tuning_.slide_speed - going);
        }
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
    for (const uint32 index : awake_) {
        const vec3f& speed = slots[index].velocity;
        if (math::dot(speed, speed) > still_squared || held_[index] != 0) {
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
    }
}

}  // namespace vw::physics
