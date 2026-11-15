export module vw.gfx:camera;

import std;

import vw.core;
import vw.world;
import vw.gfx.window;

namespace vw::gfx {
using namespace ::vw::ecs;
using namespace ::vw::plat;
}  // namespace vw::gfx

export namespace vw::gfx {

enum class projection_kind : uint8 { perspective, orthographic };

class camera {
public:
    explicit camera(
        float fov = 60.0f, float aspect = 16.0f / 9.0f, float near = 0.1f, float far = 50000.0f
    );

    auto set_position(const vec3f& position) -> void;
    auto set_rotation(float pitch, float yaw) -> void;
    auto set_aspect_ratio(float aspect) -> void;

    auto set_far(float32 far) -> void;

    auto set_perspective() -> void;
    auto set_orthographic(float32 view_height) -> void;

    [[nodiscard]] auto get_projection_kind() const -> projection_kind;
    [[nodiscard]] auto is_orthographic() const -> bool;
    [[nodiscard]] auto get_orthographic_height() const -> float32;

    [[nodiscard]] auto view_height_at(float32 view_depth) const -> float32;
    [[nodiscard]] auto view_depth_showing(float32 view_height) const -> float32;
    [[nodiscard]] auto apparent_distance(const vec3f& point) const -> float32;
    [[nodiscard]] auto direction_to(const vec3f& point) const -> vec3f;
    [[nodiscard]] auto culling_eye() const -> vec4f;
    [[nodiscard]] auto frustum_corners(float32 near_depth, float32 far_depth) const
        -> std::array<vec3f, 8>;

    [[nodiscard]] auto get_near() const -> float;
    [[nodiscard]] auto get_far() const -> float;
    [[nodiscard]] auto get_fov() const -> float;
    [[nodiscard]] auto get_aspect_ratio() const -> float;

    [[nodiscard]] auto get_position() const -> vec3f;
    [[nodiscard]] auto get_pitch() const -> float;
    [[nodiscard]] auto get_yaw() const -> float;

    [[nodiscard]] auto get_view_matrix() const -> mat4f;
    [[nodiscard]] auto get_projection_matrix() const -> mat4f;
    [[nodiscard]] auto get_view_projection_matrix() const -> mat4f;

    [[nodiscard]] auto get_frustum() const -> const vw::spatial::frustum&;

    auto move_forward(float distance) -> void;
    auto move_right(float distance) -> void;
    auto move_up(float distance) -> void;
    auto move_closer(float distance) -> void;
    auto turn_about_view_centre(float delta_pitch, float delta_yaw) -> void;
    auto rotate(float delta_pitch, float delta_yaw) -> void;

    auto get_forward() const -> vec3f;
    auto get_right() const -> vec3f;
    auto get_up() const -> vec3f;

    [[nodiscard]] auto screen_to_world_ray(const vec2d& mouse_pos, const vec2i& window_size) const
        -> vw::spatial::ray;

private:
    auto update_vectors() const -> void;
    auto update_view_matrix() const -> void;
    auto update_projection_matrix() const -> void;
    auto update_frustum() const -> void;

    vec3f position_;
    float pitch_, yaw_;
    float fov_, aspect_, near_, far_;

    projection_kind projection_kind_ = projection_kind::perspective;
    float32 orthographic_height_     = 1.0f;

    mutable vec3f forward_, right_, up_;
    mutable bool vectors_dirty_;

    mutable mat4f view_matrix_;
    mutable mat4f projection_matrix_;
    mutable bool view_matrix_dirty_;
    mutable bool projection_matrix_dirty_;

    mutable vw::spatial::frustum frustum_;
    mutable bool frustum_dirty_;
};
}  // namespace vw::gfx
