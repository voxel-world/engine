module vw.ui;

import std;
import vw.core;

namespace vw::ui {

auto screen::fit(
    vec2f extent
) -> screen {
    const float32 fits = std::min(extent.x / design.x, extent.y / design.y);
    screen made;
    made.extent     = extent;
    made.scale      = std::max(static_cast<int32>(std::floor(fits)), 1);
    made.text_scale = std::max(made.scale - 1, 1);
    return made;
}

auto screen::place(
    anchor at, vec2f size_units, vec2f offset_units
) const -> rect {
    const auto side = static_cast<float32>(scale);
    return place_in({{0.0f, 0.0f}, extent}, at, size_units * side, offset_units * side);
}

auto place_in(
    const rect& within, anchor at, vec2f size, vec2f offset
) -> rect {
    const auto column = std::to_underlying(at) % 3;
    const auto row    = std::to_underlying(at) / 3;

    const float32 spare_x = within.width() - size.x;
    const float32 spare_y = within.height() - size.y;
    const vec2f low{
        std::round(within.low.x + (spare_x * 0.5f * static_cast<float32>(column)) + offset.x),
        std::round(within.low.y + (spare_y * 0.5f * static_cast<float32>(row)) + offset.y),
    };
    return {low, {low.x + std::round(size.x), low.y + std::round(size.y)}};
}

}  // namespace vw::ui
