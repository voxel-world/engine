module vw.physics;

import std;
import vw.core;

namespace vw::physics {
namespace {

auto component(const vec3f& v, std::size_t index) -> float32 {
    return index == 0 ? v.x : index == 1 ? v.y : v.z;
}

}  // namespace

auto upright_box(
    const vec3f& low, const vec3f& high
) -> oriented_box {
    return {.center = (low + high) * 0.5f, .half = (high - low) * 0.5f};
}

auto axes_of(
    const quat& orientation
) -> std::array<vec3f, 3> {
    const mat4f turn = math::rotation_matrix(orientation);
    return {
        vec3f{turn[0, 0], turn[1, 0], turn[2, 0]},
        vec3f{turn[0, 1], turn[1, 1], turn[2, 1]},
        vec3f{turn[0, 2], turn[1, 2], turn[2, 2]},
    };
}

// см. docs/physics-plan.md#4-вращение
auto orientation_of(
    const std::array<vec3f, 3>& axes
) -> quat {
    const float32 m00 = axes[0].x;
    const float32 m11 = axes[1].y;
    const float32 m22 = axes[2].z;
    const float32 m01 = axes[1].x;
    const float32 m10 = axes[0].y;
    const float32 m02 = axes[2].x;
    const float32 m20 = axes[0].z;
    const float32 m12 = axes[2].y;
    const float32 m21 = axes[1].z;
    const float32 trace = m00 + m11 + m22;
    quat made;
    if (trace > 0.0f) {
        const float32 s = std::sqrt(trace + 1.0f) * 2.0f;
        made            = {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s};
    } else if (m00 > m11 && m00 > m22) {
        const float32 s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        made            = {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
    } else if (m11 > m22) {
        const float32 s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        made            = {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
    } else {
        const float32 s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        made            = {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
    }
    return math::normalize(made);
}

auto turned_by(
    const std::array<vec3f, 3>& axes, const vec3f& spin, float32 seconds
) -> std::array<vec3f, 3> {
    const float32 rate = math::length(spin);
    if (rate * seconds <= 1.0e-7f) {
        return axes;
    }
    const vec3f around  = spin / rate;
    const float32 angle = rate * seconds;
    const float32 c     = std::cos(angle);
    const float32 s     = std::sin(angle);
    const auto rotate   = [&](const vec3f& v) {
        return v * c + math::cross(around, v) * s + around * (math::dot(around, v) * (1.0f - c));
    };
    const vec3f first  = math::normalize(rotate(axes[0]));
    vec3f second       = rotate(axes[1]);
    second             = math::normalize(second - first * math::dot(second, first));
    return {first, second, math::cross(first, second)};
}

// см. docs/physics-plan.md#6-ведомые-тела
auto spin_between(
    const std::array<vec3f, 3>& before, const std::array<vec3f, 3>& after, float32 seconds
) -> vec3f {
    if (seconds <= 0.0f) {
        return {0.0f, 0.0f, 0.0f};
    }
    std::array<std::array<float32, 3>, 3> turn{};
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            float32 sum = 0.0f;
            for (std::size_t k = 0; k < 3; ++k) {
                sum += component(after[k], row) * component(before[k], column);
            }
            turn[row][column] = sum;
        }
    }
    const float32 trace = turn[0][0] + turn[1][1] + turn[2][2];
    const float32 angle = std::acos(std::clamp((trace - 1.0f) * 0.5f, -1.0f, 1.0f));
    if (angle < 1.0e-5f) {
        return {0.0f, 0.0f, 0.0f};
    }
    const vec3f around{turn[2][1] - turn[1][2], turn[0][2] - turn[2][0], turn[1][0] - turn[0][1]};
    const float32 length = math::length(around);
    if (length < 1.0e-6f) {
        return {0.0f, 0.0f, 0.0f};
    }
    return around * (angle / (length * seconds));
}

auto bounds_of(
    const oriented_box& box
) -> spatial::aabb {
    vec3f reach{0.0f, 0.0f, 0.0f};
    for (std::size_t index = 0; index < 3; ++index) {
        const vec3f along = box.axes[index] * component(box.half, index);
        reach             = reach + vec3f{std::abs(along.x), std::abs(along.y), std::abs(along.z)};
    }
    return {.min = box.center - reach, .max = box.center + reach};
}

auto grown(
    const oriented_box& box, float32 margin
) -> oriented_box {
    oriented_box wider = box;
    wider.half         = box.half + vec3f{margin, margin, margin};
    return wider;
}

// см. docs/physics-plan.md#касания-из-прошлого-шага
auto drift_between(
    const oriented_box& from, const oriented_box& to
) -> float32 {
    return math::length(to.center - from.center) + to.half.x * math::length(to.axes[0] - from.axes[0]) +
        to.half.y * math::length(to.axes[1] - from.axes[1]) + to.half.z * math::length(to.axes[2] - from.axes[2]);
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

auto corners_of(
    const oriented_box& box
) -> std::array<vec3f, 8> {
    std::array<vec3f, 8> corners{};
    for (std::size_t index = 0; index < corners.size(); ++index) {
        const float32 x = (index & 1U) != 0 ? box.half.x : -box.half.x;
        const float32 y = (index & 2U) != 0 ? box.half.y : -box.half.y;
        const float32 z = (index & 4U) != 0 ? box.half.z : -box.half.z;
        corners[index]  = box.center + box.axes[0] * x + box.axes[1] * y + box.axes[2] * z;
    }
    return corners;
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

// см. docs/physics-plan.md#коробка-против-клеток
cell_overlap::cell_overlap(
    const oriented_box& box, float32 cell_units
)
    : axes_{box.axes}, units_{cell_units} {
    constexpr float32 slack = 1.0e-4f;
    constexpr std::array<vec3f, 3> upright{vec3f{1.0f, 0.0f, 0.0f}, vec3f{0.0f, 1.0f, 0.0f}, vec3f{0.0f, 0.0f, 1.0f}};

    std::array<std::array<float32, 3>, 3> spread{};
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            turn_[i][j]  = math::dot(box.axes[i], upright[j]);
            spread[i][j] = std::abs(turn_[i][j]) + slack;
        }
    }
    const std::array<float32, 3> ha{box.half.x, box.half.y, box.half.z};
    const float32 side = cell_units * 0.5f;
    const std::array<float32, 3> hb{side, side, side};

    for (std::size_t i = 0; i < 3; ++i) {
        reach_[i] = ha[i] + hb[0] * spread[i][0] + hb[1] * spread[i][1] + hb[2] * spread[i][2];
    }
    for (std::size_t j = 0; j < 3; ++j) {
        reach_[3 + j] = ha[0] * spread[0][j] + ha[1] * spread[1][j] + ha[2] * spread[2][j] + hb[j];
    }
    for (std::size_t i = 0; i < 3; ++i) {
        const std::size_t i1 = (i + 1) % 3;
        const std::size_t i2 = (i + 2) % 3;
        for (std::size_t j = 0; j < 3; ++j) {
            const std::size_t j1 = (j + 1) % 3;
            const std::size_t j2 = (j + 2) % 3;
            reach_[6 + i * 3 + j] =
                ha[i1] * spread[i2][j] + ha[i2] * spread[i1][j] + hb[j1] * spread[i][j2] + hb[j2] * spread[i][j1];
        }
    }
}

auto cell_overlap::meets(
    const vec3f& center, const vec3i& cell
) const -> bool {
    const vec3f low{
        static_cast<float32>(cell.x) * units_, static_cast<float32>(cell.y) * units_,
        static_cast<float32>(cell.z) * units_
    };
    const vec3f high  = low + vec3f{units_, units_, units_};
    const vec3f apart = (low + high) * 0.5f - center;
    const std::array<float32, 3> gap{
        math::dot(apart, axes_[0]), math::dot(apart, axes_[1]), math::dot(apart, axes_[2])
    };
    for (std::size_t i = 0; i < 3; ++i) {
        if (std::abs(gap[i]) > reach_[i]) {
            return false;
        }
    }
    for (std::size_t j = 0; j < 3; ++j) {
        const float32 along = gap[0] * turn_[0][j] + gap[1] * turn_[1][j] + gap[2] * turn_[2][j];
        if (std::abs(along) > reach_[3 + j]) {
            return false;
        }
    }
    for (std::size_t i = 0; i < 3; ++i) {
        const std::size_t i1 = (i + 1) % 3;
        const std::size_t i2 = (i + 2) % 3;
        for (std::size_t j = 0; j < 3; ++j) {
            const float32 along = gap[i2] * turn_[i1][j] - gap[i1] * turn_[i2][j];
            if (std::abs(along) > reach_[6 + i * 3 + j]) {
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


auto box_crossed(
    const oriented_box& box, const vec3f& from, const vec3f& to
) -> std::optional<box_crossing> {
    const vec3f path  = to - from;
    const vec3f apart = from - box.center;

    float32 enters = 0.0f;
    float32 leaves = 1.0f;
    vec3f normal{0.0f, 0.0f, 0.0f};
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
        const float32 near = (-reach - start) / step;
        const float32 far  = (reach - start) / step;
        const float32 in   = std::min(near, far);
        if (in > enters) {
            enters = in;
            normal = box.axes[index] * (step > 0.0f ? -1.0f : 1.0f);
        }
        leaves = std::min(leaves, std::max(near, far));
        if (enters > leaves) {
            return std::nullopt;
        }
    }
    return box_crossing{.share = enters, .normal = normal};
}

// см. docs/physics-plan.md#1-запросы
auto box_parted(
    const oriented_box& a, const oriented_box& b
) -> std::optional<box_parting> {
    std::array<vec3f, 15> axes{};
    std::size_t count = 0;
    for (std::size_t index = 0; index < 3; ++index) {
        axes[count++] = a.axes[index];
        axes[count++] = b.axes[index];
    }
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            const vec3f across   = math::cross(a.axes[i], b.axes[j]);
            const float32 length = math::length(across);
            if (length > 1.0e-4f) {
                axes[count++] = across / length;
            }
        }
    }

    const vec3f apart = b.center - a.center;
    const auto reach  = [](const oriented_box& box, const vec3f& axis) {
        return std::abs(math::dot(box.axes[0], axis)) * box.half.x + std::abs(math::dot(box.axes[1], axis)) * box.half.y +
            std::abs(math::dot(box.axes[2], axis)) * box.half.z;
    };
    box_parting least{.depth = std::numeric_limits<float32>::max(), .normal = {0.0f, 1.0f, 0.0f}};
    for (std::size_t index = 0; index < count; ++index) {
        const vec3f& axis   = axes[index];
        const float32 along = math::dot(apart, axis);
        const float32 depth = reach(a, axis) + reach(b, axis) - std::abs(along);
        if (depth < 0.0f) {
            return std::nullopt;
        }
        if (depth < least.depth - 1.0e-5f) {
            least = {.depth = depth, .normal = along > 0.0f ? axis * -1.0f : axis};
        }
    }
    return least;
}

}  // namespace vw::physics
