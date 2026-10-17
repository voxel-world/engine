export module vw.physics:geometry;

import std;

import vw.core;

// см. docs/physics-plan.md#0-модуль-и-геометрия
export namespace vw::physics {

struct oriented_box final {
    vec3f center{0.0f, 0.0f, 0.0f};
    std::array<vec3f, 3> axes{
        vec3f{1.0f, 0.0f, 0.0f}, vec3f{0.0f, 1.0f, 0.0f}, vec3f{0.0f, 0.0f, 1.0f}
    };
    vec3f half{0.0f, 0.0f, 0.0f};
};

[[nodiscard]] auto grown(const oriented_box& box, float32 margin) -> oriented_box;
[[nodiscard]] auto box_placing(const oriented_box& box) -> mat4f;
[[nodiscard]] auto corners_of(const oriented_box& box) -> std::array<vec3f, 8>;
[[nodiscard]] auto boxes_overlap(const oriented_box& a, const oriented_box& b) -> bool;
[[nodiscard]] auto closest_point(const oriented_box& box, const vec3f& point) -> vec3f;
[[nodiscard]] auto box_entry(const oriented_box& box, const vec3f& from, const vec3f& to)
    -> std::optional<float32>;

}  // namespace vw::physics
