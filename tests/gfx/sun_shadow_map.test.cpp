#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.gfx;

using namespace vw;
using Catch::Approx;

namespace {

auto axis_of(
    const vec4f& held
) -> vec3f {
    return {held.x, held.y, held.z};
}

auto box_entry(
    vec3f low, vec3f high
) -> gfx::model_ray_entry {
    gfx::model_ray_entry entry{};
    entry.low  = low;
    entry.high = high;
    return entry;
}

}  // namespace

TEST_CASE(
    "the sun map basis is orthonormal and faces the light", "[sun-map]"
) {
    for (const vec3f toward :
         {vec3f{0.3F, 0.8F, 0.2F}, vec3f{0.0F, 1.0F, 0.0F}, vec3f{1.0F, 0.0F, 0.0F}}) {
        const gfx::gpu_sun_map_version version = gfx::sun_map_version_of(toward, {10, 20, 30}, 2);
        const vec3f light                      = axis_of(version.toward);
        const vec3f across                     = axis_of(version.across);
        const vec3f up                         = axis_of(version.up);

        CHECK(math::dot(light, math::normalize(toward)) == Approx(1.0F));
        CHECK(math::length(across) == Approx(1.0F));
        CHECK(math::length(up) == Approx(1.0F));
        CHECK(math::dot(across, light) == Approx(0.0F).margin(1.0e-6));
        CHECK(math::dot(up, light) == Approx(0.0F).margin(1.0e-6));
        CHECK(math::dot(across, up) == Approx(0.0F).margin(1.0e-6));
        CHECK(version.anchor.w == 2);
        CHECK(version.toward.w == Approx(gfx::sun_map_above));
        CHECK(version.across.w == Approx(gfx::sun_map_above + gfx::sun_map_below));
    }
}

TEST_CASE(
    "sun map texels stay on one world grid while the anchor moves", "[sun-map]"
) {
    const vec3f toward{0.4F, 0.7F, -0.3F};
    const gfx::gpu_sun_map_version first = gfx::sun_map_version_of(toward, {100, 40, -70}, 0);
    const gfx::gpu_sun_map_version moved = gfx::sun_map_version_of(toward, {137, 41, -52}, 0);

    for (uint32 cascade = 0; cascade < gfx::sun_map_cascades; ++cascade) {
        const float32 texel = gfx::sun_map_texels[cascade];
        CHECK(first.cascades[cascade].z == Approx(texel));
        CHECK(first.cascades[cascade].w == Approx(static_cast<float32>(gfx::sun_map_side)));

        const vec3f shift{37.0F, 1.0F, 18.0F};
        const vec3f plane          = gfx::sun_map_plane(first, shift);
        const float32 across_first = first.cascades[cascade].x;
        const float32 across_moved = moved.cascades[cascade].x + plane.x;
        const float32 steps        = (across_moved - across_first) / texel;
        CHECK(steps == Approx(std::round(steps)).margin(1.0e-3));

        const float32 half = static_cast<float32>(gfx::sun_map_side / 2) * texel;
        CHECK(first.cascades[cascade].x <= -half + 1.0e-3F);
        CHECK(first.cascades[cascade].x >= -half - texel);
    }
}

TEST_CASE(
    "the sun map schedule builds in slices and shows a finished version", "[sun-map]"
) {
    gfx::sun_map_schedule schedule;
    CHECK_FALSE(schedule.has_shown());

    const auto first = schedule.plan(false, true, 4);
    CHECK(first.starts);
    CHECK(first.swaps);
    CHECK(first.rows == gfx::sun_map_side);
    CHECK(schedule.has_shown());
    CHECK(schedule.shown_slot() == first.slot);

    uint32 built = 0;
    for (uint32 frame = 0; frame < 4; ++frame) {
        const auto step      = schedule.plan(false, true, 4);
        const bool elsewhere = step.slot != schedule.shown_slot();
        CHECK((elsewhere || step.swaps));
        CHECK(step.first_row == built);
        CHECK(step.starts == (frame == 0));
        CHECK(step.swaps == (frame == 3));
        built += step.rows;
    }
    CHECK(built == gfx::sun_map_side);
    CHECK(schedule.shown_slot() != first.slot);

    for (uint32 frame = 0; frame < gfx::sun_map_fade_frames; ++frame) {
        CHECK(schedule.plan(false, true, 4).rows == 0);
    }
    const auto restarted = schedule.plan(false, true, 4);
    CHECK(restarted.starts);
    const auto fresh = schedule.plan(true, false, 4);
    CHECK(fresh.swaps);
    CHECK(fresh.rows == gfx::sun_map_side);
    CHECK(schedule.shown_slot() == fresh.slot);

    schedule.forget();
    CHECK_FALSE(schedule.has_shown());
}

TEST_CASE(
    "a finished sun map version fades in before the old one is rebuilt", "[sun-map]"
) {
    gfx::sun_map_schedule schedule;
    std::ignore = schedule.plan(false, true, 2);
    CHECK(schedule.fade_share() == Approx(0.0F));

    std::ignore        = schedule.plan(false, true, 2);
    const auto swapped = schedule.plan(false, true, 2);
    CHECK(swapped.swaps);
    const uint32 shown = schedule.shown_slot();

    float32 before = 1.0F;
    for (uint32 frame = 0; frame < gfx::sun_map_fade_frames; ++frame) {
        const float32 share = schedule.fade_share();
        CHECK(share > 0.0F);
        CHECK(share < before);
        before = share;
        CHECK(schedule.plan(false, true, 2).rows == 0);
    }
    CHECK(schedule.fade_share() == Approx(0.0F));
    CHECK(schedule.plan(false, true, 2).starts);
    CHECK(schedule.shown_slot() == shown);

    std::ignore = schedule.plan(false, true, 2);
    std::ignore = schedule.plan(false, true, 2);
    CHECK(schedule.fade_share() > 0.0F);
    CHECK(schedule.plan(true, false, 2).swaps);
    CHECK(schedule.fade_share() == Approx(0.0F));
}

TEST_CASE(
    "an idle sun map schedule builds nothing until a rebuild is wanted", "[sun-map]"
) {
    gfx::sun_map_schedule schedule;
    const auto first = schedule.plan(false, false, 4);
    CHECK(first.swaps);
    CHECK(first.rows == gfx::sun_map_side);

    const auto idle = schedule.plan(false, false, 4);
    CHECK(idle.rows == 0);
    CHECK_FALSE(idle.starts);
    CHECK_FALSE(idle.swaps);
    CHECK(schedule.shown_slot() == first.slot);

    const auto started = schedule.plan(false, true, 4);
    CHECK(started.starts);
    CHECK(started.rows > 0);
    CHECK(schedule.building());

    uint32 built = started.rows;
    while (schedule.building()) {
        built += schedule.plan(false, false, 4).rows;
    }
    CHECK(built == gfx::sun_map_side);
    CHECK(schedule.shown_slot() == started.slot);
}

TEST_CASE(
    "the sun map wants a rebuild when the sun drifts or the eye walks off", "[sun-map]"
) {
    const vec3f toward{0.3F, 0.9F, 0.1F};
    const gfx::gpu_sun_map_version version = gfx::sun_map_version_of(toward, {0, 0, 0}, 0);
    CHECK_FALSE(gfx::sun_map_drifted(version, toward));
    CHECK_FALSE(gfx::sun_map_drifted(version, toward * 2.0F));
    CHECK(gfx::sun_map_drifted(version, toward + vec3f{0.01F, 0.0F, 0.0F}));
    CHECK(gfx::sun_map_drifted(version, -toward));

    const auto near = static_cast<int32>(
        static_cast<float32>(gfx::sun_map_side) * gfx::sun_map_move_texel * gfx::sun_map_near_move
    );
    CHECK_FALSE(gfx::sun_map_moved(version, {near, 0, 0}, gfx::sun_map_near_move));
    CHECK(gfx::sun_map_moved(version, {0, near + 1, 0}, gfx::sun_map_near_move));
}

TEST_CASE(
    "only chunks within the sun map reach mark it stale", "[sun-map]"
) {
    const vec3i eye{100, 40, -30};
    CHECK(gfx::sun_map_reaches(eye, {1, 0, 0}, false));
    CHECK(gfx::sun_map_reaches(eye, {-14, 0, -16}, false));
    CHECK_FALSE(gfx::sun_map_reaches(eye, {20, 0, 0}, false));
    CHECK_FALSE(gfx::sun_map_reaches(eye, {1, 40, 0}, false));
    CHECK(gfx::sun_map_reaches(eye, {1, 40, 0}, true));
    CHECK_FALSE(gfx::sun_map_reaches(eye, {1, 0, -40}, true));
}

TEST_CASE(
    "the model rect covers every model shadow and stays inside the map", "[sun-map]"
) {
    const gfx::gpu_sun_map_version version = gfx::sun_map_version_of(
        vec3f{0.0F, 1.0F, 0.0F}, {0, 0, 0}, gfx::sun_map_models, gfx::sun_map_model_texels
    );

    CHECK(gfx::sun_map_models_rect(version, {}, {0, 0, 0}).empty());

    const std::array models{box_entry({2.0F, 0.0F, 3.0F}, {3.0F, 2.0F, 4.0F})};
    const gfx::sun_map_rect rect = gfx::sun_map_models_rect(version, models, {0, 0, 0});
    REQUIRE_FALSE(rect.empty());

    const vec4f grid = version.cascades[0];
    for (const vec3f corner : {vec3f{2.0F, 0.0F, 3.0F}, vec3f{3.0F, 2.0F, 4.0F}}) {
        const vec3f plane = gfx::sun_map_plane(version, corner);
        const float32 u   = (plane.x - grid.x) / grid.z;
        const float32 v   = (plane.y - grid.y) / grid.z;
        CHECK(u >= static_cast<float32>(rect.low.x));
        CHECK(u <= static_cast<float32>(rect.high.x));
        CHECK(v >= static_cast<float32>(rect.low.y));
        CHECK(v <= static_cast<float32>(rect.high.y));
    }

    const std::array far{box_entry({9000.0F, 0.0F, 9000.0F}, {9001.0F, 1.0F, 9001.0F})};
    CHECK(gfx::sun_map_models_rect(version, far, {0, 0, 0}).empty());

    const gfx::sun_map_rect joined = gfx::sun_map_union(rect, gfx::sun_map_rect{{0, 0}, {4, 4}});
    CHECK(joined.low.x == 0);
    CHECK(joined.high.x == std::max(rect.high.x, 4));
    CHECK(gfx::sun_map_union(gfx::sun_map_rect{}, rect) == rect);
}

TEST_CASE(
    "the sun map rebuilds at once when the eye leaves its version", "[sun-map]"
) {
    const gfx::gpu_sun_map_version version =
        gfx::sun_map_version_of(vec3f{0.0F, 1.0F, 0.0F}, {0, 0, 0}, 0);
    const auto reach = static_cast<int32>(
        static_cast<float32>(gfx::sun_map_side) * gfx::sun_map_move_texel * gfx::sun_map_far_move
    );
    CHECK_FALSE(gfx::sun_map_moved_far(version, {reach, 0, 0}));
    CHECK(gfx::sun_map_moved_far(version, {reach + 1, 0, 0}));
    CHECK(gfx::sun_map_moved_far(version, {0, 0, -(reach + 1)}));
}

TEST_CASE(
    "default rays shade the sun from the map", "[sun-map]"
) {
    const gfx::ray_settings settings;
    CHECK(settings.sun_map);
    CHECK(settings.sun_shadows);
}

TEST_CASE(
    "only the high preset shades the sun by rays", "[sun-map]"
) {
    CHECK_FALSE(gfx::preset_of(gfx::quality_tier::low).sun_rays);
    CHECK_FALSE(gfx::preset_of(gfx::quality_tier::medium).sun_rays);
    CHECK(gfx::preset_of(gfx::quality_tier::high).sun_rays);
}
