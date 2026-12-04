#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.gfx;

using namespace vw;

TEST_CASE(
    "the halton sequence gives the known radical inverses", "[taa]"
) {
    CHECK(gfx::halton(1, 2) == Catch::Approx(0.5F));
    CHECK(gfx::halton(2, 2) == Catch::Approx(0.25F));
    CHECK(gfx::halton(3, 2) == Catch::Approx(0.75F));
    CHECK(gfx::halton(1, 3) == Catch::Approx(1.0F / 3.0F));
    CHECK(gfx::halton(2, 3) == Catch::Approx(2.0F / 3.0F));
    CHECK(gfx::halton(4, 3) == Catch::Approx(4.0F / 9.0F));
}

TEST_CASE(
    "the jitter repeats every eight frames and stays inside the pixel", "[taa]"
) {
    for (uint64 frame = 0; frame < gfx::halton_phase_count * 3; ++frame) {
        const vec2f now   = gfx::halton_jitter(frame);
        const vec2f again = gfx::halton_jitter(frame + gfx::halton_phase_count);
        CHECK(now.x == again.x);
        CHECK(now.y == again.y);
        CHECK(std::abs(now.x) < 0.5F);
        CHECK(std::abs(now.y) < 0.5F);
    }
}

TEST_CASE(
    "the jitter phases are distinct and centred", "[taa]"
) {
    vec2f sum{0.0F, 0.0F};
    std::set<std::pair<float32, float32>> seen;
    for (uint64 frame = 0; frame < gfx::halton_phase_count; ++frame) {
        const vec2f at = gfx::halton_jitter(frame);
        sum            = vec2f{sum.x + at.x, sum.y + at.y};
        seen.emplace(at.x, at.y);
    }
    CHECK(seen.size() == gfx::halton_phase_count);
    CHECK(std::abs(sum.x / static_cast<float32>(gfx::halton_phase_count)) < 0.1F);
    CHECK(std::abs(sum.y / static_cast<float32>(gfx::halton_phase_count)) < 0.1F);
}
