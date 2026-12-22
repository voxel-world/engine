module;

#include <cstddef>

export module vw.gfx:renderer.uniforms;

import std;

import vw.core;
import :renderer.settings;

export namespace vw::gfx {

struct directional_light_data {
    alignas(16) vec3f direction;
    alignas(16) vec3f color;
    alignas(4) float32 intensity;

    alignas(4) float32 wrap;
};

struct fog_data {
    alignas(16) vec3f color;
    alignas(4) float32 near_distance;
    alignas(4) float32 far_distance;
    alignas(4) uint32 enabled;
    alignas(4) float32 detail_near;
    alignas(4) float32 detail_far;
};

static_assert(sizeof(fog_data) == 32);

struct corner_shading_data {
    alignas(4) float32 ao_strength;
    alignas(4) float32 ao_curve;
    alignas(4) float32 convex_strength;
    alignas(4) float32 convex_curve;
};

static_assert(sizeof(corner_shading_data) == 16);

struct uniform_buffer_object {
    alignas(16) float32 view[16]{};
    alignas(16) float32 projection[16]{};
    alignas(16) vec3f view_pos;

    alignas(16) directional_light_data directional_light;

    alignas(16) vec4f ambient_sky;
    alignas(16) vec4f ambient_ground;

    alignas(16) corner_shading_data corner_shading;

    alignas(16) vec4f cave_ambient;

    alignas(16) vec4f sky_params;

    alignas(16) vec4f lamp_params;

    alignas(16) vec4f glow_params;

    alignas(16) vec4f tonemap_params;

    alignas(4) uint32 debug_view{0};

    alignas(16) fog_data fog;

    alignas(16) vec4f occupancy_eye;

    alignas(16) vec4<int32> occupancy_base{};

    alignas(16) vec4f voxel_grid;

    alignas(16) vec4<int32> sky_window{};

    alignas(16) vec4<uint32> shading_skips{};

    alignas(16) float32 inverse_projection[16]{};

    alignas(16) float32 inverse_view[16]{};

    alignas(16) float32 previous_view_projection[16]{};

    alignas(16) vec4f jitter;

    alignas(16) vec4f wind;
};

static_assert(offsetof(uniform_buffer_object, directional_light) == 144);
static_assert(sizeof(directional_light_data) == 48);
static_assert(offsetof(uniform_buffer_object, corner_shading) == 224);
static_assert(offsetof(uniform_buffer_object, cave_ambient) == 240);
static_assert(offsetof(uniform_buffer_object, sky_params) == 256);
static_assert(offsetof(uniform_buffer_object, lamp_params) == 272);
static_assert(offsetof(uniform_buffer_object, glow_params) == 288);
static_assert(offsetof(uniform_buffer_object, tonemap_params) == 304);
static_assert(offsetof(uniform_buffer_object, debug_view) == 320);
static_assert(offsetof(uniform_buffer_object, fog) == 336);
static_assert(offsetof(uniform_buffer_object, occupancy_eye) == 368);
static_assert(offsetof(uniform_buffer_object, occupancy_base) == 384);
static_assert(offsetof(uniform_buffer_object, voxel_grid) == 400);
static_assert(offsetof(uniform_buffer_object, sky_window) == 416);
static_assert(offsetof(uniform_buffer_object, shading_skips) == 432);
static_assert(offsetof(uniform_buffer_object, inverse_projection) == 448);
static_assert(offsetof(uniform_buffer_object, inverse_view) == 512);
static_assert(offsetof(uniform_buffer_object, previous_view_projection) == 576);
static_assert(offsetof(uniform_buffer_object, jitter) == 640);
static_assert(offsetof(uniform_buffer_object, wind) == 656);
static_assert(sizeof(uniform_buffer_object) == 672);

struct world_push_constant_data {
    alignas(16) vec4f wind;
    alignas(16) vec4f grid;
    alignas(16) vec4f previous_wind;
};

static_assert(offsetof(world_push_constant_data, grid) == 16);
static_assert(offsetof(world_push_constant_data, previous_wind) == 32);
static_assert(sizeof(world_push_constant_data) == 48);

struct push_constant_data {
    alignas(16) float32 matrix[16]{};
};

}  // namespace vw::gfx
