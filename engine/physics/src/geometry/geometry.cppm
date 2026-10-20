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

struct box_crossing final {
    float32 share = 0.0f;
    vec3f normal{0.0f, 0.0f, 0.0f};
};

struct box_parting final {
    float32 depth = 0.0f;
    vec3f normal{0.0f, 0.0f, 0.0f};
};

[[nodiscard]] auto upright_box(const vec3f& low, const vec3f& high) -> oriented_box;
[[nodiscard]] auto axes_of(const quat& orientation) -> std::array<vec3f, 3>;
[[nodiscard]] auto orientation_of(const std::array<vec3f, 3>& axes) -> quat;
[[nodiscard]] auto turned_by(const std::array<vec3f, 3>& axes, const vec3f& spin, float32 seconds)
    -> std::array<vec3f, 3>;
[[nodiscard]] auto spin_between(
    const std::array<vec3f, 3>& before, const std::array<vec3f, 3>& after, float32 seconds
) -> vec3f;
[[nodiscard]] auto bounds_of(const oriented_box& box) -> spatial::aabb;

[[nodiscard]] auto grown(const oriented_box& box, float32 margin) -> oriented_box;
[[nodiscard]] auto drift_between(const oriented_box& from, const oriented_box& to) -> float32;
[[nodiscard]] auto box_placing(const oriented_box& box) -> mat4f;
[[nodiscard]] auto corners_of(const oriented_box& box) -> std::array<vec3f, 8>;
[[nodiscard]] auto boxes_overlap(const oriented_box& a, const oriented_box& b) -> bool;
[[nodiscard]] auto closest_point(const oriented_box& box, const vec3f& point) -> vec3f;
[[nodiscard]] auto box_entry(const oriented_box& box, const vec3f& from, const vec3f& to)
    -> std::optional<float32>;
[[nodiscard]] auto box_crossed(const oriented_box& box, const vec3f& from, const vec3f& to)
    -> std::optional<box_crossing>;
[[nodiscard]] auto box_parted(const oriented_box& a, const oriented_box& b) -> std::optional<box_parting>;

// см. docs/physics-plan.md#коробка-против-клеток
class cell_overlap final {
public:
    cell_overlap(const oriented_box& box, float32 cell_units);

    [[nodiscard]] auto meets(const vec3f& center, const vec3i& cell) const -> bool;

private:
    std::array<vec3f, 3> axes_{};
    std::array<std::array<float32, 3>, 3> turn_{};
    std::array<float32, 15> reach_{};
    float32 units_ = 1.0f;
};

}  // namespace vw::physics
