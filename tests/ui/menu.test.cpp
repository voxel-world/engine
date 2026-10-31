#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.ui;

using namespace vw;

namespace {

constexpr std::array<ui::rect, 3> rows{{
    {{0.0F, 0.0F}, {100.0F, 20.0F}},
    {{0.0F, 30.0F}, {100.0F, 50.0F}},
    {{0.0F, 60.0F}, {100.0F, 80.0F}},
}};

auto pass(ui::menu& buttons, const ui::menu_input& input) -> std::array<ui::item_state, 3> {
    std::array<ui::item_state, 3> made;
    buttons.begin(input);
    for (std::size_t at = 0; at < rows.size(); ++at) {
        made[at] = buttons.item(rows[at]);
    }
    buttons.end();
    return made;
}

auto carry(ui::menu& buttons, const ui::menu_input& input) -> std::array<ui::item_state, 3> {
    std::array<ui::item_state, 3> made;
    buttons.begin(input);
    for (std::size_t at = 0; at < rows.size(); ++at) {
        made[at] = buttons.item(rows[at], at != 1);
    }
    buttons.end();
    return made;
}

constexpr vec2f nowhere{500.0F, 500.0F};

}  // namespace

// см. docs/architecture/ui.md#интерфейс-игры
TEST_CASE("keys walk the focus through the items and wrap at the ends", "[ui][menu]") {
    ui::menu buttons;
    auto seen = pass(buttons, {.pointer = nowhere});
    CHECK(seen[0].focused);
    CHECK_FALSE(seen[1].focused);

    seen = pass(buttons, {.pointer = nowhere, .step = 1});
    CHECK(seen[1].focused);
    CHECK(buttons.focused() == 1);

    seen = pass(buttons, {.pointer = nowhere, .step = 2});
    CHECK(seen[0].focused);

    seen = pass(buttons, {.pointer = nowhere, .step = -1});
    CHECK(seen[2].focused);

    seen = pass(buttons, {.pointer = nowhere, .accept = true});
    CHECK(seen[2].chosen);
    CHECK_FALSE(seen[0].chosen);
}

TEST_CASE("the pointer takes the focus when it moves over an item, not when it rests there", "[ui][menu]") {
    ui::menu buttons;
    static_cast<void>(pass(buttons, {.pointer = {50.0F, 40.0F}, .pointer_moved = true}));
    CHECK(buttons.focused() == 1);

    static_cast<void>(pass(buttons, {.pointer = {50.0F, 40.0F}, .step = 1}));
    CHECK(buttons.focused() == 2);

    static_cast<void>(pass(buttons, {.pointer = {50.0F, 40.0F}}));
    CHECK(buttons.focused() == 2);
}

TEST_CASE("a click chooses the item it was pressed and released on", "[ui][menu]") {
    ui::menu buttons;
    auto seen = pass(buttons, {.pointer = {50.0F, 70.0F}, .pointer_held = true});
    CHECK(seen[2].held);
    CHECK(seen[2].focused);
    CHECK_FALSE(seen[2].chosen);

    seen = pass(buttons, {.pointer = {50.0F, 70.0F}});
    CHECK(seen[2].chosen);
    CHECK_FALSE(seen[2].held);

    static_cast<void>(pass(buttons, {.pointer = {50.0F, 70.0F}, .pointer_held = true}));
    seen = pass(buttons, {.pointer = {50.0F, 10.0F}, .pointer_held = true});
    CHECK_FALSE(seen[2].held);
    CHECK_FALSE(seen[0].held);
    seen = pass(buttons, {.pointer = {50.0F, 10.0F}});
    CHECK_FALSE(seen[0].chosen);
    CHECK_FALSE(seen[2].chosen);

    static_cast<void>(pass(buttons, {.pointer = nowhere, .pointer_held = true}));
    seen = pass(buttons, {.pointer = {50.0F, 10.0F}});
    CHECK_FALSE(seen[0].chosen);
}

// см. docs/architecture/ui.md#интерфейс-игры
TEST_CASE("an item pressed and led away is lifted and dropped where it is let go", "[ui][menu]") {
    ui::menu buttons;
    static_cast<void>(carry(buttons, {.pointer = {50.0F, 10.0F}, .pointer_held = true}));
    auto seen = carry(buttons, {.pointer = {52.0F, 12.0F}, .pointer_held = true});
    CHECK_FALSE(seen[0].lifted);
    CHECK(buttons.lifted() == -1);

    seen = carry(buttons, {.pointer = {50.0F, 70.0F}, .pointer_held = true});
    CHECK(seen[0].lifted);
    CHECK(buttons.lifted() == 0);
    CHECK_FALSE(seen[2].held);

    seen = carry(buttons, {.pointer = {50.0F, 70.0F}});
    CHECK_FALSE(seen[0].chosen);
    CHECK_FALSE(seen[2].chosen);
    REQUIRE(buttons.dropped().has_value());
    CHECK(buttons.dropped()->from == 0);
    CHECK(buttons.dropped()->to == 2);
    CHECK(buttons.lifted() == -1);

    static_cast<void>(carry(buttons, {.pointer = {50.0F, 70.0F}}));
    CHECK_FALSE(buttons.dropped().has_value());
}

TEST_CASE("an item let go outside every item is dropped nowhere, and a fixed one is never lifted", "[ui][menu]") {
    ui::menu buttons;
    static_cast<void>(carry(buttons, {.pointer = {50.0F, 70.0F}, .pointer_held = true}));
    static_cast<void>(carry(buttons, {.pointer = nowhere, .pointer_held = true}));
    static_cast<void>(carry(buttons, {.pointer = nowhere}));
    REQUIRE(buttons.dropped().has_value());
    CHECK(buttons.dropped()->from == 2);
    CHECK(buttons.dropped()->to == -1);

    static_cast<void>(carry(buttons, {.pointer = {50.0F, 40.0F}, .pointer_held = true}));
    const auto seen = carry(buttons, {.pointer = nowhere, .pointer_held = true});
    CHECK_FALSE(seen[1].lifted);
    static_cast<void>(carry(buttons, {.pointer = nowhere}));
    CHECK_FALSE(buttons.dropped().has_value());
}

TEST_CASE("a click lifts a movable item, and the next click puts it down", "[ui][menu]") {
    ui::menu buttons;
    static_cast<void>(carry(buttons, {.pointer = {50.0F, 10.0F}, .pointer_held = true}));
    auto seen = carry(buttons, {.pointer = {50.0F, 10.0F}});
    CHECK_FALSE(seen[0].chosen);
    CHECK(seen[0].lifted);

    seen = carry(buttons, {.pointer = {50.0F, 70.0F}, .pointer_moved = true});
    CHECK(seen[0].lifted);
    CHECK(buttons.lifted() == 0);
    CHECK_FALSE(buttons.dropped().has_value());

    static_cast<void>(carry(buttons, {.pointer = {50.0F, 70.0F}, .pointer_held = true}));
    REQUIRE(buttons.dropped().has_value());
    CHECK(buttons.dropped()->from == 0);
    CHECK(buttons.dropped()->to == 2);
    CHECK(buttons.lifted() == -1);
    seen = carry(buttons, {.pointer = {50.0F, 70.0F}});
    CHECK_FALSE(seen[2].chosen);
    CHECK_FALSE(seen[2].lifted);

    static_cast<void>(carry(buttons, {.pointer = {50.0F, 40.0F}, .pointer_held = true}));
    seen = carry(buttons, {.pointer = {50.0F, 40.0F}});
    CHECK(seen[1].chosen);
    CHECK_FALSE(seen[1].lifted);

    static_cast<void>(carry(buttons, {.pointer = {50.0F, 10.0F}, .pointer_held = true}));
    static_cast<void>(carry(buttons, {.pointer = {50.0F, 10.0F}}));
    static_cast<void>(carry(buttons, {.pointer = nowhere, .pointer_held = true}));
    REQUIRE(buttons.dropped().has_value());
    CHECK(buttons.dropped()->to == -1);
}

TEST_CASE("a right click chooses the item under the pointer, movable or not", "[ui][menu]") {
    ui::menu buttons;
    auto seen = carry(buttons, {.pointer = {50.0F, 10.0F}, .pointer_moved = true, .alt_click = true});
    CHECK(seen[0].chosen);
    CHECK_FALSE(seen[0].lifted);
    seen = carry(buttons, {.pointer = nowhere, .alt_click = true});
    CHECK_FALSE(seen[0].chosen);
    CHECK_FALSE(seen[1].chosen);
}

TEST_CASE("under the pointer only the item beneath it is focused", "[ui][menu]") {
    ui::menu buttons;
    static_cast<void>(pass(buttons, {.pointer = {50.0F, 40.0F}, .pointer_moved = true}));
    auto seen = pass(buttons, {.pointer = {50.0F, 25.0F}, .pointer_moved = true});
    CHECK_FALSE(seen[1].focused);
    CHECK(buttons.by_pointer());

    seen = pass(buttons, {.pointer = {50.0F, 25.0F}, .step = 1});
    CHECK_FALSE(buttons.by_pointer());
    CHECK(seen[0].focused);
}

TEST_CASE("a button is its plate by state with the label in the middle", "[ui][menu]") {
    const auto atlas = *ui::atlas::parse(R"({
      "size": [64, 16],
      "regions": {
        "button":       { "rect": [0, 0, 8, 8] },
        "button_focus": { "rect": [8, 0, 8, 8] },
        "button_down":  { "rect": [16, 0, 8, 8] }
      }
    })");
    const auto plate_at = [&](const ui::item_state& state) {
        ui::canvas canvas;
        canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
        ui::draw_button(canvas, atlas, nullptr, rows[0], "go", state);
        REQUIRE(canvas.quads().size() == 1);
        return canvas.quads()[0].uv_low.x * 64.0F;
    };
    CHECK(plate_at({}) == 0.0F);
    CHECK(plate_at({.focused = true}) == 8.0F);
    CHECK(plate_at({.focused = true, .held = true}) == 16.0F);
}

TEST_CASE("the focus leaves with the pointer, and a key brings it back to the first item", "[ui][menu]") {
    ui::menu buttons;
    auto seen = pass(buttons, {.pointer = {50.0F, 40.0F}, .pointer_moved = true});
    seen      = pass(buttons, {.pointer = {50.0F, 40.0F}});
    CHECK(seen[1].focused);

    seen = pass(buttons, {.pointer = nowhere, .pointer_moved = true});
    seen = pass(buttons, {.pointer = nowhere});
    CHECK(buttons.focused() == -1);
    CHECK_FALSE(seen[0].focused);
    CHECK_FALSE(seen[1].focused);
    CHECK_FALSE(seen[2].focused);

    seen = pass(buttons, {.pointer = nowhere, .accept = true});
    CHECK(seen[0].focused);
    CHECK_FALSE(seen[0].chosen);

    seen = pass(buttons, {.pointer = nowhere, .accept = true});
    CHECK(seen[0].chosen);

    seen = pass(buttons, {.pointer = nowhere, .pointer_moved = true});
    seen = pass(buttons, {.pointer = nowhere, .step = 1});
    CHECK(seen[0].focused);
}
