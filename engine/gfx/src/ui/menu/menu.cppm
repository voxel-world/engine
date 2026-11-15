export module vw.gfx:ui.menu;

import std;

import vw.core;
import :ui.layout;
import :ui.atlas;
import :ui.font;
import :ui.canvas;

export namespace vw::ui {

struct menu_input final {
    vec2f pointer{0.0f, 0.0f};
    bool pointer_moved = false;
    bool pointer_held  = false;
    int32 step         = 0;
    bool accept        = false;
    float32 drag_reach = 6.0f;
    float32 wheel      = 0.0f;
    bool alt_click     = false;
};

struct item_state final {
    bool focused = false;
    bool held    = false;
    bool chosen  = false;
    bool lifted  = false;
};

struct menu_drop final {
    int32 from = -1;
    int32 to   = -1;
};

class menu final {
public:
    auto begin(const menu_input& input) -> void;
    [[nodiscard]] auto item(const rect& at, bool movable = false) -> item_state;
    auto end() -> void;
    auto reset() -> void;

    [[nodiscard]] auto focused() const -> int32 {
        return focus_;
    }

    [[nodiscard]] auto lifted() const -> int32 {
        return lifting_ ? armed_ : -1;
    }

    [[nodiscard]] auto dropped() const -> std::optional<menu_drop> {
        return dropped_;
    }

    [[nodiscard]] auto by_pointer() const -> bool {
        return by_pointer_;
    }

private:
    menu_input input_;
    int32 focus_        = 0;
    int32 count_        = 0;
    int32 index_        = 0;
    int32 armed_        = -1;
    bool was_held_      = false;
    bool by_pointer_    = false;
    bool hovered_       = false;
    bool accepts_       = false;
    bool armed_movable_ = false;
    bool lifting_       = false;
    bool carried_       = false;
    int32 drop_to_      = -1;
    vec2f press_at_{0.0f, 0.0f};
    std::optional<menu_drop> dropped_;
};

auto draw_button(
    canvas& on,
    const atlas& sheet,
    glyph_sheet* glyphs,
    const rect& at,
    std::string_view label,
    const item_state& state,
    uint8 opacity = 255
) -> void;

}  // namespace vw::ui
