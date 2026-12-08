#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.gfx;

using namespace vw;

namespace {

auto looking_down_minus_z() -> spatial::frustum {
    const mat4f view = math::look_at_matrix(vec3f{0.0F, 0.0F, 0.0F}, vec3f{0.0F, 0.0F, -1.0F});
    const mat4f proj = math::perspective_matrix(90.0F, 1.0F, 0.1F, 1000.0F);
    return spatial::frustum::from_view_projection_matrix(proj * view);
}

auto light_at(
    uint64 key, vec3f position, float32 range, float32 strength = 1.0F, bool reserved = false
) -> gfx::point_light_candidate {
    return {
        .key      = key,
        .position = position,
        .range    = range,
        .strength = strength,
        .reserved = reserved,
    };
}

}  // namespace

TEST_CASE(
    "a point light record matches the shader layout", "[lights][points]"
) {
    STATIC_REQUIRE(sizeof(gfx::gpu_point_light) == 32);
    CHECK(gfx::point_light_mask_words(256) == 8);
    CHECK(gfx::point_light_mask_words(64) == 2);
    CHECK(gfx::point_light_mask_words(1000) == 8);
}

TEST_CASE(
    "a light behind the edge of the frame still counts when its sphere reaches in",
    "[lights][points]"
) {
    const spatial::frustum view = looking_down_minus_z();
    CHECK(gfx::point_light_sphere_visible(view, {0.0F, 0.0F, -10.0F}, 1.0F));
    CHECK_FALSE(gfx::point_light_sphere_visible(view, {0.0F, 0.0F, 10.0F}, 1.0F));
    CHECK_FALSE(gfx::point_light_sphere_visible(view, {-30.0F, 0.0F, -10.0F}, 5.0F));
    CHECK(gfx::point_light_sphere_visible(view, {-30.0F, 0.0F, -10.0F}, 20.0F));
    CHECK(gfx::point_light_sphere_visible(view, {0.0F, 0.0F, 4.0F}, 6.0F));
}

TEST_CASE(
    "the hero torch keeps its slot when 257 lights fill 256", "[lights][points]"
) {
    const spatial::frustum view = looking_down_minus_z();
    std::vector<gfx::point_light_candidate> lights;
    for (uint32 i = 0; i < 256; ++i) {
        lights.push_back(light_at(i + 1, {0.0F, 0.0F, -5.0F - static_cast<float32>(i)}, 8.0F));
    }
    lights.push_back(light_at(999, {0.0F, 0.0F, -900.0F}, 8.0F, 0.01F, true));

    std::vector<uint32> chosen;
    const auto stats = gfx::select_point_lights(lights, view, {}, 256, 1.25F, {}, chosen);

    CHECK(stats.considered == 257);
    CHECK(stats.visible == 257);
    CHECK(stats.selected == 256);
    CHECK(stats.overflow == 1);
    CHECK(stats.reserved == 1);
    REQUIRE(chosen.size() == 256);
    CHECK(chosen.front() == 256);
    CHECK(std::ranges::find(chosen, 255U) == chosen.end());
}

TEST_CASE(
    "the choice does not flip between two equal lights while the camera trembles",
    "[lights][points]"
) {
    const spatial::frustum view = looking_down_minus_z();
    const std::array lights{
        light_at(1, {-2.0F, 0.0F, -20.0F}, 10.0F),
        light_at(2, {2.0F, 0.0F, -20.0F}, 10.0F),
    };

    std::vector<uint32> chosen;
    std::vector<uint64> previous;
    std::optional<uint64> kept;
    for (int32 frame = 0; frame < 40; ++frame) {
        const float32 sway = (frame % 2 == 0 ? 0.3F : -0.3F);
        static_cast<void>(
            gfx::select_point_lights(lights, view, {sway, 0.0F, 0.0F}, 1, 1.25F, previous, chosen)
        );
        REQUIRE(chosen.size() == 1);
        const uint64 key = lights[chosen.front()].key;
        if (kept) {
            CHECK(key == *kept);
        }
        kept     = key;
        previous = {key};
    }
}

TEST_CASE(
    "a smaller capacity keeps the strongest lights and counts the rest", "[lights][points]"
) {
    const spatial::frustum view = looking_down_minus_z();
    std::vector<gfx::point_light_candidate> lights;
    for (uint32 i = 0; i < 100; ++i) {
        lights.push_back(light_at(i + 1, {0.0F, 0.0F, -5.0F}, 8.0F, static_cast<float32>(i + 1)));
    }

    std::vector<uint32> chosen;
    const auto stats = gfx::select_point_lights(lights, view, {}, 64, 1.0F, {}, chosen);

    CHECK(stats.selected == 64);
    CHECK(stats.overflow == 36);
    REQUIRE(chosen.size() == 64);
    CHECK(chosen.front() == 99);
    CHECK(std::ranges::all_of(chosen, [](uint32 index) { return index >= 36; }));
}

TEST_CASE(
    "lights out of view, without range or dark are not offered", "[lights][points]"
) {
    const spatial::frustum view = looking_down_minus_z();
    const std::array lights{
        light_at(1, {0.0F, 0.0F, 50.0F}, 8.0F),
        light_at(2, {0.0F, 0.0F, -5.0F}, 0.0F),
        light_at(3, {0.0F, 0.0F, -5.0F}, 8.0F, 0.0F),
        light_at(4, {0.0F, 0.0F, -5.0F}, 8.0F),
    };

    std::vector<uint32> chosen;
    const auto stats = gfx::select_point_lights(lights, view, {}, 256, 1.25F, {}, chosen);

    CHECK(stats.visible == 1);
    REQUIRE(chosen.size() == 1);
    CHECK(chosen.front() == 3);
}

TEST_CASE(
    "tiles cover the frame and the push carries words, lights and limits", "[lights][tiles]"
) {
    CHECK(gfx::light_tiles_of({2560, 1440}) == vec2<uint32>{160, 90});
    CHECK(gfx::light_tiles_of({1281, 721}) == vec2<uint32>{81, 46});

    const auto push = gfx::light_tiles_push_of({2560, 1440}, 8, 200, 4, 2, 0.01F);
    CHECK(push.extent == vec4<uint32>{2560, 1440, 160, 8});
    CHECK(push.lights == vec4<uint32>{200, 4, 2, 0});
    CHECK(push.tune.x == 0.01F);

    const auto wide = gfx::light_tiles_push_of({64, 64}, 99, 1, 99, 7, 0.0F);
    CHECK(wide.extent.w == gfx::light_tile_most_words);
    CHECK(wide.lights.y == gfx::light_most_traced);
    CHECK(wide.lights.z == 2);
    CHECK(gfx::light_tiles_push_of({64, 64}, 1, 1, 0, 0, 0.0F).lights.z == 1);
}

TEST_CASE(
    "the per-tile histogram buckets double like the shader", "[lights][tiles]"
) {
    CHECK(gfx::light_bucket_of(0) == 0);
    CHECK(gfx::light_bucket_of(1) == 1);
    CHECK(gfx::light_bucket_of(3) == 2);
    CHECK(gfx::light_bucket_of(4) == 3);
    CHECK(gfx::light_bucket_of(63) == 6);
    CHECK(gfx::light_bucket_of(64) == 7);
    CHECK(gfx::light_bucket_of(256) == 7);
    for (uint32 bucket = 1; bucket < gfx::light_bucket_count; ++bucket) {
        CHECK(gfx::light_bucket_of(gfx::light_bucket_floor(bucket)) == bucket);
    }
}

TEST_CASE(
    "a sphere touches a tile box only when it reaches it", "[lights][tiles]"
) {
    const vec3f low{-1.0F, -1.0F, -20.0F};
    const vec3f high{1.0F, 1.0F, -10.0F};
    CHECK(gfx::light_tile_touches(low, high, {0.0F, 0.0F, -15.0F}, 0.5F));
    CHECK(gfx::light_tile_touches(low, high, {0.0F, 0.0F, -5.0F}, 5.0F));
    CHECK_FALSE(gfx::light_tile_touches(low, high, {0.0F, 0.0F, -5.0F}, 4.9F));
    CHECK_FALSE(gfx::light_tile_touches(low, high, {3.0F, 3.0F, -15.0F}, 2.8F));
    CHECK(gfx::light_tile_touches(low, high, {3.0F, 3.0F, -15.0F}, 2.9F));
}

TEST_CASE(
    "the ray counters follow the histogram like the shader", "[lights][tiles]"
) {
    CHECK(gfx::light_counter::first_ray == gfx::light_counter::buckets + gfx::light_bucket_count);
    CHECK(gfx::light_counter::first_ray == 12);
    CHECK(gfx::light_counter::ray_stats == 8);
    CHECK(gfx::light_counter::count == 20);
}
