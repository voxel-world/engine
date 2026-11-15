module vw.gfx;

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
        .low  = into.low,
        .high = into.high,
        .uv_low =
            {static_cast<float32>(at.x) / sheet_size_.x,
             static_cast<float32>(at.y) / sheet_size_.y},
        .uv_high =
            {
                static_cast<float32>(at.x + size.x) / sheet_size_.x,
                static_cast<float32>(at.y + size.y) / sheet_size_.y,
            },
        .tint = tint,
    });
}

auto canvas::showcase(
    const rect& into, color tint
) -> void {
    const vec2f whole = shown().extent;
    if (whole.x <= 0.0f || whole.y <= 0.0f || into.width() <= 0.0f || into.height() <= 0.0f) {
        return;
    }
    quads_.push_back({
        .low     = into.low,
        .high    = into.high,
        .uv_low  = {into.low.x / whole.x, into.low.y / whole.y},
        .uv_high = {into.high.x / whole.x, into.high.y / whole.y},
        .tint    = tint,
        .sheet   = sheet_kind::showcase,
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
        from.at,
        from.size,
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

    const std::array<float32, 4> xs{
        into.low.x, into.low.x + left, into.high.x - right, into.high.x
    };
    const std::array<float32, 4> ys{
        into.low.y, into.low.y + top, into.high.y - bottom, into.high.y
    };
    const std::array<int32, 4> us{0, border.left, from.size.x - border.right, from.size.x};
    const std::array<int32, 4> vs{0, border.top, from.size.y - border.bottom, from.size.y};

    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            piece_(
                {from.at.x + us[column], from.at.y + vs[row]},
                {us[column + 1] - us[column], vs[row + 1] - vs[row]},
                {{xs[column], ys[row]}, {xs[column + 1], ys[row + 1]}},
                tint
            );
        }
    }
}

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
    const float32 tip = screen_.units(static_cast<float32>(fill.border.right));
    if (shown + tip <= full) {
        frame(fill, {inside.low, {inside.low.x + shown + tip, inside.high.y}}, tint);
        return;
    }
    region body = fill;
    body.size.x -= fill.border.right;
    body.border.right = 0;
    frame(body, {inside.low, {inside.low.x + std::min(shown, full), inside.high.y}}, tint);
}

auto canvas::measure(
    const font& from, std::string_view line, const text_style& style
) const -> vec2f {
    const float32 pixel = screen_.units(static_cast<float32>(std::max(style.scale, 1)));
    const int32 thicker = style.bold ? 1 : 0;

    int32 widest = 0;
    int32 run    = 0;
    int32 lines  = 1;
    for (std::size_t at = 0; at < line.size();) {
        const char32_t code = decode_utf8(line, at);
        if (code == U'\n') {
            widest = std::max(widest, run);
            run    = 0;
            ++lines;
            continue;
        }
        const auto shape = from.find_or_missing(code);
        run += (shape ? shape->advance : 0) + thicker;
    }
    widest = std::max(widest, run);

    const int32 margin = glyph_sheet::margin * 2;
    return {
        static_cast<float32>(widest + margin) * pixel,
        static_cast<float32>(lines * (from.line_height() + margin)) * pixel,
    };
}

auto canvas::text(
    glyph_sheet& glyphs, std::string_view line, vec2f low, const text_style& style
) -> void {
    const float32 pixel = screen_.units(static_cast<float32>(std::max(style.scale, 1)));
    const auto sheet    = static_cast<float32>(glyph_sheet::side);
    const float32 height =
        static_cast<float32>(glyphs.source().line_height() + (glyph_sheet::margin * 2)) * pixel;
    const vec2f start{std::round(low.x), std::round(low.y)};

    const auto pass = [&](bool outline) {
        vec2f pen = start;
        for (std::size_t at = 0; at < line.size();) {
            const char32_t code = decode_utf8(line, at);
            if (code == U'\n') {
                pen = {start.x, pen.y + height};
                continue;
            }
            const auto cells      = glyphs.cells_of(code);
            const sheet_cell& one = outline ? cells.outline : cells.fill;
            const int32 copies    = style.bold ? 2 : 1;
            for (int32 copy = 0; copy < copies && one.size.x > 0; ++copy) {
                const float32 left = pen.x + (static_cast<float32>(copy + one.offset.x) * pixel);
                const float32 top  = pen.y + (static_cast<float32>(one.offset.y) * pixel);
                quads_.push_back({
                    .low = {left, top},
                    .high =
                        {
                            left + (static_cast<float32>(one.size.x) * pixel),
                            top + (static_cast<float32>(one.size.y) * pixel),
                        },
                    .uv_low =
                        {static_cast<float32>(one.at.x) / sheet,
                         static_cast<float32>(one.at.y) / sheet},
                    .uv_high =
                        {
                            static_cast<float32>(one.at.x + one.size.x) / sheet,
                            static_cast<float32>(one.at.y + one.size.y) / sheet,
                        },
                    .tint  = outline ? style.outline : style.fill,
                    .sheet = sheet_kind::glyphs,
                });
            }
            pen.x += static_cast<float32>(one.advance + (style.bold ? 1 : 0)) * pixel;
        }
    };

    if (style.outlined) {
        pass(true);
    }
    pass(false);
}

}  // namespace vw::ui
