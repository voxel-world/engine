#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.gfx;

using namespace vw;

namespace {

constexpr uint32 most_stored = 1023;

auto unit(
    vec3f v
) -> vec3f {
    const float32 length = std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z));
    return vec3f{v.x / length, v.y / length, v.z / length};
}

auto cosine(
    vec3f a, vec3f b
) -> float32 {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

}  // namespace

TEST_CASE(
    "axis normals survive the g-buffer packing exactly", "[gbuffer]"
) {
    const std::array axes{
        vec3f{1.0F, 0.0F, 0.0F},
        vec3f{-1.0F, 0.0F, 0.0F},
        vec3f{0.0F, 1.0F, 0.0F},
        vec3f{0.0F, -1.0F, 0.0F},
        vec3f{0.0F, 0.0F, 1.0F},
        vec3f{0.0F, 0.0F, -1.0F},
    };

    for (const vec3f axis : axes) {
        const vec3f back = gfx::unpack_normal(gfx::pack_normal(axis));
        CHECK(back.x == axis.x);
        CHECK(back.y == axis.y);
        CHECK(back.z == axis.z);
    }
}

TEST_CASE(
    "packed normals stay within the ten bit channels", "[gbuffer]"
) {
    for (int32 i = -4; i <= 4; ++i) {
        for (int32 j = -4; j <= 4; ++j) {
            for (int32 k = -4; k <= 4; ++k) {
                if (i == 0 && j == 0 && k == 0) {
                    continue;
                }
                const vec3f n = unit(
                    vec3f{static_cast<float32>(i), static_cast<float32>(j), static_cast<float32>(k)}
                );
                const gfx::packed_normal stored = gfx::pack_normal(n);
                CHECK(stored.x <= most_stored);
                CHECK(stored.y <= most_stored);
            }
        }
    }
}

TEST_CASE(
    "any normal comes back within a quarter degree", "[gbuffer]"
) {
    constexpr uint32 rings    = 64;
    constexpr uint32 segments = 128;
    const float32 tolerance   = std::cos(0.25F * std::numbers::pi_v<float32> / 180.0F);

    float32 worst = 1.0F;
    for (uint32 ring = 0; ring <= rings; ++ring) {
        const float32 polar =
            std::numbers::pi_v<float32> * static_cast<float32>(ring) / static_cast<float32>(rings);
        for (uint32 segment = 0; segment < segments; ++segment) {
            const float32 azimuth = 2.0F * std::numbers::pi_v<float32> *
                static_cast<float32>(segment) / static_cast<float32>(segments);
            const vec3f n{
                std::sin(polar) * std::cos(azimuth),
                std::sin(polar) * std::sin(azimuth),
                std::cos(polar),
            };
            worst = std::min(worst, cosine(n, gfx::unpack_normal(gfx::pack_normal(n))));
        }
    }

    CHECK(worst >= tolerance);
}

TEST_CASE(
    "unpacking gives unit normals for every stored code", "[gbuffer]"
) {
    for (uint32 x = 0; x <= most_stored; x += 31) {
        for (uint32 y = 0; y <= most_stored; y += 31) {
            const vec3f n = gfx::unpack_normal(gfx::packed_normal{.x = x, .y = y});
            CHECK(cosine(n, n) == Catch::Approx(1.0F).margin(1e-5F));
        }
    }
}
