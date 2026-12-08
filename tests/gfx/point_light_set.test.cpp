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
    CHECK(gfx::light_counter::ray_stats == 10);
    CHECK(gfx::light_counter::count == 22);
}

TEST_CASE(
    "a shadow map face holds a quarter voxel at the edge of the light's reach", "[lights][shadows]"
) {
    const gfx::light_shadow_settings settings{};
    CHECK(gfx::light_shadow_side(11.2F, settings) == 72);
    CHECK(gfx::light_shadow_side(1.0F, settings) == settings.least_side);
    CHECK(gfx::light_shadow_side(500.0F, settings) == settings.most_side);
    CHECK(gfx::light_shadow_side(0.0F, settings) == settings.least_side);

    gfx::light_shadow_settings coarse = settings;
    coarse.texel                      = 0.5F;
    CHECK(gfx::light_shadow_side(11.2F, coarse) == 40);
    for (const float32 range : {3.0F, 7.5F, 11.2F, 20.0F}) {
        const uint32 side = gfx::light_shadow_side(range, settings);
        CHECK(side % gfx::light_shadow_group == 0);
        if (side < settings.most_side) {
            const float32 texel = std::numbers::pi_v<float32> * 0.5F * range / static_cast<float32>(side);
            CHECK(texel <= settings.texel);
        }
    }
}

TEST_CASE(
    "shadow texels name the blocking voxel and sit face after face per light", "[lights][shadows]"
) {
    STATIC_REQUIRE(sizeof(gfx::gpu_shadow_texel) == 8);
    STATIC_REQUIRE(sizeof(gfx::light_tiles_push) == 64);

    CHECK(gfx::light_shadow_block({-256, -256, -256}, 0) == 0);
    CHECK(gfx::light_shadow_block({0, 0, 0}, 0) == (256U | (256U << 9U) | (256U << 18U)));
    CHECK(gfx::light_shadow_block({1, 0, 0}, 0) != gfx::light_shadow_block({0, 1, 0}, 0));
    for (const int32 at : {-255, -17, 0, 16, 255}) {
        for (uint32 level = 0; level < 3; ++level) {
            const uint32 block = gfx::light_shadow_block({at, -at, at}, level);
            CHECK(block >> 27U == level);
            CHECK(static_cast<int32>(block & 511U) - 256 == at);
            CHECK(static_cast<int32>((block >> 18U) & 511U) - 256 == at);
            CHECK(block != gfx::light_shadow_open);
            CHECK(block != gfx::light_shadow_model);
            CHECK(block != gfx::light_shadow_inside);
        }
    }

    CHECK(gfx::light_shadow_index(0, 8, 0, {0, 0}) == 0);
    CHECK(gfx::light_shadow_index(0, 8, 0, {7, 7}) == 63);
    CHECK(gfx::light_shadow_index(0, 8, 1, {0, 0}) == 64);
    CHECK(gfx::light_shadow_index(1, 8, 0, {0, 0}) == 6 * 64);
    CHECK(gfx::light_shadow_bytes(2, 8) == 2U * 6U * 64U * 8U);
}

TEST_CASE(
    "the shadow cache rebuilds only lights that moved or saw a change in reach",
    "[lights][shadows]"
) {
    gfx::light_shadow_cache cache;
    const std::vector<gfx::light_shadow_key> lights{
        {.position = {0.0F, 0.0F, 0.0F}, .range = 10.0F},
        {.position = {100.0F, 0.0F, 0.0F}, .range = 10.0F},
        {.position = {200.0F, 0.0F, 0.0F}, .range = 10.0F},
    };

    const auto& first = cache.plan(lights, 72, {0, 0, 0}, {});
    CHECK(first.builds.size() == 3);
    CHECK(first.capacity == 3);
    const std::vector<uint32> slots = first.slots;

    const auto& still = cache.plan(lights, 72, {0, 0, 0}, {});
    CHECK(still.builds.empty());
    CHECK(still.slots == slots);

    const std::vector<gfx::light_shadow_box> edit{{.low = {105.0F, 0.0F, 0.0F}, .high = {106.0F, 1.0F, 1.0F}}};
    const auto& edited = cache.plan(lights, 72, {0, 0, 0}, edit);
    REQUIRE(edited.builds.size() == 1);
    CHECK(edited.builds[0].x == 1);
    CHECK(edited.builds[0].y == slots[1]);

    std::vector<gfx::light_shadow_key> shuffled{lights[2], lights[0]};
    shuffled[1].position.x = 1.0F;
    const auto& moved = cache.plan(shuffled, 72, {0, 0, 0}, {});
    CHECK(moved.slots[0] == slots[2]);
    REQUIRE(moved.builds.size() == 1);
    CHECK(moved.builds[0].x == 1);
    CHECK(moved.builds[0].y != slots[2]);
    CHECK(moved.capacity == 3);

    const auto& shifted = cache.plan(shuffled, 72, {1, 0, 0}, {});
    CHECK(shifted.builds.size() == 2);
    const auto& finer = cache.plan(shuffled, 80, {1, 0, 0}, {});
    CHECK(finer.builds.size() == 2);
}

TEST_CASE("a shadow change reaches a light only within its range", "[lights][shadows]") {
    const gfx::light_shadow_key light{.position = {0.0F, 0.0F, 0.0F}, .range = 10.0F};
    CHECK(gfx::light_shadow_touched(light, {.low = {10.5F, 0.0F, 0.0F}, .high = {12.0F, 1.0F, 1.0F}}));
    CHECK_FALSE(gfx::light_shadow_touched(light, {.low = {11.5F, 0.0F, 0.0F}, .high = {12.0F, 1.0F, 1.0F}}));
    CHECK(gfx::light_shadow_touched(light, {.low = {-1.0F, -1.0F, -1.0F}, .high = {1.0F, 1.0F, 1.0F}}));
}

TEST_CASE("moved, added and removed models mark their boxes for shadow rebuilds", "[lights][shadows]") {
    const auto model = [](uint32 id, float32 x) {
        gfx::model_ray_entry entry{};
        entry.ray.volume = {1, 0, id, 0};
        entry.low        = {x, 0.0F, 0.0F};
        entry.high       = {x + 1.0F, 1.0F, 1.0F};
        return entry;
    };
    const std::vector before{model(1, 0.0F), model(2, 10.0F), model(3, 20.0F)};
    const std::vector after{model(3, 20.0F), model(1, 0.5F), model(4, 30.0F)};
    std::vector<gfx::light_shadow_box> boxes;
    gfx::light_shadow_moved_models(before, after, {100.0F, 0.0F, 0.0F}, boxes);
    REQUIRE(boxes.size() == 4);
    std::vector<float32> lows;
    for (const auto& box : boxes) {
        lows.push_back(box.low.x);
    }
    std::ranges::sort(lows);
    CHECK(lows == std::vector<float32>{100.0F, 100.5F, 110.0F, 130.0F});

    boxes.clear();
    gfx::light_shadow_moved_models(before, before, {}, boxes);
    CHECK(boxes.empty());
}

TEST_CASE("a sampled block traces one pixel a frame and every pixel within its turn", "[lights][sampled]") {
    for (const uint32 every : {1U, 2U, 4U}) {
        const vec2<uint32> block = gfx::point_sampled_block(every);
        CHECK(block.x * block.y == every);
        for (const vec2i first : {vec2i{0, 0}, vec2i{6, 10}}) {
            std::array<uint32, 4> turns{};
            for (uint32 frame = 0; frame < every * 3; ++frame) {
                uint32 traced = 0;
                for (uint32 i = 0; i < every; ++i) {
                    const vec2i pixel{
                        first.x + static_cast<int32>(i % block.x),
                        first.y + static_cast<int32>(i / block.x)
                    };
                    if (gfx::point_sampled_at(pixel, frame, every)) {
                        ++traced;
                        ++turns[i];
                    }
                }
                CHECK(traced == 1);
            }
            for (uint32 i = 0; i < every; ++i) {
                CHECK(turns[i] == 3);
            }
        }
    }
}
