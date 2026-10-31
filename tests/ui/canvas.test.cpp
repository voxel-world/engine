#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.ui;

using namespace vw;

namespace {

constexpr std::string_view sheet_text = R"({
  "size": [64, 32],
  "regions": {
    "panel": { "rect": [0, 0, 24, 24], "border": [4, 5, 6, 7] },
    "bar":   { "rect": [24, 0, 24, 8], "border": [1, 1, 1, 1] },
    "fill":  { "rect": [24, 8, 8, 8] },
    "dot":   { "rect": [40, 8, 7, 7] }
  }
})";

auto sheet() -> ui::atlas {
    return *ui::atlas::parse(sheet_text);
}

}  // namespace

// см. docs/architecture/ui.md#интерфейс-игры
TEST_CASE("the screen grows its pixels by whole steps and text one step behind", "[ui][layout]") {
    CHECK(ui::screen::fit({1280.0F, 720.0F}).scale == 2);
    CHECK(ui::screen::fit({1920.0F, 1080.0F}).scale == 3);
    CHECK(ui::screen::fit({2560.0F, 1440.0F}).scale == 4);
    CHECK(ui::screen::fit({1919.0F, 1080.0F}).scale == 2);
    CHECK(ui::screen::fit({300.0F, 200.0F}).scale == 1);

}

TEST_CASE("a box is placed against the side or corner it is anchored to", "[ui][layout]") {
    const auto shown = ui::screen::fit({1920.0F, 1080.0F});

    const auto corner = shown.place(ui::anchor::top_left, {10.0F, 20.0F});
    CHECK(corner == ui::rect{{0.0F, 0.0F}, {30.0F, 60.0F}});

    const auto low = shown.place(ui::anchor::bottom, {100.0F, 20.0F}, {0.0F, -8.0F});
    CHECK(low.low.x == Catch::Approx(810.0F));
    CHECK(low.high.x == Catch::Approx(1110.0F));
    CHECK(low.high.y == Catch::Approx(1080.0F - 24.0F));
    CHECK(low.height() == Catch::Approx(60.0F));

    const auto middle = shown.place(ui::anchor::centre, {7.0F, 7.0F});
    CHECK(middle.width() == Catch::Approx(21.0F));
    CHECK(middle.low.x == std::round(middle.low.x));
    CHECK(middle.low.y == std::round(middle.low.y));

    const auto right = shown.place(ui::anchor::right, {10.0F, 10.0F});
    CHECK(right.high.x == Catch::Approx(1920.0F));
}

// см. docs/architecture/ui.md#интерфейс-игры
TEST_CASE("an atlas names its regions and their borders", "[ui][atlas]") {
    const auto made = ui::atlas::parse(sheet_text);
    REQUIRE(made.has_value());
    CHECK(made->size() == vec2i{64, 32});
    CHECK(made->regions().size() == 4);

    const auto* panel = made->find("panel");
    REQUIRE(panel != nullptr);
    CHECK(panel->at == vec2i{0, 0});
    CHECK(panel->size == vec2i{24, 24});
    CHECK(panel->border == ui::edges{4, 5, 6, 7});

    REQUIRE(made->find("dot") != nullptr);
    CHECK(made->find("dot")->border == ui::edges{});
    CHECK(made->find("nothing") == nullptr);
}

TEST_CASE("an atlas that does not hold together is refused with a reason", "[ui][atlas]") {
    CHECK_FALSE(ui::atlas::parse("not json").has_value());
    CHECK_FALSE(ui::atlas::parse(R"({"regions": {}})").has_value());
    CHECK_FALSE(ui::atlas::parse(R"({"size": [8, 8], "regions": {"a": {"rect": [4, 4, 8, 8]}}})").has_value());
    CHECK_FALSE(ui::atlas::parse(R"({"size": [8, 8], "regions": {"a": {"rect": [0, 0, 0, 8]}}})").has_value());
    CHECK_FALSE(
        ui::atlas::parse(R"({"size": [8, 8], "regions": {"a": {"rect": [0, 0, 8, 8], "border": [5, 0, 5, 0]}}})")
            .has_value()
    );
    CHECK(ui::atlas::parse(R"({"size": [8, 8], "regions": {}})").has_value());
}

// см. docs/architecture/ui.md#интерфейс-игры
TEST_CASE("a frame keeps its corners and stretches what lies between", "[ui][canvas]") {
    const auto atlas = sheet();
    const auto shown = ui::screen::fit({1280.0F, 720.0F});
    ui::canvas canvas;
    canvas.begin(atlas, shown);

    canvas.frame(*atlas.find("panel"), {{100.0F, 200.0F}, {300.0F, 320.0F}});
    const auto quads = canvas.quads();
    REQUIRE(quads.size() == 9);

    CHECK(quads[0].low == vec2f{100.0F, 200.0F});
    CHECK(quads[0].high == vec2f{108.0F, 210.0F});
    CHECK(quads[0].uv_high.x == Catch::Approx(4.0F / 64.0F));
    CHECK(quads[0].uv_high.y == Catch::Approx(5.0F / 32.0F));

    CHECK(quads[4].low == vec2f{108.0F, 210.0F});
    CHECK(quads[4].high == vec2f{288.0F, 306.0F});
    CHECK(quads[4].uv_low.x == Catch::Approx(4.0F / 64.0F));
    CHECK(quads[4].uv_high.x == Catch::Approx(18.0F / 64.0F));

    CHECK(quads[8].high == vec2f{300.0F, 320.0F});
    CHECK(quads[8].low == vec2f{288.0F, 306.0F});
    CHECK(quads[8].uv_high.y == Catch::Approx(24.0F / 32.0F));
}

TEST_CASE("a frame squeezed below its corners shrinks them instead of turning inside out", "[ui][canvas]") {
    const auto atlas = sheet();
    ui::canvas canvas;
    canvas.begin(atlas, ui::screen::fit({1280.0F, 720.0F}));

    canvas.frame(*atlas.find("panel"), {{0.0F, 0.0F}, {10.0F, 12.0F}});
    for (const auto& one : canvas.quads()) {
        CHECK(one.high.x > one.low.x);
        CHECK(one.high.y > one.low.y);
        CHECK(one.high.x <= 10.0F);
        CHECK(one.high.y <= 12.0F);
    }
}

// см. docs/architecture/ui.md#интерфейс-игры
TEST_CASE("a bar fills the share it is given, in whole interface pixels", "[ui][canvas]") {
    const auto atlas = sheet();
    const auto shown = ui::screen::fit({1920.0F, 1080.0F});
    const ui::rect into{{0.0F, 0.0F}, {306.0F, 24.0F}};
    const auto filled_to = [&](float32 share) {
        ui::canvas canvas;
        canvas.begin(atlas, shown);
        canvas.bar(*atlas.find("bar"), *atlas.find("fill"), into, share);
        return canvas.quads().size() > 9 ? canvas.quads().back().high.x : 0.0F;
    };

    CHECK(filled_to(1.0F) == Catch::Approx(303.0F));
    CHECK(filled_to(0.5F) == Catch::Approx(153.0F));
    CHECK(filled_to(0.0F) == 0.0F);
    CHECK(filled_to(2.0F) == Catch::Approx(303.0F));
    CHECK(filled_to(-1.0F) == 0.0F);
    CHECK(std::fmod(filled_to(0.37F) - 3.0F, 3.0F) == Catch::Approx(0.0F).margin(0.001F));
}

TEST_CASE("the bright tip of a fill runs ahead of it and hides under the frame at full", "[ui][canvas]") {
    const auto atlas = *ui::atlas::parse(R"({
      "size": [32, 16],
      "regions": {
        "bar":  { "rect": [0, 0, 8, 8], "border": [1, 1, 1, 1] },
        "fill": { "rect": [8, 0, 4, 6], "border": [0, 0, 1, 0] }
      }
    })");
    const ui::rect into{{0.0F, 0.0F}, {22.0F, 8.0F}};
    const auto fill_quads = [&](float32 share) {
        ui::canvas canvas;
        canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
        canvas.bar(*atlas.find("bar"), *atlas.find("fill"), into, share);
        std::vector<ui::quad> made;
        for (const ui::quad& one : canvas.quads()) {
            if (one.uv_low.x >= 8.0F / 32.0F) {
                made.push_back(one);
            }
        }
        return made;
    };

    const auto half = fill_quads(0.5F);
    REQUIRE(half.size() == 2);
    CHECK(half[0].high.x == 11.0F);
    CHECK(half[1].low.x == 11.0F);
    CHECK(half[1].high.x == 12.0F);
    CHECK(half[1].uv_low.x == Catch::Approx(11.0F / 32.0F));

    const auto nearly = fill_quads(0.95F);
    REQUIRE(nearly.size() == 2);
    CHECK(nearly[1].high.x == 21.0F);

    const auto full = fill_quads(1.0F);
    REQUIRE(full.size() == 1);
    CHECK(full[0].high.x == 21.0F);
    CHECK(full[0].uv_high.x == Catch::Approx(11.0F / 32.0F));
}

TEST_CASE("a stamp is the sprite at the size of the interface pixel", "[ui][canvas]") {
    const auto atlas = sheet();
    ui::canvas canvas;
    canvas.begin(atlas, ui::screen::fit({1920.0F, 1080.0F}));

    canvas.stamp(*atlas.find("dot"), {10.4F, 20.6F});
    REQUIRE(canvas.quads().size() == 1);
    CHECK(canvas.quads()[0].low == vec2f{10.0F, 21.0F});
    CHECK(canvas.quads()[0].high == vec2f{31.0F, 42.0F});

    canvas.begin(atlas, ui::screen::fit({1920.0F, 1080.0F}));
    CHECK(canvas.quads().empty());
}
