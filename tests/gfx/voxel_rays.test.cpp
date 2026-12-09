#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.gfx;

using namespace vw;
using Catch::Approx;

namespace {

constexpr vec3i base_chunk{0, 0, 0};
constexpr float32 sun_reach = 384.0F;

template <typename Solid>
class shaped_world {
public:
    explicit shaped_world(
        Solid solid
    )
        : solid_(std::move(solid)) {}

    auto forget_level(
        int32 level
    ) -> void {
        forgotten_level_ = level;
    }

    auto forget_above(
        int32 y
    ) -> void {
        forgotten_above_ = y;
    }

    [[nodiscard]] auto brick_at(
        vec3i position, int32 level
    ) const -> std::optional<uint8> {
        if (level == forgotten_level_ || position.y >= forgotten_above_) {
            return std::nullopt;
        }

        const vec3i cell{position.x >> level, position.y >> level, position.z >> level};
        const vec3i brick{cell.x >> 1, cell.y >> 1, cell.z >> 1};

        uint8 bits = 0;
        for (int32 corner = 0; corner < 8; ++corner) {
            const vec3i member{
                (brick.x * 2) + (corner & 1),
                (brick.y * 2) + ((corner >> 1) & 1),
                (brick.z * 2) + ((corner >> 2) & 1),
            };
            if (holds_(member, level)) {
                bits |= static_cast<uint8>(1U << gfx::occupancy_brick_bit(member));
            }
        }
        return bits;
    }

    [[nodiscard]] auto trace(
        const gfx::voxel_ray& ray, const vec3f& direction, float32 reach
    ) const -> std::optional<float32> {
        return gfx::trace_voxel_ray(base_chunk, ray, direction, reach, [&](vec3i at, int32 level) {
            return brick_at(at, level);
        });
    }

private:
    [[nodiscard]] auto holds_(
        vec3i cell, int32 level
    ) const -> bool {
        const int32 span = 1 << level;
        for (int32 z = 0; z < span; ++z) {
            for (int32 y = 0; y < span; ++y) {
                for (int32 x = 0; x < span; ++x) {
                    if (solid_(
                            vec3i{(cell.x * span) + x, (cell.y * span) + y, (cell.z * span) + z}
                        )) {
                        return true;
                    }
                }
            }
        }
        return false;
    }

    Solid solid_;
    int32 forgotten_level_ = -1;
    int32 forgotten_above_ = std::numeric_limits<int32>::max();
};

[[nodiscard]] auto toward_sun(
    float32 elevation, float32 azimuth
) -> vec3f {
    return vec3f{
        std::cos(elevation) * std::cos(azimuth),
        std::sin(elevation),
        std::cos(elevation) * std::sin(azimuth),
    };
}

constexpr vec3f up{0.0F, 1.0F, 0.0F};

}  // namespace

TEST_CASE(
    "a sun ray from flat ground never hits the ground it starts on", "[rays]"
) {
    const shaped_world ground{[](vec3i at) { return at.y < 40; }};

    std::mt19937 noise{7};
    std::uniform_real_distribution<float32> unit{0.0F, 1.0F};

    for (int32 trial = 0; trial < 2000; ++trial) {
        const float32 error = (unit(noise) - 0.5F) * 0.02F;
        const vec3f on_face{
            100.0F + (unit(noise) * 20.0F), 40.0F + error, 100.0F + (unit(noise) * 20.0F)
        };
        const float32 eye = unit(noise) * 300.0F;
        const vec3f sun =
            toward_sun(0.05F + (unit(noise) * 1.4F), unit(noise) * gfx::voxel_ray_tau);

        const gfx::voxel_ray ray = gfx::voxel_ray_from(on_face, up, eye, 0);
        CHECK_FALSE(ground.trace(ray, sun, sun_reach).has_value());
    }
}

TEST_CASE(
    "a sun ray from a step top is blocked only by the riser in its way", "[rays]"
) {
    const shaped_world steps{[](vec3i at) { return at.y < 40 + std::max(at.x / 4, 0); }};

    for (int32 step = 2; step < 10; ++step) {
        for (int32 across = 0; across < 4; ++across) {
            const float32 x = static_cast<float32>((step * 4) + across) + 0.5F;
            const vec3f on_top{x, static_cast<float32>(40 + step), 50.5F};

            const gfx::voxel_ray ray = gfx::voxel_ray_from(on_top, up, 40.0F, 0);

            const vec3f downhill = toward_sun(0.2F, gfx::voxel_ray_tau * 0.5F);
            CHECK_FALSE(steps.trace(ray, downhill, sun_reach).has_value());

            const vec3f uphill                   = toward_sun(0.2F, 0.0F);
            const std::optional<float32> blocked = steps.trace(ray, uphill, sun_reach);
            REQUIRE(blocked.has_value());
            CHECK(*blocked <= (4.0F - static_cast<float32>(across)) / std::cos(0.2F) + 0.01F);
        }
    }
}

TEST_CASE(
    "a wall face lit from the side keeps its light", "[rays]"
) {
    const shaped_world wall{[](vec3i at) { return at.x < 60 && at.y < 80; }};
    const vec3f facing{1.0F, 0.0F, 0.0F};

    for (int32 height = 41; height < 79; ++height) {
        const vec3f on_wall{60.0F, static_cast<float32>(height) + 0.3F, 20.5F};
        const gfx::voxel_ray ray = gfx::voxel_ray_from(on_wall, facing, 60.0F, 0);
        CHECK_FALSE(
            wall.trace(ray, math::normalize(vec3f{1.0F, 0.1F, 0.3F}), sun_reach).has_value()
        );
    }
}

TEST_CASE(
    "a cave roof keeps the sun out", "[rays]"
) {
    const shaped_world cave{[](vec3i at) {
        const bool hollow = at.y >= 20 && at.y < 26 && at.x > 10 && at.x < 30;
        return at.y < 60 && !hollow;
    }};

    const vec3f floor{20.5F, 20.0F, 20.5F};
    const gfx::voxel_ray ray         = gfx::voxel_ray_from(floor, up, 30.0F, 0);
    const std::optional<float32> hit = cave.trace(ray, toward_sun(1.2F, 0.4F), sun_reach);
    REQUIRE(hit.has_value());
    CHECK(*hit < 7.0F);
}

TEST_CASE(
    "a ray leaving the fine level keeps stepping through the coarse ones", "[rays]"
) {
    shaped_world tower{[](vec3i at) { return at.x >= 200 && at.x < 216 && at.y < 300; }};
    tower.forget_level(0);

    const vec3f start{100.5F, 41.0F, 8.5F};
    const gfx::voxel_ray ray{.origin = start};
    const std::optional<float32> hit =
        tower.trace(ray, math::normalize(vec3f{1.0F, 0.2F, 0.0F}), sun_reach);
    REQUIRE(hit.has_value());
    CHECK(*hit < 110.0F);
}

TEST_CASE(
    "an unknown chunk on the way lets the light through", "[rays]"
) {
    shaped_world roof{[](vec3i at) { return at.y >= 70 && at.y < 80; }};
    roof.forget_above(64);

    const gfx::voxel_ray ray{.origin = vec3f{10.5F, 41.0F, 10.5F}};
    CHECK_FALSE(roof.trace(ray, up, sun_reach).has_value());
}

TEST_CASE(
    "a swaying surface does not shade itself", "[rays]"
) {
    const shaped_world leaf{[](vec3i at) { return at == vec3i{20, 40, 20}; }};

    const vec3f inside{20.5F, 40.4F, 20.5F};
    const gfx::voxel_ray still =
        gfx::voxel_ray_from(inside, up, 20.0F, gfx::voxel_ray_surface::off_grid);
    const gfx::voxel_ray swayed = gfx::voxel_ray_from(
        inside, up, 20.0F, gfx::voxel_ray_surface::off_grid | gfx::voxel_ray_surface::sways
    );

    CHECK(leaf.trace(still, up, sun_reach).has_value());
    CHECK_FALSE(leaf.trace(swayed, up, sun_reach).has_value());
}

TEST_CASE(
    "an off grid surface is lifted but never snapped", "[rays]"
) {
    const vec3f near_plane{3.2F, 10.03F, 4.7F};

    const gfx::voxel_ray snapped = gfx::voxel_ray_from(near_plane, up, 0.0F, 0);
    CHECK(snapped.origin.y == Approx(10.0F + gfx::voxel_ray_lift));

    const gfx::voxel_ray kept =
        gfx::voxel_ray_from(near_plane, up, 0.0F, gfx::voxel_ray_surface::off_grid);
    CHECK(kept.origin.y == Approx(10.03F + gfx::voxel_ray_lift));
}

TEST_CASE(
    "disc directions stay inside the disc and cosine ones above the surface", "[rays]"
) {
    const vec3f axis       = math::normalize(vec3f{0.3F, 0.8F, -0.5F});
    const float32 radius   = 0.0175F;
    const float32 boundary = std::cos(radius);

    for (int32 y = 0; y < 16; ++y) {
        for (int32 x = 0; x < 16; ++x) {
            const vec2f xi{
                (static_cast<float32>(x) + 0.5F) / 16.0F, (static_cast<float32>(y) + 0.5F) / 16.0F
            };

            const vec3f disc = gfx::disc_direction(axis, boundary, xi);
            CHECK(math::length(disc) == Approx(1.0F).margin(1.0e-4F));
            CHECK(math::dot(disc, axis) >= boundary - 1.0e-5F);

            const vec3f bounce = gfx::cosine_direction(axis, xi);
            CHECK(math::length(bounce) == Approx(1.0F).margin(1.0e-4F));
            CHECK(math::dot(bounce, axis) >= 0.0F);
        }
    }
}

TEST_CASE(
    "the ray zone fades out at the edge of the fine window", "[rays]"
) {
    const vec3f eye{500.0F, 200.0F, 500.0F};

    CHECK(gfx::voxel_ray_zone(eye, eye) == Approx(1.0F));
    CHECK(gfx::voxel_ray_zone(vec3f{500.0F + 384.0F, 200.0F, 500.0F}, eye) == Approx(1.0F));
    CHECK(gfx::voxel_ray_zone(vec3f{500.0F + 400.0F, 200.0F, 500.0F}, eye) == Approx(0.5F));
    CHECK(gfx::voxel_ray_zone(vec3f{500.0F, 200.0F + 460.0F, 500.0F}, eye) == Approx(1.0F));
    CHECK(gfx::voxel_ray_zone(vec3f{500.0F, 200.0F - 472.0F, 500.0F}, eye) == Approx(0.5F));
    CHECK(gfx::voxel_ray_zone(vec3f{500.0F, 200.0F + 486.0F, 500.0F}, eye) == Approx(0.0F));
}

TEST_CASE(
    "sun rays trace one pixel of each pair in a checkerboard that flips every frame", "[rays]"
) {
    const vec2<uint32> pairs = gfx::sun_pairs_of(vec2<uint32>{9, 7});
    CHECK(pairs.x == 5);
    CHECK(pairs.y == 7);

    for (uint32 frame = 0; frame < 4; ++frame) {
        for (int32 row = 0; row < 4; ++row) {
            const uint32 side = gfx::sun_traced_side(row, frame);
            CHECK(side < 2);
            CHECK(gfx::sun_traced_side(row + 1, frame) != side);
            CHECK(gfx::sun_traced_side(row, frame + 1) != side);
        }
    }
}

TEST_CASE(
    "ambient rays visit every pixel of a two by two block in four frames", "[rays]"
) {
    const vec2<uint32> extent{9, 7};
    const vec2<uint32> cells = gfx::ambient_extent_of(extent);
    CHECK(cells.x == 5);
    CHECK(cells.y == 4);

    std::set<std::pair<int32, int32>> seen;
    for (uint32 frame = 0; frame < 4; ++frame) {
        const vec2i pixel = gfx::ambient_pixel_of(vec2i{1, 2}, frame, extent);
        seen.insert({pixel.x, pixel.y});
    }
    CHECK(seen.size() == 4);

    const vec2i clamped = gfx::ambient_pixel_of(vec2i{4, 3}, 1, extent);
    CHECK(clamped.x == 8);
    CHECK(clamped.y == 6);
}

TEST_CASE(
    "default rays trace the sun and leave ambient occlusion to voxel corners", "[rays]"
) {
    const gfx::ray_settings settings;
    const gfx::ray_frame steady{.key_light_lit = true};
    CHECK((gfx::voxel_rays_flags(settings, steady) & gfx::ray_flags::sun) != 0);
    CHECK((gfx::voxel_rays_flags(settings, steady) & gfx::ray_flags::ambient) == 0);
}

TEST_CASE(
    "a dark key light idles the sun and a turned one restarts its history", "[rays]"
) {
    gfx::ray_settings settings;

    const gfx::ray_frame steady{.key_light_lit = true};
    CHECK((gfx::voxel_rays_flags(settings, steady) & gfx::ray_flags::sun) != 0);
    CHECK((gfx::voxel_rays_flags(settings, steady) & gfx::ray_flags::sun_idle) == 0);
    CHECK((gfx::voxel_rays_flags(settings, steady) & gfx::ray_flags::sun_fresh) == 0);

    const gfx::ray_frame dark{.key_light_lit = false, .sun_turned = true};
    CHECK((gfx::voxel_rays_flags(settings, dark) & gfx::ray_flags::sun_idle) != 0);
    CHECK((gfx::voxel_rays_flags(settings, dark) & gfx::ray_flags::sun_fresh) == 0);

    const gfx::ray_frame turned{.key_light_lit = true, .sun_turned = true};
    CHECK((gfx::voxel_rays_flags(settings, turned) & gfx::ray_flags::sun_fresh) != 0);

    settings.sun_shadows = false;
    CHECK(
        (gfx::voxel_rays_flags(settings, turned) &
         (gfx::ray_flags::sun | gfx::ray_flags::sun_idle | gfx::ray_flags::sun_fresh)) == 0
    );
}

TEST_CASE(
    "the key light counts as jumped when it was never traced or turned past the limit", "[rays]"
) {
    const vec3f east  = math::normalize(vec3f{1.0F, 0.0F, 0.1F});
    const vec3f west  = math::normalize(vec3f{-1.0F, 0.0F, 0.1F});
    const vec3f risen = math::normalize(vec3f{std::cos(0.002F), std::sin(0.002F), 0.1F});

    CHECK(gfx::key_light_jumped(std::nullopt, east));
    CHECK_FALSE(gfx::key_light_jumped(east, east));
    CHECK_FALSE(gfx::key_light_jumped(east, risen));
    CHECK(gfx::key_light_jumped(west, east));
}

TEST_CASE(
    "the ray push carries the frame, flags, light and reaches", "[rays]"
) {
    gfx::ray_settings settings;
    settings.ambient_rays   = true;
    settings.history_frames = 1000;

    const gfx::ray_frame frame{
        .toward_light = vec3f{0.0F, 1.0F, 0.0F}, .key_light_lit = false, .fresh = true, .frame = 9
    };
    const gfx::voxel_rays_push push =
        gfx::voxel_rays_push_of(settings, frame, vec2<uint32>{640, 360});

    CHECK(push.extent.x == 640);
    CHECK(push.extent.y == 360);
    CHECK(push.extent.z == 9);
    CHECK(
        push.extent.w ==
        (gfx::ray_flags::sun | gfx::ray_flags::sun_idle | gfx::ray_flags::ambient |
         gfx::ray_flags::fresh)
    );
    CHECK(push.light.w == Approx(std::cos(settings.sun_disc_radius)));
    CHECK(push.reach.x == Approx(settings.sun_reach));
    CHECK(push.reach.y == Approx(settings.ao_reach));
    CHECK(push.reach.z == Approx(static_cast<float32>(gfx::most_history_frames)));
    CHECK(push.reach.w == Approx(2.0F * std::tan(settings.sun_disc_radius)));
}

TEST_CASE(
    "the key light fades to nothing at the horizon from both sides", "[day-night]"
) {
    gfx::day_night_cycle cycle;

    const auto brightest = [&](float32 time) {
        cycle.set_time_of_day(time);
        const vec3f radiance = gfx::directional_radiance(cycle.key_light());
        return std::max({radiance.x, radiance.y, radiance.z});
    };

    CHECK(brightest(0.5F) > 0.5F);
    CHECK(brightest(0.0F) > 0.05F);
    CHECK(brightest(0.25F) < 1.0e-3F);
    CHECK(brightest(0.75F) < 1.0e-3F);

    float32 before = brightest(0.0F);
    for (int32 step = 1; step <= 2000; ++step) {
        const float32 now = brightest(static_cast<float32>(step) / 2000.0F);
        CHECK(std::abs(now - before) < 0.05F);
        before = now;
    }
}

TEST_CASE(
    "at night the moon shines from above the horizon", "[day-night]"
) {
    gfx::day_night_cycle cycle;

    for (const float32 time : {0.85F, 0.95F, 0.05F, 0.15F}) {
        cycle.set_time_of_day(time);
        const gfx::directional_light_settings light = cycle.key_light();
        CHECK(light.source == gfx::key_light::moon);
        CHECK(light.direction.y < 0.0F);
    }

    cycle.set_time_of_day(0.5F);
    CHECK(cycle.key_light().source == gfx::key_light::sun);
    CHECK(cycle.key_light().direction.y < 0.0F);
}

TEST_CASE(
    "sun radiance keeps the old day and twilight shaping", "[day-night]"
) {
    gfx::directional_light_settings light;
    light.color     = vec3f{1.0F, 0.9F, 0.8F};
    light.intensity = 2.0F;

    light.direction  = vec3f{0.0F, -0.5F, 0.0F};
    const vec3f noon = gfx::directional_radiance(light);
    CHECK(noon.x == Approx(2.0F));
    CHECK(noon.y == Approx(1.8F));

    light.direction  = vec3f{0.0F, -0.1F, 0.0F};
    const vec3f dusk = gfx::directional_radiance(light);
    CHECK(dusk.x == Approx(2.0F * 0.3F * 0.5F));
    CHECK(dusk.y == Approx(2.0F * 0.3F * 0.5F * 0.5F));
    CHECK(dusk.z == Approx(2.0F * 0.3F * 0.5F * 0.2F));
}
