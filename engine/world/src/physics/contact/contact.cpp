module vw.world;

import std;
import vw.core;

namespace vw::physics {
namespace {

constexpr std::size_t most_clipped = 16;
constexpr float32 edge_preference  = 0.95f;
constexpr float32 edge_slack       = 0.01f;
constexpr float32 merge_distance   = 0.05f;

struct polygon final {
    std::array<vec3f, most_clipped> points{};
    std::size_t count = 0;
};

auto at(
    const vec3f& v, std::size_t index
) -> float32 {
    return index == 0 ? v.x : index == 1 ? v.y : v.z;
}

auto half_of(
    const oriented_box& box, std::size_t index
) -> float32 {
    return at(box.half, index);
}

auto unit_axis(
    std::size_t index, float32 sign
) -> vec3f {
    return {index == 0 ? sign : 0.0f, index == 1 ? sign : 0.0f, index == 2 ? sign : 0.0f};
}

auto sign_of(
    float32 value
) -> float32 {
    return value >= 0.0f ? 1.0f : -1.0f;
}

auto reach_along(
    const oriented_box& box, const vec3f& axis
) -> float32 {
    return std::abs(math::dot(box.axes[0], axis)) * box.half.x +
        std::abs(math::dot(box.axes[1], axis)) * box.half.y +
        std::abs(math::dot(box.axes[2], axis)) * box.half.z;
}

auto face_of(
    const oriented_box& box, std::size_t axis, float32 sign
) -> polygon {
    const std::size_t u_axis = (axis + 1) % 3;
    const std::size_t v_axis = (axis + 2) % 3;
    const vec3f middle       = box.center + box.axes[axis] * (half_of(box, axis) * sign);
    const vec3f u            = box.axes[u_axis] * half_of(box, u_axis);
    const vec3f v            = box.axes[v_axis] * half_of(box, v_axis);
    polygon face;
    face.points[0] = middle + u + v;
    face.points[1] = middle - u + v;
    face.points[2] = middle - u - v;
    face.points[3] = middle + u - v;
    face.count     = 4;
    return face;
}

auto clipped(
    const polygon& in, const vec3f& normal, float32 limit
) -> polygon {
    polygon out;
    if (in.count == 0) {
        return out;
    }
    for (std::size_t index = 0; index < in.count; ++index) {
        const vec3f& a      = in.points[index];
        const vec3f& b      = in.points[(index + 1) % in.count];
        const float32 a_out = math::dot(normal, a) - limit;
        const float32 b_out = math::dot(normal, b) - limit;
        if (a_out <= 0.0f && out.count < most_clipped) {
            out.points[out.count++] = a;
        }
        if ((a_out <= 0.0f) != (b_out <= 0.0f) && out.count < most_clipped) {
            const float32 share     = a_out / (a_out - b_out);
            out.points[out.count++] = a + (b - a) * share;
        }
    }
    return out;
}

auto point_key(
    const oriented_box& box, const vec3f& point
) -> uint32 {
    const vec3f apart = point - box.center;
    const auto step   = [&](std::size_t index) {
        return static_cast<uint32>(
            static_cast<int32>(std::lround(math::dot(apart, box.axes[index]) * 2.0f))
        );
    };
    return (step(0) * 73856093U) ^ (step(1) * 19349663U) ^ (step(2) * 83492791U);
}

auto reduced(
    std::span<const contact_point> points, const vec3f& normal, contact_manifold& into
) -> void {
    into.count = 0;
    if (points.empty()) {
        return;
    }
    if (points.size() <= most_contact_points) {
        for (const contact_point& one : points) {
            into.points[into.count++] = one;
        }
        return;
    }
    std::size_t first = 0;
    for (std::size_t index = 1; index < points.size(); ++index) {
        if (points[index].depth > points[first].depth) {
            first = index;
        }
    }
    std::size_t second = first;
    float32 farthest   = -1.0f;
    for (std::size_t index = 0; index < points.size(); ++index) {
        const float32 far = math::distance_squared(points[index].position, points[first].position);
        if (far > farthest) {
            farthest = far;
            second   = index;
        }
    }
    const vec3f base   = points[first].position;
    const vec3f along  = points[second].position - base;
    const auto area_of = [&](std::size_t index) {
        return math::dot(math::cross(along, points[index].position - base), normal);
    };
    std::size_t third  = first;
    std::size_t fourth = first;
    float32 widest     = 0.0f;
    float32 narrowest  = 0.0f;
    for (std::size_t index = 0; index < points.size(); ++index) {
        const float32 area = area_of(index);
        if (area > widest) {
            widest = area;
            third  = index;
        }
        if (area < narrowest) {
            narrowest = area;
            fourth    = index;
        }
    }
    for (const std::size_t chosen : {first, second, third, fourth}) {
        const bool repeated = std::ranges::any_of(
            std::span{into.points.data(), into.count}, [&](const contact_point& kept) {
                return kept.key == points[chosen].key && kept.position == points[chosen].position;
            }
        );
        if (!repeated) {
            into.points[into.count++] = points[chosen];
        }
    }
}

struct separating_axis final {
    vec3f axis{0.0f, 1.0f, 0.0f};
    float32 depth = std::numeric_limits<float32>::max();
    uint32 id     = 0;
};

auto closest_between_lines(
    const vec3f& p, const vec3f& d, float32 p_reach, const vec3f& q, const vec3f& e, float32 q_reach
) -> std::pair<vec3f, vec3f> {
    const vec3f r      = p - q;
    const float32 dd   = math::dot(d, d);
    const float32 ee   = math::dot(e, e);
    const float32 de   = math::dot(d, e);
    const float32 dr   = math::dot(d, r);
    const float32 er   = math::dot(e, r);
    const float32 deno = dd * ee - de * de;
    float32 s          = deno > 1.0e-6f ? (de * er - ee * dr) / deno : 0.0f;
    s                  = std::clamp(s, -p_reach, p_reach);
    float32 t          = ee > 1.0e-6f ? (de * s + er) / ee : 0.0f;
    t                  = std::clamp(t, -q_reach, q_reach);
    s                  = dd > 1.0e-6f ? std::clamp((de * t - dr) / dd, -p_reach, p_reach) : 0.0f;
    return {p + d * s, q + e * t};
}

auto face_contact(
    const oriented_box& reference,
    std::size_t face_axis,
    const vec3f& toward,
    const oriented_box& incident
) -> polygon {
    const float32 side   = sign_of(math::dot(reference.axes[face_axis], toward));
    const vec3f out      = reference.axes[face_axis] * side;
    std::size_t flat     = 0;
    float32 most_against = -1.0f;
    for (std::size_t index = 0; index < 3; ++index) {
        const float32 against = std::abs(math::dot(incident.axes[index], out));
        if (against > most_against) {
            most_against = against;
            flat         = index;
        }
    }
    const float32 flat_side = -sign_of(math::dot(incident.axes[flat], out));
    polygon face            = face_of(incident, flat, flat_side);
    for (std::size_t index = 1; index < 3; ++index) {
        const std::size_t edge = (face_axis + index) % 3;
        const vec3f along      = reference.axes[edge];
        const float32 middle   = math::dot(along, reference.center);
        const float32 reach    = half_of(reference, edge);
        face                   = clipped(face, along, middle + reach);
        face                   = clipped(face, along * -1.0f, -(middle - reach));
    }
    return face;
}

}  // namespace

auto box_contact(
    const oriented_box& a, const oriented_box& b
) -> std::optional<contact_manifold> {
    const vec3f apart = b.center - a.center;
    separating_axis face_best;
    separating_axis edge_best;
    const auto test = [&](const vec3f& axis, uint32 id, separating_axis& best) {
        const float32 along = math::dot(apart, axis);
        const float32 depth = reach_along(a, axis) + reach_along(b, axis) - std::abs(along);
        if (depth < 0.0f) {
            return false;
        }
        if (depth < best.depth) {
            best = {.axis = along >= 0.0f ? axis : axis * -1.0f, .depth = depth, .id = id};
        }
        return true;
    };
    for (uint32 index = 0; index < 3; ++index) {
        if (!test(a.axes[index], index, face_best) || !test(b.axes[index], 3 + index, face_best)) {
            return std::nullopt;
        }
    }
    for (uint32 i = 0; i < 3; ++i) {
        for (uint32 j = 0; j < 3; ++j) {
            const vec3f across   = math::cross(a.axes[i], b.axes[j]);
            const float32 length = math::length(across);
            if (length > 1.0e-4f && !test(across / length, 6 + i * 3 + j, edge_best)) {
                return std::nullopt;
            }
        }
    }

    contact_manifold made;
    const bool by_edge = edge_best.depth * (1.0f / edge_preference) + edge_slack < face_best.depth;
    if (by_edge) {
        const vec3f toward_b = edge_best.axis;
        const uint32 i       = (edge_best.id - 6) / 3;
        const uint32 j       = (edge_best.id - 6) % 3;
        vec3f on_a           = a.center;
        vec3f on_b           = b.center;
        for (uint32 k = 0; k < 3; ++k) {
            if (k != i) {
                on_a = on_a + a.axes[k] * (half_of(a, k) * sign_of(math::dot(a.axes[k], toward_b)));
            }
            if (k != j) {
                on_b =
                    on_b + b.axes[k] * (half_of(b, k) * -sign_of(math::dot(b.axes[k], toward_b)));
            }
        }
        const auto [near_a, near_b] =
            closest_between_lines(on_a, a.axes[i], half_of(a, i), on_b, b.axes[j], half_of(b, j));
        const vec3f middle = (near_a + near_b) * 0.5f;
        made.normal        = toward_b * -1.0f;
        made.points[0]     = {
                .position = middle, .depth = edge_best.depth, .key = point_key(a, middle)
        };
        made.count = 1;
        made.key   = edge_best.id;
        return made;
    }

    const bool from_a             = face_best.id < 3;
    const oriented_box& reference = from_a ? a : b;
    const oriented_box& incident  = from_a ? b : a;
    const std::size_t face_axis   = face_best.id % 3;
    const vec3f toward            = from_a ? face_best.axis : face_best.axis * -1.0f;
    const float32 side            = sign_of(math::dot(reference.axes[face_axis], toward));
    const vec3f out               = reference.axes[face_axis] * side;
    const float32 surface = math::dot(out, reference.center) + half_of(reference, face_axis);
    const polygon face    = face_contact(reference, face_axis, toward, incident);

    std::array<contact_point, most_clipped> found{};
    std::size_t found_count = 0;
    for (std::size_t index = 0; index < face.count; ++index) {
        const vec3f& point  = face.points[index];
        const float32 depth = surface - math::dot(out, point);
        if (depth >= 0.0f) {
            found[found_count++] = {.position = point, .depth = depth, .key = point_key(a, point)};
        }
    }
    made.normal = from_a ? out * -1.0f : out;
    made.key    = face_best.id;
    reduced({found.data(), found_count}, made.normal, made);
    if (made.count == 0) {
        const vec3f middle = closest_point(b, a.center);
        made.points[0]     = {
                .position = middle, .depth = face_best.depth, .key = point_key(a, middle)
        };
        made.count = 1;
    }
    return made;
}

auto box_contact_facing(
    const oriented_box& a, const oriented_box& b, const vec3f& toward_a
) -> contact_manifold {
    std::size_t face_axis = 0;
    float32 most_along    = -1.0f;
    for (std::size_t index = 0; index < 3; ++index) {
        const float32 along = std::abs(math::dot(b.axes[index], toward_a));
        if (along > most_along) {
            most_along = along;
            face_axis  = index;
        }
    }
    const float32 side    = sign_of(math::dot(b.axes[face_axis], toward_a));
    const vec3f out       = b.axes[face_axis] * side;
    const float32 surface = math::dot(out, b.center) + half_of(b, face_axis);
    const polygon face    = face_contact(b, face_axis, toward_a, a);

    std::array<contact_point, most_clipped> found{};
    std::size_t found_count = 0;
    for (std::size_t index = 0; index < face.count; ++index) {
        const vec3f& point   = face.points[index];
        found[found_count++] = {
            .position = point, .depth = surface - math::dot(out, point), .key = point_key(a, point)
        };
    }
    contact_manifold made;
    made.normal = out;
    made.key    = 3U + static_cast<uint32>(face_axis);
    reduced({found.data(), found_count}, made.normal, made);
    if (made.count == 0) {
        const vec3f middle = closest_point(b, a.center);
        made.points[0]     = {
                .position = middle,
                .depth    = surface - math::dot(out, middle),
                .key      = point_key(a, middle)
        };
        made.count = 1;
    }
    return made;
}

auto voxel_contact_finder::region_for(
    const oriented_box& box, float32 cell_units
) -> cell_box {
    const spatial::aabb bounds = bounds_of(box);
    cell_box region            = cells_under(bounds.min, bounds.max, cell_units);
    region.low                 = region.low - vec3i{1, 1, 1};
    region.high                = region.high + vec3i{1, 1, 1};
    return region;
}

auto voxel_contact_finder::find(
    const oriented_box& box,
    const voxel_block& block,
    float32 cell_units,
    std::vector<contact_manifold>& out,
    float32 inflated
) -> void {
    groups_.clear();
    touched_.clear();
    const spatial::aabb bounds = bounds_of(box);
    const cell_box cells       = cells_under(bounds.min, bounds.max, cell_units);
    const vec3f extent{
        reach_along(box, {1.0f, 0.0f, 0.0f}),
        reach_along(box, {0.0f, 1.0f, 0.0f}),
        reach_along(box, {0.0f, 0.0f, 1.0f})
    };
    const cell_overlap meeting{box, cell_units};
    oriented_box real = box;
    real.half         = {
        std::max(box.half.x - inflated, 0.0f),
        std::max(box.half.y - inflated, 0.0f),
        std::max(box.half.z - inflated, 0.0f)
    };
    std::optional<cell_overlap> meeting_real;

    for (int32 y = cells.low.y; y <= cells.high.y; ++y) {
        for (int32 z = cells.low.z; z <= cells.high.z; ++z) {
            for (int32 x = cells.low.x; x <= cells.high.x; ++x) {
                const vec3i cell{x, y, z};
                if (!block.is_solid(cell)) {
                    continue;
                }
                const vec3f low{
                    static_cast<float32>(x) * cell_units,
                    static_cast<float32>(y) * cell_units,
                    static_cast<float32>(z) * cell_units
                };
                const oriented_box shape =
                    upright_box(low, low + vec3f{cell_units, cell_units, cell_units});
                if (!meeting.meets(box.center, cell)) {
                    continue;
                }
                const vec3f apart = box.center - shape.center;

                std::array<bool, 3> open{};
                bool any_open = false;
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    const int32 step = at(apart, axis) >= 0.0f ? 1 : -1;
                    vec3i beside     = cell;
                    (axis == 0 ? beside.x : axis == 1 ? beside.y : beside.z) += step;
                    open[axis] = !block.is_solid(beside);
                    any_open   = any_open || open[axis];
                }
                if (!any_open && inflated > 0.0f) {
                    if (!meeting_real) {
                        meeting_real.emplace(real, cell_units);
                    }
                    if (!meeting_real->meets(real.center, cell)) {
                        continue;
                    }
                }

                float32 least      = std::numeric_limits<float32>::max();
                std::size_t chosen = 3;
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    if (any_open && !open[axis]) {
                        continue;
                    }
                    const float32 sign  = sign_of(at(apart, axis));
                    const float32 face  = at(shape.center, axis) + sign * cell_units * 0.5f;
                    const float32 depth = sign > 0.0f ?
                        face - (at(box.center, axis) - at(extent, axis)) :
                        (at(box.center, axis) + at(extent, axis)) - face;
                    if (depth > 0.0f && depth < least) {
                        least  = depth;
                        chosen = axis;
                    }
                }
                if (chosen == 3) {
                    continue;
                }
                const int32 sign   = at(apart, chosen) >= 0.0f ? 1 : -1;
                const int32 layer  = chosen == 0 ? x : chosen == 1 ? y : z;
                const auto group   = std::ranges::find_if(groups_, [&](const face_group& one) {
                    return one.axis == chosen && one.sign == sign && one.layer == layer;
                });
                uint32 group_index = static_cast<uint32>(group - groups_.begin());
                if (group == groups_.end()) {
                    groups_.push_back({
                        .axis  = static_cast<uint32>(chosen),
                        .sign  = sign,
                        .layer = layer,
                        .face  = at(shape.center, chosen) +
                            static_cast<float32>(sign) * cell_units * 0.5f,
                        .least_depth = least,
                    });
                    group_index = static_cast<uint32>(groups_.size() - 1);
                } else {
                    group->least_depth = std::min(group->least_depth, least);
                }
                touched_.emplace_back(group_index, cell);
            }
        }
    }

    for (uint32 group_index = 0; group_index < groups_.size(); ++group_index) {
        const face_group& group = groups_[group_index];
        const vec3f normal      = unit_axis(group.axis, static_cast<float32>(group.sign));

        std::size_t flat     = 0;
        float32 most_against = -1.0f;
        for (std::size_t index = 0; index < 3; ++index) {
            const float32 against = std::abs(math::dot(box.axes[index], normal));
            if (against > most_against) {
                most_against = against;
                flat         = index;
            }
        }
        const polygon face = face_of(box, flat, -sign_of(math::dot(box.axes[flat], normal)));

        gathered_.clear();
        for (const auto& [owner, cell] : touched_) {
            if (owner != group_index) {
                continue;
            }
            polygon inside = face;
            for (std::size_t offset = 1; offset < 3; ++offset) {
                const std::size_t side = (group.axis + offset) % 3;
                const float32 low =
                    static_cast<float32>(
                        side == 0     ? cell.x :
                            side == 1 ? cell.y :
                                        cell.z
                    ) *
                    cell_units;
                inside = clipped(inside, unit_axis(side, 1.0f), low + cell_units);
                inside = clipped(inside, unit_axis(side, -1.0f), -low);
            }
            for (std::size_t index = 0; index < inside.count; ++index) {
                const vec3f& point  = inside.points[index];
                const float32 depth = group.sign > 0 ?
                    group.face - at(point, group.axis) :
                    at(point, group.axis) - group.face;
                if (depth <= 0.0f) {
                    continue;
                }
                const bool repeated =
                    std::ranges::any_of(gathered_, [&](const contact_point& kept) {
                        return math::distance_squared(kept.position, point) <
                            merge_distance * merge_distance;
                    });
                if (!repeated) {
                    gathered_.push_back(
                        {.position = point, .depth = depth, .key = point_key(box, point)}
                    );
                }
            }
        }
        if (gathered_.empty()) {
            vec3f deepest = box.center;
            for (std::size_t index = 0; index < 3; ++index) {
                deepest = deepest -
                    box.axes[index] *
                        (half_of(box, index) * sign_of(math::dot(box.axes[index], normal)));
            }
            gathered_.push_back(
                {.position = deepest, .depth = group.least_depth, .key = point_key(box, deepest)}
            );
        }

        contact_manifold made;
        made.normal = normal;
        made.key    = (group.axis * 2U + (group.sign > 0 ? 1U : 0U)) ^
            (static_cast<uint32>(group.layer) * 2654435761U);
        reduced(gathered_, normal, made);
        out.push_back(made);
    }
}

}  // namespace vw::physics
