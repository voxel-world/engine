module vw.ui;

import std;
import vw.core;

namespace vw::ui {

auto canvas::begin(
    const atlas& sheet, const screen& shown
) -> void {
    sheet_size_ = {static_cast<float32>(sheet.size().x), static_cast<float32>(sheet.size().y)};
    screen_     = shown;
    quads_.clear();
}

auto canvas::piece_(
    vec2i at, vec2i size, const rect& into, color tint
) -> void {
    if (size.x <= 0 || size.y <= 0 || into.width() <= 0.0f || into.height() <= 0.0f) {
        return;
    }
    quads_.push_back({
        .low     = into.low,
        .high    = into.high,
        .uv_low  = {static_cast<float32>(at.x) / sheet_size_.x, static_cast<float32>(at.y) / sheet_size_.y},
        .uv_high = {
            static_cast<float32>(at.x + size.x) / sheet_size_.x,
            static_cast<float32>(at.y + size.y) / sheet_size_.y,
        },
        .tint = tint,
    });
}

auto canvas::sprite(
    const region& from, const rect& into, color tint
) -> void {
    piece_(from.at, from.size, into, tint);
}

auto canvas::stamp(
    const region& from, vec2f low, color tint
) -> void {
    const vec2f corner{std::round(low.x), std::round(low.y)};
    piece_(
        from.at, from.size,
        {
            corner,
            {
                corner.x + screen_.units(static_cast<float32>(from.size.x)),
                corner.y + screen_.units(static_cast<float32>(from.size.y)),
            },
        },
        tint
    );
}

// см. docs/ui.md#рамка-из-девяти-частей
auto canvas::frame(
    const region& from, const rect& into, color tint
) -> void {
    const edges& border = from.border;
    const auto fitted   = [&](int32 first, int32 second, float32 room) {
        const float32 wanted = screen_.units(static_cast<float32>(first + second));
        const float32 share  = wanted > room && wanted > 0.0f ? room / wanted : 1.0f;
        return std::pair{
            std::round(screen_.units(static_cast<float32>(first)) * share),
            std::round(screen_.units(static_cast<float32>(second)) * share),
        };
    };
    const auto [left, right] = fitted(border.left, border.right, into.width());
    const auto [top, bottom] = fitted(border.top, border.bottom, into.height());

    const std::array<float32, 4> xs{into.low.x, into.low.x + left, into.high.x - right, into.high.x};
    const std::array<float32, 4> ys{into.low.y, into.low.y + top, into.high.y - bottom, into.high.y};
    const std::array<int32, 4> us{0, border.left, from.size.x - border.right, from.size.x};
    const std::array<int32, 4> vs{0, border.top, from.size.y - border.bottom, from.size.y};

    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            piece_(
                {from.at.x + us[column], from.at.y + vs[row]},
                {us[column + 1] - us[column], vs[row + 1] - vs[row]},
                {{xs[column], ys[row]}, {xs[column + 1], ys[row + 1]}}, tint
            );
        }
    }
}

// см. docs/ui.md#полоса
auto canvas::bar(
    const region& around, const region& fill, const rect& into, float32 share, color tint
) -> void {
    frame(around, into);

    const rect inside = into.shrunk(
        screen_.units(static_cast<float32>(around.border.left)),
        screen_.units(static_cast<float32>(around.border.top)),
        screen_.units(static_cast<float32>(around.border.right)),
        screen_.units(static_cast<float32>(around.border.bottom))
    );
    const auto step     = static_cast<float32>(screen_.scale);
    const float32 full  = std::max(inside.width(), 0.0f);
    const float32 shown = std::round(full * std::clamp(share, 0.0f, 1.0f) / step) * step;
    if (shown <= 0.0f) {
        return;
    }
    frame(fill, {inside.low, {inside.low.x + std::min(shown, full), inside.high.y}}, tint);
}

}  // namespace vw::ui
