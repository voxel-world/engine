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

// см. docs/architecture/ui.md#интерфейс-игры
auto menu::begin(
    const menu_input& input
) -> void {
    input_   = input;
    index_   = 0;
    hovered_ = false;
    accepts_ = input.accept;
    drop_to_ = -1;
    dropped_.reset();
    if (armed_ >= 0 && armed_movable_ && input.pointer_held && !lifting_) {
        const vec2f moved = input.pointer - press_at_;
        lifting_          = (moved.x * moved.x) + (moved.y * moved.y) > input.drag_reach * input.drag_reach;
    }
    if (input.pointer_moved) {
        by_pointer_ = true;
    }
    if (input.step != 0 || input.accept) {
        by_pointer_ = false;
        if (focus_ < 0) {
            focus_   = 0;
            accepts_ = false;
        } else if (input.step != 0 && count_ > 0) {
            focus_ = ((focus_ + input.step) % count_ + count_) % count_;
        }
    }
}

auto menu::item(
    const rect& at, bool movable
) -> item_state {
    const int32 own   = index_++;
    const bool inside = holds(at, input_.pointer);
    const bool pressed  = input_.pointer_held && !was_held_;
    const bool released = !input_.pointer_held && was_held_;

    if (inside && (by_pointer_ || pressed)) {
        focus_      = own;
        hovered_    = true;
        by_pointer_ = true;
    }
    if (inside && pressed && carried_) {
        drop_to_ = own;
    } else if (inside && pressed) {
        armed_         = own;
        armed_movable_ = movable;
        press_at_      = input_.pointer;
    }
    if (lifting_ && !carried_ && released && inside) {
        drop_to_ = own;
    }
    const bool clicked = released && inside && armed_ == own && !lifting_;
    if (clicked && armed_movable_) {
        lifting_ = true;
        carried_ = true;
    }

    item_state made;
    made.focused = focus_ == own && (inside || !by_pointer_);
    made.held    = armed_ == own && input_.pointer_held && inside && !lifting_;
    made.chosen  = (clicked && !armed_movable_) || (accepts_ && focus_ == own && !lifting_) ||
                  (input_.alt_click && inside && !lifting_);
    made.lifted  = lifting_ && armed_ == own;
    return made;
}

auto menu::end() -> void {
    count_ = index_;
    const bool pressed = input_.pointer_held && !was_held_;
    if (lifting_ && (carried_ ? pressed : !input_.pointer_held)) {
        if (armed_ >= 0 && armed_ != drop_to_) {
            dropped_ = menu_drop{.from = armed_, .to = drop_to_};
        }
        lifting_ = false;
        carried_ = false;
        armed_   = -1;
    }
    if (!input_.pointer_held && !carried_) {
        armed_ = -1;
    }
    was_held_ = input_.pointer_held;
    if (by_pointer_ && !hovered_) {
        focus_ = -1;
    } else {
        focus_ = count_ > 0 ? std::clamp(focus_, 0, count_ - 1) : 0;
    }
}

auto menu::reset() -> void {
    focus_      = 0;
    armed_      = -1;
    was_held_   = false;
    by_pointer_ = false;
    hovered_    = false;
    lifting_    = false;
    carried_    = false;
    drop_to_    = -1;
    dropped_.reset();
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
