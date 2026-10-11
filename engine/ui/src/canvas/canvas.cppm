export module vw.ui:canvas;

import std;

import vw.core;
import :layout;
import :atlas;

// см. docs/ui.md#холст
export namespace vw::ui {

struct quad final {
    vec2f low{0.0f, 0.0f};
    vec2f high{0.0f, 0.0f};
    vec2f uv_low{0.0f, 0.0f};
    vec2f uv_high{1.0f, 1.0f};
    color tint{255, 255, 255, 255};
};

inline constexpr color plain_tint{255, 255, 255, 255};

class canvas final {
public:
    auto begin(const atlas& sheet, const screen& shown) -> void;

    [[nodiscard]] auto shown() const -> const screen& {
        return screen_;
    }

    auto sprite(const region& from, const rect& into, color tint = plain_tint) -> void;
    auto stamp(const region& from, vec2f low, color tint = plain_tint) -> void;
    auto frame(const region& from, const rect& into, color tint = plain_tint) -> void;
    auto bar(
        const region& around, const region& fill, const rect& into, float32 share,
        color tint = plain_tint
    ) -> void;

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
