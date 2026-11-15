module;

#if defined(__AVX2__)
#include <immintrin.h>
#endif

module vw.world;

import std;
import vw.core;

namespace vw::physics {
namespace {

constexpr uint32 point_sweeps = 2;

#if defined(__AVX2__)

struct wide final {
    __m256 v;
};

using wide_mask = __m256;

auto load(
    const std::array<float32, 8>& from
) -> wide {
    return {_mm256_load_ps(from.data())};
}

auto store(
    std::array<float32, 8>& into, wide value
) -> void {
    _mm256_store_ps(into.data(), value.v);
}

auto splat(
    float32 value
) -> wide {
    return {_mm256_set1_ps(value)};
}

auto operator+(
    wide a, wide b
) -> wide {
    return {_mm256_add_ps(a.v, b.v)};
}

auto operator-(
    wide a, wide b
) -> wide {
    return {_mm256_sub_ps(a.v, b.v)};
}

auto operator*(
    wide a, wide b
) -> wide {
    return {_mm256_mul_ps(a.v, b.v)};
}

auto least(
    wide a, wide b
) -> wide {
    return {_mm256_min_ps(a.v, b.v)};
}

auto most(
    wide a, wide b
) -> wide {
    return {_mm256_max_ps(a.v, b.v)};
}

auto above(
    wide a, wide b
) -> wide_mask {
    return _mm256_cmp_ps(a.v, b.v, _CMP_GT_OQ);
}

auto either(
    wide_mask a, wide_mask b
) -> wide_mask {
    return _mm256_or_ps(a, b);
}

auto pick(
    wide_mask where, wide when_set, wide otherwise
) -> wide {
    return {_mm256_blendv_ps(otherwise.v, when_set.v, where)};
}

auto transpose(
    std::array<wide, 8>& rows
) -> void {
    const __m256 t0 = _mm256_unpacklo_ps(rows[0].v, rows[1].v);
    const __m256 t1 = _mm256_unpackhi_ps(rows[0].v, rows[1].v);
    const __m256 t2 = _mm256_unpacklo_ps(rows[2].v, rows[3].v);
    const __m256 t3 = _mm256_unpackhi_ps(rows[2].v, rows[3].v);
    const __m256 t4 = _mm256_unpacklo_ps(rows[4].v, rows[5].v);
    const __m256 t5 = _mm256_unpackhi_ps(rows[4].v, rows[5].v);
    const __m256 t6 = _mm256_unpacklo_ps(rows[6].v, rows[7].v);
    const __m256 t7 = _mm256_unpackhi_ps(rows[6].v, rows[7].v);
    const __m256 s0 = _mm256_shuffle_ps(t0, t2, _MM_SHUFFLE(1, 0, 1, 0));
    const __m256 s1 = _mm256_shuffle_ps(t0, t2, _MM_SHUFFLE(3, 2, 3, 2));
    const __m256 s2 = _mm256_shuffle_ps(t1, t3, _MM_SHUFFLE(1, 0, 1, 0));
    const __m256 s3 = _mm256_shuffle_ps(t1, t3, _MM_SHUFFLE(3, 2, 3, 2));
    const __m256 s4 = _mm256_shuffle_ps(t4, t6, _MM_SHUFFLE(1, 0, 1, 0));
    const __m256 s5 = _mm256_shuffle_ps(t4, t6, _MM_SHUFFLE(3, 2, 3, 2));
    const __m256 s6 = _mm256_shuffle_ps(t5, t7, _MM_SHUFFLE(1, 0, 1, 0));
    const __m256 s7 = _mm256_shuffle_ps(t5, t7, _MM_SHUFFLE(3, 2, 3, 2));
    rows[0].v       = _mm256_permute2f128_ps(s0, s4, 0x20);
    rows[1].v       = _mm256_permute2f128_ps(s1, s5, 0x20);
    rows[2].v       = _mm256_permute2f128_ps(s2, s6, 0x20);
    rows[3].v       = _mm256_permute2f128_ps(s3, s7, 0x20);
    rows[4].v       = _mm256_permute2f128_ps(s0, s4, 0x31);
    rows[5].v       = _mm256_permute2f128_ps(s1, s5, 0x31);
    rows[6].v       = _mm256_permute2f128_ps(s2, s6, 0x31);
    rows[7].v       = _mm256_permute2f128_ps(s3, s7, 0x31);
}

#else

struct wide final {
    std::array<float32, 8> v;
};

using wide_mask = std::array<bool, 8>;

template <typename Each>
auto lanewise(
    Each&& each
) -> wide {
    wide made{};
    for (std::size_t lane = 0; lane < 8; ++lane) {
        made.v[lane] = each(lane);
    }
    return made;
}

auto load(
    const std::array<float32, 8>& from
) -> wide {
    return {from};
}

auto store(
    std::array<float32, 8>& into, wide value
) -> void {
    into = value.v;
}

auto splat(
    float32 value
) -> wide {
    return lanewise([&](std::size_t) { return value; });
}

auto operator+(
    wide a, wide b
) -> wide {
    return lanewise([&](std::size_t lane) { return a.v[lane] + b.v[lane]; });
}

auto operator-(
    wide a, wide b
) -> wide {
    return lanewise([&](std::size_t lane) { return a.v[lane] - b.v[lane]; });
}

auto operator*(
    wide a, wide b
) -> wide {
    return lanewise([&](std::size_t lane) { return a.v[lane] * b.v[lane]; });
}

auto least(
    wide a, wide b
) -> wide {
    return lanewise([&](std::size_t lane) {
        return b.v[lane] < a.v[lane] ? b.v[lane] : a.v[lane];
    });
}

auto most(
    wide a, wide b
) -> wide {
    return lanewise([&](std::size_t lane) {
        return b.v[lane] > a.v[lane] ? b.v[lane] : a.v[lane];
    });
}

auto above(
    wide a, wide b
) -> wide_mask {
    wide_mask made{};
    for (std::size_t lane = 0; lane < 8; ++lane) {
        made[lane] = a.v[lane] > b.v[lane];
    }
    return made;
}

auto either(
    wide_mask a, wide_mask b
) -> wide_mask {
    wide_mask made{};
    for (std::size_t lane = 0; lane < 8; ++lane) {
        made[lane] = a[lane] || b[lane];
    }
    return made;
}

auto pick(
    wide_mask where, wide when_set, wide otherwise
) -> wide {
    return lanewise([&](std::size_t lane) {
        return where[lane] ? when_set.v[lane] : otherwise.v[lane];
    });
}

auto transpose(
    std::array<wide, 8>& rows
) -> void {
    for (std::size_t row = 0; row < 8; ++row) {
        for (std::size_t column = row + 1; column < 8; ++column) {
            std::swap(rows[row].v[column], rows[column].v[row]);
        }
    }
}

#endif

struct wide_vector final {
    wide x;
    wide y;
    wide z;
};

auto operator+(
    const wide_vector& a, const wide_vector& b
) -> wide_vector {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

auto operator-(
    const wide_vector& a, const wide_vector& b
) -> wide_vector {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

auto operator*(
    const wide_vector& a, wide scale
) -> wide_vector {
    return {a.x * scale, a.y * scale, a.z * scale};
}

auto dot(
    const wide_vector& a, const wide_vector& b
) -> wide {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

struct wide_body final {
    wide_vector velocity;
    wide_vector spin;
};

template <typename Lanes>
auto load_vector(
    const Lanes& from
) -> wide_vector {
    return {load(from.x.at), load(from.y.at), load(from.z.at)};
}

template <typename Row>
auto gather(
    const std::vector<Row>& bodies, const std::array<uint32, 8>& index
) -> std::array<wide, 8> {
    std::array<wide, 8> rows{};
    for (std::size_t lane = 0; lane < 8; ++lane) {
        rows[lane] = load(bodies[index[lane]].at);
    }
    transpose(rows);
    return rows;
}

template <typename Row>
auto scatter(
    std::vector<Row>& bodies, const std::array<uint32, 8>& index, std::array<wide, 8> rows
) -> void {
    transpose(rows);
    for (std::size_t lane = 0; lane < 8; ++lane) {
        store(bodies[index[lane]].at, rows[lane]);
    }
}

auto body_of(
    const std::array<wide, 8>& rows
) -> wide_body {
    return {{rows[0], rows[1], rows[2]}, {rows[3], rows[4], rows[5]}};
}

auto rows_from(
    const wide_body& body, const std::array<wide, 8>& kept
) -> std::array<wide, 8> {
    return {
        body.velocity.x,
        body.velocity.y,
        body.velocity.z,
        body.spin.x,
        body.spin.y,
        body.spin.z,
        kept[6],
        kept[7]
    };
}

auto set_lane(
    auto& lanes, std::size_t lane, float32 value
) -> void {
    lanes.at[lane] = value;
}

auto set_lane_vector(
    auto& vector, std::size_t lane, const vec3f& value
) -> void {
    vector.x.at[lane] = value.x;
    vector.y.at[lane] = value.y;
    vector.z.at[lane] = value.z;
}

}  // namespace

auto solver::bundle_pairs_(
    std::size_t body_count
) -> void {
    const auto pairs                = static_cast<uint32>(pair_starts_.size());
    const auto dummy                = static_cast<uint32>(body_count);
    constexpr auto groups_per_color = static_cast<uint32>(most_contact_points);
    const auto group_of             = [&](uint32 pair, uint32 color) {
        const uint32 last =
            pair + 1 < pairs ? pair_starts_[pair + 1] : static_cast<uint32>(rows_.size());
        const uint32 points = last - pair_starts_[pair];
        return (color * groups_per_color) + (color < most_colors ? groups_per_color - points : 0U);
    };
    body_colors_.assign(body_count, 0);
    pair_groups_.resize(pairs);
    group_counts_.assign(((most_colors + 1) * groups_per_color) + 1, 0);
    for (uint32 pair = 0; pair < pairs; ++pair) {
        const contact_row& head = rows_[pair_starts_[pair]];
        const bool shared       = head.b != body_id::no_index;
        const uint32 taken      = body_colors_[head.a] | (shared ? body_colors_[head.b] : 0U);
        const auto color = std::min(static_cast<uint32>(std::countr_one(taken)), most_colors);
        if (color < most_colors) {
            body_colors_[head.a] |= 1U << color;
            if (shared) {
                body_colors_[head.b] |= 1U << color;
            }
        }
        pair_groups_[pair] = group_of(pair, color);
        ++group_counts_[pair_groups_[pair] + 1];
    }
    std::size_t bundle_count = 0;
    for (uint32 color = 0; color <= most_colors; ++color) {
        const uint32 width = color < most_colors ? static_cast<uint32>(lane_count) : 1U;
        uint32 count       = 0;
        for (uint32 group = 0; group < groups_per_color; ++group) {
            count += group_counts_[(color * groups_per_color) + group + 1];
        }
        bundle_count += (count + width - 1) / width;
    }
    for (std::size_t group = 1; group < group_counts_.size(); ++group) {
        group_counts_[group] += group_counts_[group - 1];
    }
    pair_order_.resize(pairs);
    for (uint32 pair = 0; pair < pairs; ++pair) {
        pair_order_[group_counts_[pair_groups_[pair]]++] = pair;
    }
    bundles_.assign(bundle_count, contact_bundle{});

    std::size_t bundle = 0;
    uint32 begin       = 0;
    for (uint32 color = 0; color <= most_colors; ++color) {
        const uint32 width = color < most_colors ? static_cast<uint32>(lane_count) : 1U;
        const uint32 end   = group_counts_[((color + 1) * groups_per_color) - 1];
        for (uint32 at = begin; at < end; at += width) {
            contact_bundle& filling = bundles_[bundle++];
            filling.a.fill(dummy);
            filling.b.fill(dummy);
            for (uint32 lane = 0; lane < width && at + lane < end; ++lane) {
                fill_lane_(filling, lane, pair_order_[at + lane]);
            }
        }
        begin = end;
    }
}

auto solver::fill_lane_(
    contact_bundle& bundle, std::size_t lane, uint32 pair
) -> void {
    const uint32 first = pair_starts_[pair];
    const uint32 last =
        pair + 1 < pair_starts_.size() ? pair_starts_[pair + 1] : static_cast<uint32>(rows_.size());
    const contact_row& head = rows_[first];
    const bool shared       = head.b != body_id::no_index;
    bundle.a[lane]          = head.a;
    if (shared) {
        bundle.b[lane] = head.b;
    }
    bundle.first_row[lane] = first;
    bundle.row_count[lane] = last - first;
    bundle.point_count     = std::max(bundle.point_count, last - first);
    const std::array<vec3f, 3> directions{head.normal, head.first_tangent, head.second_tangent};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        set_lane_vector(bundle.directions[axis], lane, directions[axis]);
    }
    set_lane(bundle.inverse_a, lane, head.inverse_a);
    set_lane(bundle.inverse_b, lane, shared ? head.inverse_b : 0.0f);
    set_lane(bundle.friction, lane, head.friction);
    set_lane(bundle.rigid, lane, head.driven ? 1.0f : 0.0f);
    for (uint32 index = first; index < last; ++index) {
        const contact_row& row = rows_[index];
        bundle_point& point    = bundle.points[index - first];
        const std::array<float32, 3> masses{row.normal_mass, row.first_mass, row.second_mass};
        const std::array<float32, 3> impulses{row.pushed, row.first_rubbed, row.second_rubbed};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            bundle_axis& along     = point.along[axis];
            const row_lever& lever = row.levers[axis];
            set_lane_vector(along.lever_a, lane, lever.lever_a);
            set_lane_vector(along.turn_a, lane, lever.turn_a);
            if (shared) {
                set_lane_vector(along.lever_b, lane, lever.lever_b);
                set_lane_vector(along.turn_b, lane, lever.turn_b);
            }
            set_lane(along.mass, lane, masses[axis]);
            set_lane(along.carried, lane, math::dot(row.carried_velocity, directions[axis]));
            set_lane(along.impulse, lane, impulses[axis]);
        }
        set_lane(point.depth, lane, row.depth);
    }
}

auto solver::substep_(
    float32 delta_seconds, uint32 index, const vec3f& gravity
) -> void {
    const vec3f fall = gravity * delta_seconds;
    for (const uint32 body : awake_) {
        if (held_[body] == 0) {
            std::array<float32, 8>& motion = motions_[body].at;
            motion[0] += fall.x;
            motion[1] += fall.y;
            motion[2] += fall.z;
        }
    }
    warm_start_();
    solve_bundles_(delta_seconds, delta_seconds * static_cast<float32>(index), true);
    for (const uint32 body : awake_) {
        if (held_[body] == 0) {
            const std::array<float32, 8>& motion = motions_[body].at;
            std::array<float32, 8>& shift        = shifts_[body].at;
            for (std::size_t at = 0; at < 6; ++at) {
                shift[at] += motion[at] * delta_seconds;
            }
        }
    }
    solve_bundles_(delta_seconds, delta_seconds * static_cast<float32>(index + 1), false);
}

auto solver::warm_start_() -> void {
    auto& motions = motions_;
    for (const contact_bundle& bundle : bundles_) {
        std::array<wide, 8> a_rows = gather(motions, bundle.a);
        std::array<wide, 8> b_rows = gather(motions, bundle.b);
        wide_body a                = body_of(a_rows);
        wide_body b                = body_of(b_rows);
        const wide inverse_a       = load(bundle.inverse_a.at);
        const wide inverse_b       = load(bundle.inverse_b.at);
        for (uint32 index = 0; index < bundle.point_count; ++index) {
            const bundle_point& point = bundle.points[index];
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const bundle_axis& along    = point.along[axis];
                const wide_vector direction = load_vector(bundle.directions[axis]);
                const wide impulse          = load(along.impulse.at);
                a.velocity                  = a.velocity + direction * (impulse * inverse_a);
                a.spin                      = a.spin + load_vector(along.turn_a) * impulse;
                b.velocity                  = b.velocity - direction * (impulse * inverse_b);
                b.spin                      = b.spin - load_vector(along.turn_b) * impulse;
            }
        }
        scatter(motions, bundle.a, rows_from(a, a_rows));
        scatter(motions, bundle.b, rows_from(b, b_rows));
    }
}

auto solver::solve_bundles_(
    float32 substep_seconds, float32 elapsed, bool push_apart
) -> void {
    constexpr float32 tau = 6.283185307f;
    const float32 omega   = tau * std::min(tuning_.contact_hertz, 0.25f / substep_seconds);
    const float32 first   = (2.0f * tuning_.contact_damping) + (substep_seconds * omega);
    const float32 second  = substep_seconds * omega * first;
    const float32 third   = 1.0f / (1.0f + second);
    const wide bias_rate  = splat(omega / first);
    const wide mass_scale = splat(push_apart ? second * third : 1.0f);
    const wide keep_scale = splat(push_apart ? third : 0.0f);
    const wide per_second = splat(1.0f / substep_seconds);
    const wide allowed    = splat(tuning_.allowed_depth);
    const wide fastest    = splat(push_apart ? tuning_.most_correction_speed : 0.0f);
    const wide passed     = splat(elapsed);
    const wide zero       = splat(0.0f);
    const wide one        = splat(1.0f);

    auto& motions      = motions_;
    const auto& shifts = shifts_;
    for (contact_bundle& bundle : bundles_) {
        std::array<wide, 8> a_rows = gather(motions, bundle.a);
        std::array<wide, 8> b_rows = gather(motions, bundle.b);
        const wide_body a_moved    = body_of(gather(shifts, bundle.a));
        const wide_body b_moved    = body_of(gather(shifts, bundle.b));
        wide_body a                = body_of(a_rows);
        wide_body b                = body_of(b_rows);
        const wide inverse_a       = load(bundle.inverse_a.at);
        const wide inverse_b       = load(bundle.inverse_b.at);
        const wide friction        = load(bundle.friction.at);
        const wide pliant          = one - load(bundle.rigid.at);
        const wide_vector normal   = load_vector(bundle.directions[0]);
        const wide_vector drift    = a_moved.velocity - b_moved.velocity;
        const wide normal_drift    = dot(normal, drift);
        const auto push = [&](const wide_vector& direction, const bundle_axis& along, wide amount) {
            a.velocity = a.velocity + direction * (amount * inverse_a);
            a.spin     = a.spin + load_vector(along.turn_a) * amount;
            b.velocity = b.velocity - direction * (amount * inverse_b);
            b.spin     = b.spin - load_vector(along.turn_b) * amount;
        };
        const auto closing = [&](const wide_vector& direction, const bundle_axis& along) {
            return dot(direction, a.velocity - b.velocity) +
                dot(a.spin, load_vector(along.lever_a)) - dot(b.spin, load_vector(along.lever_b)) -
                load(along.carried.at);
        };
        for (uint32 sweep = 0; sweep < point_sweeps * bundle.point_count; ++sweep) {
            const uint32 index    = sweep % bundle.point_count;
            bundle_point& point   = bundle.points[index];
            bundle_axis& pressing = point.along[0];
            const wide carried    = load(pressing.carried.at);
            const wide gap = normal_drift + dot(a_moved.spin, load_vector(pressing.lever_a)) -
                dot(b_moved.spin, load_vector(pressing.lever_b)) - (carried * passed) -
                load(point.depth.at);
            const wide_mask apart = above(gap, zero);
            const wide sunk       = most(zero - gap - allowed, zero);
            const wide wanted =
                pick(apart, zero - (gap * per_second), least(sunk * bias_rate, fastest) * pliant);
            const wide_mask firm = either(apart, above(one, pliant));
            const wide scale     = pick(firm, one, mass_scale);
            const wide keep      = pick(firm, zero, keep_scale);
            const wide pushed    = load(pressing.impulse.at);
            const wide change =
                (load(pressing.mass.at) * scale * (wanted - closing(normal, pressing))) -
                (keep * pushed);
            const wide total = most(pushed + change, zero);
            store(pressing.impulse.at, total);
            push(normal, pressing, total - pushed);

            const wide limit = friction * total;
            for (std::size_t axis = 1; axis < 3; ++axis) {
                bundle_axis& rubbing        = point.along[axis];
                const wide_vector direction = load_vector(bundle.directions[axis]);
                const wide rubbed           = load(rubbing.impulse.at);
                const wide next             = most(
                    least(rubbed - (load(rubbing.mass.at) * closing(direction, rubbing)), limit),
                    zero - limit
                );
                store(rubbing.impulse.at, next);
                push(direction, rubbing, next - rubbed);
            }
        }
        scatter(motions, bundle.a, rows_from(a, a_rows));
        scatter(motions, bundle.b, rows_from(b, b_rows));
    }
}

auto solver::keep_impulses_() -> void {
    for (const contact_bundle& bundle : bundles_) {
        for (std::size_t lane = 0; lane < lane_count; ++lane) {
            for (uint32 index = 0; index < bundle.row_count[lane]; ++index) {
                contact_row& row          = rows_[bundle.first_row[lane] + index];
                const bundle_point& point = bundle.points[index];
                row.pushed                = point.along[0].impulse.at[lane];
                row.first_rubbed          = point.along[1].impulse.at[lane];
                row.second_rubbed         = point.along[2].impulse.at[lane];
            }
        }
    }
}

}  // namespace vw::physics
