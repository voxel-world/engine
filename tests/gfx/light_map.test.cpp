#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.gfx;

using namespace vw;

namespace {

auto near(
    float32 a, float32 b
) -> bool {
    return std::abs(a - b) < 1.0e-5F;
}

}  // namespace

TEST_CASE(
    "the level at the eye blends smoothly between voxel centres", "[light_map]"
) {
    const auto ramp = [](vec3i at) -> std::optional<uint8> {
        return static_cast<uint8>(std::clamp(at.x, 0, 16));
    };
    CHECK(near(gfx::air_level_around({4.5F, 0.5F, 0.5F}, ramp), 4.0F / 16.0F));
    CHECK(near(gfx::air_level_around({5.0F, 0.5F, 0.5F}, ramp), 4.5F / 16.0F));
    CHECK(near(gfx::air_level_around({5.5F, 0.5F, 0.5F}, ramp), 5.0F / 16.0F));
}

TEST_CASE(
    "rock beside the eye does not darken its level", "[light_map]"
) {
    const auto walled = [](vec3i at) -> std::optional<uint8> {
        return at.x < 0 ? std::nullopt : std::optional<uint8>{uint8{16}};
    };
    CHECK(near(gfx::air_level_around({0.1F, -3.2F, 7.9F}, walled), 1.0F));
}

TEST_CASE(
    "an eye buried in rock reads open sky", "[light_map]"
) {
    const auto rock = [](vec3i) -> std::optional<uint8> { return std::nullopt; };
    CHECK(near(gfx::air_level_around({0.1F, 0.2F, 0.3F}, rock), 1.0F));
}
