export module vw.ui:menu;

import std;

import vw.core;
import :layout;
import :atlas;
import :font;
import :canvas;

// см. docs/ui.md#меню
export namespace vw::ui {

struct menu_input final {
    vec2f pointer{0.0f, 0.0f};
    bool pointer_moved = false;
    bool pointer_held  = false;
    int32 step         = 0;
    bool accept        = false;
};

struct item_state final {
    bool focused = false;
    bool held    = false;
    bool chosen  = false;
};

class menu final {
public:
    auto begin(const menu_input& input) -> void;
    [[nodiscard]] auto item(const rect& at) -> item_state;
    auto end() -> void;
    auto reset() -> void;

    [[nodiscard]] auto focused() const -> int32 {
        return focus_;
    }

private:
    menu_input input_;
    int32 focus_   = 0;
    int32 count_   = 0;
    int32 index_   = 0;
    int32 armed_   = -1;
    bool was_held_ = false;
    bool by_pointer_ = false;
    bool hovered_    = false;
    bool accepts_    = false;
};

auto draw_button(
    canvas& on, const atlas& sheet, glyph_sheet* glyphs, const rect& at, std::string_view label,
    const item_state& state, uint8 opacity = 255
) -> void;

}  // namespace vw::ui
