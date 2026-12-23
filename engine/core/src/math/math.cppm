export module vw.core:math;

import std;

import :types;
import :vector;
import :matrix;
import :transform;
import :color.color;

export namespace vw::math {

enum class error_type {
    zero_determinant,
};

enum class interpolation_type : uint8 {
    linear,
    step,
    ease_in,
    ease_out,
    ease_in_out,
    cubic_bezier
};

constexpr float pi         = 3.14159265359f;
constexpr float deg_to_rad = pi / 180.0f;
constexpr float rad_to_deg = 180.0f / pi;

constexpr float epsilon = std::numeric_limits<float>::epsilon();

constexpr auto radians(float degrees) -> float;
constexpr auto degrees(float radians) -> float;

template <typename T>
constexpr auto clamp(T value, T min_val, T max_val) -> T;

template <typename T>
constexpr auto sign(T value) -> T;

inline auto length(
    const vec2f& v
) -> float {
    return std::sqrt((v.x * v.x) + (v.y * v.y));
}

inline auto length_squared(
    const vec2f& v
) -> float {
    return (v.x * v.x) + (v.y * v.y);
}

inline auto normalize(
    const vec2f& v
) -> vec2f {
    float len = length(v);
    if (len > 0.0f) {
        return {v.x / len, v.y / len};
    }
    return v;
}

inline auto dot(
    const vec2f& a, const vec2f& b
) -> float {
    return (a.x * b.x) + (a.y * b.y);
}

inline auto cross(
    const vec2f& a, const vec2f& b
) -> float {
    return (a.x * b.y) - (a.y * b.x);
}

inline auto lerp(
    const vec2f& a, const vec2f& b, float t
) -> vec2f {
    return {a.x + (t * (b.x - a.x)), a.y + (t * (b.y - a.y))};
}

inline auto min(
    const vec2f& a, const vec2f& b
) -> vec2f {
    return {std::min(a.x, b.x), std::min(a.y, b.y)};
}

inline auto max(
    const vec2f& a, const vec2f& b
) -> vec2f {
    return {std::max(a.x, b.x), std::max(a.y, b.y)};
}

inline auto abs(
    const vec2f& v
) -> vec2f {
    return {std::abs(v.x), std::abs(v.y)};
}

inline auto floor(
    const vec2f& v
) -> vec2f {
    return {std::floor(v.x), std::floor(v.y)};
}

inline auto ceil(
    const vec2f& v
) -> vec2f {
    return {std::ceil(v.x), std::ceil(v.y)};
}

inline auto round(
    const vec2f& v
) -> vec2f {
    return {std::round(v.x), std::round(v.y)};
}

inline auto fract(
    const vec2f& v
) -> vec2f {
    return {v.x - std::floor(v.x), v.y - std::floor(v.y)};
}

inline auto sign(
    const vec2f& v
) -> vec2f {
    return {
        (v.x > 0.0f) ? 1.0f : ((v.x < 0.0f) ? -1.0f : 0.0f),
        (v.y > 0.0f) ? 1.0f : ((v.y < 0.0f) ? -1.0f : 0.0f)
    };
}

inline auto clamp(
    const vec2f& v, const vec2f& min_v, const vec2f& max_v
) -> vec2f {
    return {clamp(v.x, min_v.x, max_v.x), clamp(v.y, min_v.y, max_v.y)};
}

inline auto length(
    const vec3f& v
) -> float {
    return std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z));
}

inline auto length_squared(
    const vec3f& v
) -> float {
    return (v.x * v.x) + (v.y * v.y) + (v.z * v.z);
}

inline auto normalize(
    const vec3f& v
) -> vec3f {
    float len = length(v);
    if (len > 0.0f) {
        return {v.x / len, v.y / len, v.z / len};
    }
    return v;
}

inline auto cross(
    const vec3f& a, const vec3f& b
) -> vec3f {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

inline auto dot(
    const vec3f& a, const vec3f& b
) -> float {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

inline auto lerp(
    const vec3f& a, const vec3f& b, float t
) -> vec3f {
    return {a.x + (t * (b.x - a.x)), a.y + (t * (b.y - a.y)), a.z + (t * (b.z - a.z))};
}

inline auto min(
    const vec3f& a, const vec3f& b
) -> vec3f {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
}

inline auto max(
    const vec3f& a, const vec3f& b
) -> vec3f {
    return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
}

inline auto min(
    const vec3i& a, const vec3i& b
) -> vec3i {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
}

inline auto max(
    const vec3i& a, const vec3i& b
) -> vec3i {
    return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
}

inline auto abs(
    const vec3f& v
) -> vec3f {
    return {std::abs(v.x), std::abs(v.y), std::abs(v.z)};
}

inline auto floor(
    const vec3f& v
) -> vec3f {
    return {std::floor(v.x), std::floor(v.y), std::floor(v.z)};
}

inline auto floor_to_int(
    const vec3f& v
) -> vec3i {
    return vec3i{floor(v)};
}

inline auto ceil(
    const vec3f& v
) -> vec3f {
    return {std::ceil(v.x), std::ceil(v.y), std::ceil(v.z)};
}

inline auto round(
    const vec3f& v
) -> vec3f {
    return {std::round(v.x), std::round(v.y), std::round(v.z)};
}

inline auto fract(
    const vec3f& v
) -> vec3f {
    return {v.x - std::floor(v.x), v.y - std::floor(v.y), v.z - std::floor(v.z)};
}

inline auto sign(
    const vec3f& v
) -> vec3f {
    return {
        (v.x > 0.0f) ? 1.0f : ((v.x < 0.0f) ? -1.0f : 0.0f),
        (v.y > 0.0f) ? 1.0f : ((v.y < 0.0f) ? -1.0f : 0.0f),
        (v.z > 0.0f) ? 1.0f : ((v.z < 0.0f) ? -1.0f : 0.0f)
    };
}

inline auto clamp(
    const vec3f& v, const vec3f& min_v, const vec3f& max_v
) -> vec3f {
    return {
        clamp(v.x, min_v.x, max_v.x), clamp(v.y, min_v.y, max_v.y), clamp(v.z, min_v.z, max_v.z)
    };
}

inline auto distance(
    const vec3f& a, const vec3f& b
) -> float {
    return length(b - a);
}

inline auto distance_squared(
    const vec3f& a, const vec3f& b
) -> float {
    return length_squared(b - a);
}

auto angle(const vec3f& a, const vec3f& b) -> float;

inline auto reflect(
    const vec3f& incident, const vec3f& normal
) -> vec3f {
    return incident - normal * (2.0f * dot(incident, normal));
}

auto refract(const vec3f& incident, const vec3f& normal, float eta) -> vec3f;

inline auto project(
    const vec3f& a, const vec3f& onto
) -> vec3f {
    float len_sq = length_squared(onto);
    if (len_sq > 0.0f) {
        return onto * (dot(a, onto) / len_sq);
    }
    return vec3f{0.0f, 0.0f, 0.0f};
}

inline auto reject(
    const vec3f& a, const vec3f& from
) -> vec3f {
    return a - project(a, from);
}

inline auto length(
    const vec4f& v
) -> float {
    return std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z) + (v.w * v.w));
}

inline auto length_squared(
    const vec4f& v
) -> float {
    return (v.x * v.x) + (v.y * v.y) + (v.z * v.z) + (v.w * v.w);
}

inline auto normalize(
    const vec4f& v
) -> vec4f {
    float len = length(v);
    if (len > 0.0f) {
        return {v.x / len, v.y / len, v.z / len, v.w / len};
    }
    return v;
}

inline auto dot(
    const vec4f& a, const vec4f& b
) -> float {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z) + (a.w * b.w);
}

inline auto lerp(
    const vec4f& a, const vec4f& b, float t
) -> vec4f {
    return {
        a.x + (t * (b.x - a.x)),
        a.y + (t * (b.y - a.y)),
        a.z + (t * (b.z - a.z)),
        a.w + (t * (b.w - a.w))
    };
}

inline auto min(
    const vec4f& a, const vec4f& b
) -> vec4f {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z), std::min(a.w, b.w)};
}

inline auto max(
    const vec4f& a, const vec4f& b
) -> vec4f {
    return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z), std::max(a.w, b.w)};
}

inline auto abs(
    const vec4f& v
) -> vec4f {
    return {std::abs(v.x), std::abs(v.y), std::abs(v.z), std::abs(v.w)};
}

inline auto floor(
    const vec4f& v
) -> vec4f {
    return {std::floor(v.x), std::floor(v.y), std::floor(v.z), std::floor(v.w)};
}

inline auto ceil(
    const vec4f& v
) -> vec4f {
    return {std::ceil(v.x), std::ceil(v.y), std::ceil(v.z), std::ceil(v.w)};
}

inline auto round(
    const vec4f& v
) -> vec4f {
    return {std::round(v.x), std::round(v.y), std::round(v.z), std::round(v.w)};
}

inline auto fract(
    const vec4f& v
) -> vec4f {
    return {
        v.x - std::floor(v.x), v.y - std::floor(v.y), v.z - std::floor(v.z), v.w - std::floor(v.w)
    };
}

inline auto sign(
    const vec4f& v
) -> vec4f {
    return {
        (v.x > 0.0f) ? 1.0f : ((v.x < 0.0f) ? -1.0f : 0.0f),
        (v.y > 0.0f) ? 1.0f : ((v.y < 0.0f) ? -1.0f : 0.0f),
        (v.z > 0.0f) ? 1.0f : ((v.z < 0.0f) ? -1.0f : 0.0f),
        (v.w > 0.0f) ? 1.0f : ((v.w < 0.0f) ? -1.0f : 0.0f)
    };
}

inline auto clamp(
    const vec4f& v, const vec4f& min_v, const vec4f& max_v
) -> vec4f {
    return {
        clamp(v.x, min_v.x, max_v.x),
        clamp(v.y, min_v.y, max_v.y),
        clamp(v.z, min_v.z, max_v.z),
        clamp(v.w, min_v.w, max_v.w)
    };
}

inline auto approx_equal(
    float a, float b, float tolerance = 1e-5f
) -> bool {
    return std::abs(a - b) < tolerance;
}

inline auto approx_equal(
    const vec2f& a, const vec2f& b, float tolerance = 1e-5f
) -> bool {
    return approx_equal(a.x, b.x, tolerance) && approx_equal(a.y, b.y, tolerance);
}

inline auto approx_equal(
    const vec3f& a, const vec3f& b, float tolerance = 1e-5f
) -> bool {
    return approx_equal(a.x, b.x, tolerance) && approx_equal(a.y, b.y, tolerance) &&
        approx_equal(a.z, b.z, tolerance);
}

inline auto approx_equal(
    const vec4f& a, const vec4f& b, float tolerance = 1e-5f
) -> bool {
    return approx_equal(a.x, b.x, tolerance) && approx_equal(a.y, b.y, tolerance) &&
        approx_equal(a.z, b.z, tolerance) && approx_equal(a.w, b.w, tolerance);
}

auto approx_equal(const mat4f& a, const mat4f& b, float tolerance = 1e-5f) -> bool;

inline auto approx_equal(
    const quat& a, const quat& b, float tolerance = 1e-5f
) -> bool {
    return approx_equal(a.x, b.x, tolerance) && approx_equal(a.y, b.y, tolerance) &&
        approx_equal(a.z, b.z, tolerance) && approx_equal(a.w, b.w, tolerance);
}

inline auto lerp(
    float a, float b, float t
) -> float {
    return a + (t * (b - a));
}

auto lerp(const transform& a, const transform& b, float t) -> transform;

auto ease_in(const vec3f& a, const vec3f& b, float t) -> vec3f;
auto ease_out(const vec3f& a, const vec3f& b, float t) -> vec3f;
auto ease_in_out(const vec3f& a, const vec3f& b, float t) -> vec3f;
auto evaluate_cubic_bezier(float t, float p0, float p1, float p2, float p3) -> float;
auto cubic_bezier(const vec3f& a, const vec3f& b, float t, float control1, float control2) -> vec3f;
auto apply_easing(float t, interpolation_type type) -> float;
auto apply_easing_bezier(float t, interpolation_type type, float control1, float control2) -> float;
auto lerp(uint8 a, uint8 b, float t) -> uint8;
auto interpolate(
    const vec3f& a,
    const vec3f& b,
    float t,
    interpolation_type type,
    float control1 = 0.0f,
    float control2 = 1.0f
) -> vec3f;
auto interpolate(
    color a, color b, float t, interpolation_type type, float control1 = 0.0f, float control2 = 1.0f
) -> color;

inline auto dot(
    const quat& a, const quat& b
) -> float {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z) + (a.w * b.w);
}

inline auto normalize(
    const quat& q
) -> quat {
    const float len = std::sqrt(dot(q, q));
    if (len > 0.0f) {
        const float inv = 1.0f / len;
        return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
    }
    return q;
}

auto slerp(const quat& a, const quat& b, float t) -> quat;
auto euler_to_quat(const vec3f& euler) -> quat;
auto quat_to_euler(const quat& q) -> vec3f;
auto interpolate(
    const quat& a,
    const quat& b,
    float t,
    interpolation_type type,
    float control1 = 0.0f,
    float control2 = 1.0f
) -> quat;

auto quat_look_y(const vec3f& direction) -> quat;

auto perpendicular(const vec3f& eye, const vec3f& target) -> vec3f;
auto is_safe_zero(float a, float tolerance = 1e-5f) -> bool;

auto smoothstep(float edge0, float edge1, float x) -> float;
auto smoothstep(const vec2f& edge0, const vec2f& edge1, const vec2f& x) -> vec2f;
auto smoothstep(const vec3f& edge0, const vec3f& edge1, const vec3f& x) -> vec3f;
auto smoothstep(const vec4f& edge0, const vec4f& edge1, const vec4f& x) -> vec4f;

auto perspective_matrix(float fov, float aspect, float near, float far) -> mat4f;

auto perspective_matrix_reversed(float fov, float aspect, float near, float far) -> mat4f;
auto orthographic_matrix(float left, float right, float bottom, float top, float near, float far) -> mat4f;
auto orthographic_matrix_reversed(float width, float height, float near, float far) -> mat4f;
auto look_at_matrix(const vec3f& eye, const vec3f& target) -> mat4f;
auto look_at_matrix(const vec3f& eye, const vec3f& target, const vec3f& up) -> mat4f;

auto translation_matrix(const vec3f& translation) -> mat4f;
auto rotation_matrix_x(float angle) -> mat4f;
auto rotation_matrix_y(float angle) -> mat4f;
auto rotation_matrix_z(float angle) -> mat4f;
auto rotation_matrix(const vec3f& rotation) -> mat4f;
auto rotation_matrix(const quat& rotation) -> mat4f;
auto scale_matrix(const vec3f& scale) -> mat4f;
auto transform_matrix(
    const vec3f& position, const vec3f& rotation, const vec3f& scale
) -> mat4f;
auto transform_matrix(
    const vec3f& position, const quat& rotation, const vec3f& scale
) -> mat4f;

auto identity_matrix() -> mat4f;
auto transpose_matrix(const mat4f& matrix) -> mat4f;
auto inverse_matrix(const mat4f& matrix) -> std::expected<mat4f, error_type>;

constexpr auto radians(
    float degrees
) -> float {
    return degrees * deg_to_rad;
}

constexpr auto degrees(
    float radians
) -> float {
    return radians * rad_to_deg;
}

template <typename T>
constexpr auto clamp(
    T value, T min_val, T max_val
) -> T {
    if (value < min_val)
        return min_val;
    if (value > max_val)
        return max_val;
    return value;
}

template <typename T>
constexpr auto sign(
    T value
) -> T {
    return value > T(0) ? T(1) : value < T(0) ? T(-1) : T(0);
}

}  // namespace vw::math
