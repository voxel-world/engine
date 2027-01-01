#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.gfx;

using namespace vw;

namespace {

constexpr std::string_view palette_text = R"({"keys":[
    {"elevation":-10, "horizon":[0,0,1], "zenith":[0,0,0], "glow":[0,1,1], "band":[1,1,0], "stars":1},
    {"elevation":10, "horizon":[1,0,0], "zenith":[0,1,0], "glow":[1,0,0], "band":[1,0,1], "stars":0}
]})";

}  // namespace

TEST_CASE(
    "the shipped sky palette fades stars between night and day", "[sky][day-night]"
) {
    const auto palette =
        gfx::load_sky_palette(std::filesystem::path{VW_ASSET_DIR} / "data" / "sky.json");
    REQUIRE(palette.has_value());
    CHECK(gfx::sample_sky(*palette, -90.0F).stars > 0.0F);
    CHECK(gfx::sample_sky(*palette, 90.0F).stars == 0.0F);
}

TEST_CASE(
    "sky colours and stars interpolate by solar elevation and clamp at both ends",
    "[sky][day-night]"
) {
    const auto palette = gfx::parse_sky_palette(palette_text);
    REQUIRE(palette.has_value());
    REQUIRE(palette->keys.size() == 2);
    CHECK(gfx::sample_sky({}, 0.0F).stars == 0.0F);
    CHECK(gfx::sample_sky(*palette, -90.0F).elevation == -10.0F);
    CHECK(gfx::sample_sky(*palette, -10.0F).stars == 1.0F);
    CHECK(gfx::sample_sky(*palette, 10.0F).stars == 0.0F);
    CHECK(gfx::sample_sky(*palette, 90.0F).elevation == 10.0F);

    const auto sky = gfx::sample_sky(*palette, -5.0F);
    CHECK(sky.elevation == -5.0F);
    CHECK(sky.horizon.x == Catch::Approx(0.25F));
    CHECK(sky.horizon.y == 0.0F);
    CHECK(sky.horizon.z == Catch::Approx(0.75F));
    CHECK(sky.zenith.y == Catch::Approx(0.25F));
    CHECK(sky.glow.z == Catch::Approx(0.75F));
    CHECK(sky.band.x == 1.0F);
    CHECK(sky.band.z == Catch::Approx(0.25F));
    CHECK(sky.stars == Catch::Approx(0.75F));
}

TEST_CASE(
    "sky keys require ascending elevations and bounded colours and stars", "[sky][day-night]"
) {
    CHECK_FALSE(gfx::parse_sky_palette("{").has_value());
    CHECK_FALSE(gfx::parse_sky_palette(R"({"keys":[]})").has_value());
    for (const auto& [from, to] : {
             std::pair{"-10", "10"},
             std::pair{"-10", "11"},
             std::pair{"-10", "-91"},
             std::pair{"-10", "1e309"},
             std::pair{"[0,0,1]", "[0,1]"},
             std::pair{"[0,0,1]", "[0,0,-0.01]"},
             std::pair{"[0,1,1]", "[0,1.01,1]"},
             std::pair{"[1,1,0]", "[1,true,0]"},
             std::pair{"zenith", "unknown"},
             std::pair{R"("stars":1)", R"("stars":1.01)"},
         }) {
        CAPTURE(from, to);
        std::string text{palette_text};
        const auto start = text.find(from);
        REQUIRE(start != std::string::npos);
        text.replace(start, std::string_view{from}.size(), to);
        CHECK_FALSE(gfx::parse_sky_palette(text).has_value());
    }
}

TEST_CASE(
    "sky follows the key light and keeps the sunset after moonrise", "[sky][day-night]"
) {
    gfx::day_night_cycle cycle;
    CHECK_FALSE(cycle.sky().enabled);
    const auto path = std::filesystem::path{VW_ASSET_DIR} / "data" / "sky.json";
    REQUIRE(cycle.load_palette(path).has_value());
    cycle.set_time_of_day(0.7499F);
    const auto before = cycle.sky();
    CHECK(cycle.key_light().source == gfx::key_light::sun);
    CHECK(cycle.key_light().direction.x == -before.sun.x);
    cycle.set_time_of_day(0.7501F);
    const auto after = cycle.sky();
    CHECK(cycle.key_light().source == gfx::key_light::moon);
    CHECK(cycle.key_light().direction.x == -after.moon.x);
    CHECK(after.sun.y < 0.0F);
    CHECK(after.sun.x < 0.0F);
    CHECK(after.glow.x > after.horizon.x);
    CHECK(std::abs(before.glow.y - after.glow.y) < 0.01F);
    cycle.set_time_of_day(1.0F);
    CHECK(cycle.sky().stars > 0.0F);
    CHECK(cycle.sky().moon.y > 0.0F);
    CHECK_FALSE(cycle.load_palette(path / "missing").has_value());
    CHECK(cycle.sky().enabled);
    CHECK(cycle.sky().stars > 0.0F);
}

TEST_CASE(
    "pinned sky azimuth changes the light direction at constant elevation", "[sky][day-night]"
) {
    gfx::day_night_cycle cycle;
    REQUIRE(
        cycle.load_palette(std::filesystem::path{VW_ASSET_DIR} / "data" / "sky.json").has_value()
    );
    cycle.pin_sun(4.0F, 0.0F);
    const auto east = cycle.sky();
    CHECK_FALSE(cycle.is_running());
    CHECK(east.sun.x > 0.99F);
    CHECK(east.sun.z == 0.0F);
    cycle.pin_sun(4.0F, 90.0F);
    const auto north = cycle.sky();
    CHECK(north.sun.z == Catch::Approx(east.sun.x));
    CHECK(north.glow.y == east.glow.y);
    CHECK(cycle.key_light().direction.z == -north.sun.z);
    cycle.set_time_of_day(0.5F);
    CHECK(cycle.sky().sun.y > 0.9F);
    CHECK(cycle.sky().stars == 0.0F);
}

TEST_CASE(
    "sky push constants follow the lighting prefix in shader order", "[sky][lighting]"
) {
    const gfx::lighting_push push{
        .sky    = {1, 2, 3, 0},
        .extent = {1280U, 720U, 3U, 0U},
        .sun    = {4, 5, 6, 0.75F},
        .moon   = {7, 8, 9, 0.25F},
        .zenith = {10, 11, 12, 0},
        .glow   = {13, 14, 15, 0.5F},
        .band   = {16, 17, 18, 0},
    };
    const auto words = std::bit_cast<std::array<uint32, 28>>(push);
    CHECK(words[4] == 1280U);
    CHECK(words[6] == 3U);
    CHECK(std::bit_cast<float32>(words[11]) == 0.75F);
    CHECK(std::bit_cast<float32>(words[15]) == 0.25F);
    CHECK(std::bit_cast<float32>(words[23]) == 0.5F);
    for (uint32 i = 0; i < 5; ++i) {
        CHECK(std::bit_cast<float32>(words[8 + 4 * i]) == static_cast<float32>(4 + 3 * i));
    }
}
