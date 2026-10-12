module vw.ui;

import std;
import vw.core;

namespace vw::ui {

namespace {

constexpr color label_idle{226, 222, 208, 255};
constexpr color label_focused{250, 224, 136, 255};

auto holds(const rect& at, vec2f point) -> bool {
    return point.x >= at.low.x && point.x < at.high.x && point.y >= at.low.y && point.y < at.high.y;
}

}  // namespace

// см. docs/ui.md#меню
auto menu::begin(
    const menu_input& input
) -> void {
    input_ = input;
    index_ = 0;
    if (input.step != 0 && count_ > 0) {
        focus_ = ((focus_ + input.step) % count_ + count_) % count_;
    }
}

auto menu::item(
    const rect& at
) -> item_state {
    const int32 own   = index_++;
    const bool inside = holds(at, input_.pointer);
    const bool pressed  = input_.pointer_held && !was_held_;
    const bool released = !input_.pointer_held && was_held_;

    if (inside && (input_.pointer_moved || pressed)) {
        focus_ = own;
    }
    if (inside && pressed) {
        armed_ = own;
    }

    item_state made;
    made.focused = focus_ == own;
    made.held    = armed_ == own && input_.pointer_held && inside;
    made.chosen  = (released && inside && armed_ == own) || (input_.accept && focus_ == own);
    return made;
}

auto menu::end() -> void {
    count_ = index_;
    if (!input_.pointer_held) {
        armed_ = -1;
    }
    was_held_ = input_.pointer_held;
    focus_    = count_ > 0 ? std::clamp(focus_, 0, count_ - 1) : 0;
}

auto menu::reset() -> void {
    focus_    = 0;
    armed_    = -1;
    was_held_ = false;
}

auto draw_button(
    canvas& on, const atlas& sheet, glyph_sheet* glyphs, const rect& at, std::string_view label,
    const item_state& state, uint8 opacity
) -> void {
    const auto faded = [&](color tint) { return color{(tint.value & 0xFFFFFF00U) | opacity}; };
    const std::string_view look = state.held ? "button_down" : (state.focused ? "button_focus" : "button");
    if (const auto* plate = sheet.find(look)) {
        on.frame(*plate, at, faded(plain_tint));
    }
    if (glyphs == nullptr) {
        return;
    }
    const text_style style{
        .fill = faded(state.focused ? label_focused : label_idle), .outline = faded(dark_outline)
    };
    const vec2f size  = on.measure(glyphs->source(), label, style);
    const float32 sunk = state.held ? on.shown().units(1.0f) : 0.0f;
    on.text(*glyphs, label, place_in(at, anchor::centre, size, {0.0f, sunk}).low, style);
}

}  // namespace vw::ui
