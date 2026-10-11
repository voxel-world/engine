export module vw.ui:layout;

import std;

import vw.core;

// см. docs/ui.md#сетка-и-масштаб
export namespace vw::ui {

struct rect final {
    vec2f low{0.0f, 0.0f};
    vec2f high{0.0f, 0.0f};

    [[nodiscard]] auto width() const -> float32 {
        return high.x - low.x;
    }

    [[nodiscard]] auto height() const -> float32 {
        return high.y - low.y;
    }

    [[nodiscard]] auto size() const -> vec2f {
        return {width(), height()};
    }

    [[nodiscard]] auto shrunk(float32 left, float32 top, float32 right, float32 bottom) const -> rect {
        return {{low.x + left, low.y + top}, {high.x - right, high.y - bottom}};
    }

    [[nodiscard]] auto operator==(const rect&) const -> bool = default;
};

enum class anchor : uint8 {
    top_left,
    top,
    top_right,
    left,
    centre,
    right,
    bottom_left,
    bottom,
    bottom_right,
};

struct screen final {
    static constexpr vec2f design{640.0f, 360.0f};

    vec2f extent{640.0f, 360.0f};
    int32 scale      = 1;
    int32 text_scale = 1;

    [[nodiscard]] static auto fit(vec2f extent) -> screen;

    [[nodiscard]] auto units(float32 count) const -> float32 {
        return count * static_cast<float32>(scale);
    }

    [[nodiscard]] auto size_in_units() const -> vec2f {
        return {extent.x / static_cast<float32>(scale), extent.y / static_cast<float32>(scale)};
    }

    [[nodiscard]] auto place(anchor at, vec2f size_units, vec2f offset_units = {0.0f, 0.0f}) const
        -> rect;

    [[nodiscard]] auto operator==(const screen&) const -> bool = default;
};

[[nodiscard]] auto place_in(const rect& within, anchor at, vec2f size, vec2f offset = {0.0f, 0.0f})
    -> rect;

}  // namespace vw::ui
