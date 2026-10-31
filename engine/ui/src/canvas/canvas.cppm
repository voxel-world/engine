export module vw.ui:canvas;

import std;

import vw.core;
import :layout;
import :atlas;
import :font;

// см. docs/architecture/ui.md#интерфейс-игры
export namespace vw::ui {

enum class sheet_kind : uint8 {
    atlas,
    glyphs,
    showcase,
};

struct quad final {
    vec2f low{0.0f, 0.0f};
    vec2f high{0.0f, 0.0f};
    vec2f uv_low{0.0f, 0.0f};
    vec2f uv_high{1.0f, 1.0f};
    color tint{255, 255, 255, 255};
    sheet_kind sheet = sheet_kind::atlas;
};

inline constexpr color plain_tint{255, 255, 255, 255};
inline constexpr color dark_outline{16, 14, 20, 255};

// см. docs/architecture/ui.md#текст
struct text_style final {
    color fill    = plain_tint;
    color outline = dark_outline;
    bool outlined = true;
    bool bold     = false;
    int32 scale   = 1;
};

class canvas final {
public:
    auto begin(const atlas& sheet, const screen& shown) -> void;

    [[nodiscard]] auto shown() const -> const screen& {
        return screen_;
    }

    auto sprite(const region& from, const rect& into, color tint = plain_tint) -> void;
    auto stamp(const region& from, vec2f low, color tint = plain_tint) -> void;
    auto frame(const region& from, const rect& into, color tint = plain_tint) -> void;
    // см. docs/architecture/ui.md#интерфейс-игры
    auto showcase(const rect& into, color tint = plain_tint) -> void;
    auto bar(
        const region& around, const region& fill, const rect& into, float32 share,
        color tint = plain_tint
    ) -> void;

    auto text(glyph_sheet& glyphs, std::string_view line, vec2f low, const text_style& style = {})
        -> void;
    [[nodiscard]] auto measure(const font& from, std::string_view line, const text_style& style = {}) const
        -> vec2f;

    [[nodiscard]] auto quads() const -> std::span<const quad> {
        return quads_;
    }

private:
    auto piece_(vec2i at, vec2i size, const rect& into, color tint) -> void;

    vec2f sheet_size_{1.0f, 1.0f};
    screen screen_;
    std::vector<quad> quads_;
};

}  // namespace vw::ui
