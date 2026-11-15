module vw.gfx;

import std;
import vw.core;

namespace vw::ui {

namespace {

constexpr std::size_t plane_size   = 0x10000;
constexpr std::size_t narrow_chars = 32;
constexpr std::size_t wide_chars   = 64;

auto hex_digit(
    char symbol
) -> int32 {
    if (symbol >= '0' && symbol <= '9') {
        return symbol - '0';
    }
    if (symbol >= 'A' && symbol <= 'F') {
        return symbol - 'A' + 10;
    }
    if (symbol >= 'a' && symbol <= 'f') {
        return symbol - 'a' + 10;
    }
    return -1;
}

auto next_line(
    std::string_view& text
) -> std::string_view {
    const std::size_t end = text.find('\n');
    std::string_view line = text.substr(0, end);
    text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
    if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1);
    }
    return line;
}

auto numbers_after(
    std::string_view line, std::size_t keyword, std::span<int32> into
) -> bool {
    std::string_view rest = line.substr(keyword);
    for (int32& one : into) {
        const std::size_t from = rest.find_first_not_of(' ');
        if (from == std::string_view::npos) {
            return false;
        }
        rest                 = rest.substr(from);
        const std::size_t to = std::min(rest.find(' '), rest.size());
        const auto read      = std::from_chars(rest.data(), rest.data() + to, one);
        if (read.ec != std::errc{} || read.ptr != rest.data() + to) {
            return false;
        }
        rest = rest.substr(to);
    }
    return true;
}

}  // namespace

auto decode_utf8(
    std::string_view text, std::size_t& at
) -> char32_t {
    const auto byte  = [&](std::size_t index) { return static_cast<uint8>(text[index]); };
    const uint8 lead = byte(at);
    ++at;
    if (lead < 0x80) {
        return lead;
    }

    const int32 more = lead >= 0xF0 ? 3 : (lead >= 0xE0 ? 2 : (lead >= 0xC0 ? 1 : -1));
    if (more < 0 || lead >= 0xF8) {
        return missing_glyph;
    }
    char32_t code = lead & (0x3FU >> more);
    for (int32 left = 0; left < more; ++left) {
        if (at >= text.size() || (byte(at) & 0xC0U) != 0x80U) {
            return missing_glyph;
        }
        code = (code << 6) | (byte(at) & 0x3FU);
        ++at;
    }

    constexpr std::array<char32_t, 4> least{0, 0x80, 0x800, 0x10000};
    const bool surrogate = code >= 0xD800 && code <= 0xDFFF;
    if (code < least[static_cast<std::size_t>(more)] || code > 0x10FFFF || surrogate) {
        return missing_glyph;
    }
    return code;
}

auto font::parse_hex(
    std::string_view text
) -> std::expected<font, std::string> {
    font made;
    made.index_.assign(plane_size, -1);

    constexpr int32 cell_height = 16;
    std::size_t line_number     = 0;
    while (!text.empty()) {
        const std::string_view line = next_line(text);
        ++line_number;
        if (line.empty()) {
            continue;
        }

        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0) {
            return std::unexpected(std::format("line {} has no code before a colon", line_number));
        }
        uint32 code = 0;
        for (const char symbol : line.substr(0, colon)) {
            const int32 digit = hex_digit(symbol);
            if (digit < 0) {
                return std::unexpected(
                    std::format("line {} has a code that is not hex", line_number)
                );
            }
            code = (code << 4) | static_cast<uint32>(digit);
        }

        const std::string_view bits = line.substr(colon + 1);
        if (bits.size() != narrow_chars && bits.size() != wide_chars) {
            return std::unexpected(
                std::format(
                    "line {} holds {} hex digits, a glyph needs 32 or 64", line_number, bits.size()
                )
            );
        }
        if (code >= plane_size) {
            continue;
        }

        const bool wide           = bits.size() == wide_chars;
        const std::size_t per_row = wide ? 4 : 2;
        const auto first_row      = static_cast<uint32>(made.rows_.size());
        for (std::size_t row = 0; row < static_cast<std::size_t>(cell_height); ++row) {
            uint32 lit = 0;
            for (std::size_t digit = 0; digit < per_row; ++digit) {
                const int32 value = hex_digit(bits[(row * per_row) + digit]);
                if (value < 0) {
                    return std::unexpected(
                        std::format("line {} has a row that is not hex", line_number)
                    );
                }
                lit = (lit << 4) | static_cast<uint32>(value);
            }
            made.rows_.push_back(lit << (wide ? 16 : 24));
        }

        const auto width  = static_cast<uint8>(wide ? 16 : 8);
        made.index_[code] = static_cast<int32>(made.entries_.size());
        made.entries_.push_back(
            {.first_row = first_row,
             .advance   = width,
             .width     = width,
             .height    = static_cast<uint8>(cell_height)}
        );
    }

    if (made.entries_.empty()) {
        return std::unexpected(std::string{"the font holds no glyphs"});
    }
    made.line_height_   = cell_height;
    made.tallest_glyph_ = cell_height;
    return made;
}

auto font::parse_bdf(
    std::string_view text
) -> std::expected<font, std::string> {
    font made;
    made.index_.assign(plane_size, -1);

    constexpr int32 unset = std::numeric_limits<int32>::min();
    int32 ascent          = unset;
    int32 descent         = unset;
    int32 box_ascent      = unset;
    int32 box_descent     = unset;
    int32 default_code    = -1;
    int32 tallest         = 0;

    int32 code      = -1;
    int32 advance   = 0;
    int32 rows_left = 0;
    std::array<int32, 4> box{0, 0, 0, 0};

    const auto starts = [](std::string_view line, std::string_view keyword) {
        return line.starts_with(keyword) &&
            (line.size() == keyword.size() || line[keyword.size()] == ' ');
    };

    std::size_t line_number = 0;
    bool opened             = false;
    while (!text.empty()) {
        const std::string_view line = next_line(text);
        ++line_number;
        if (line.empty()) {
            continue;
        }
        if (!opened) {
            if (!starts(line, "STARTFONT")) {
                return std::unexpected(std::string{"the font does not open with STARTFONT"});
            }
            opened = true;
            continue;
        }

        if (rows_left > 0) {
            if (line.size() > 8) {
                return std::unexpected(
                    std::format("line {} is a row wider than 32 pixels", line_number)
                );
            }
            uint32 lit = 0;
            for (const char symbol : line) {
                const int32 value = hex_digit(symbol);
                if (value < 0) {
                    return std::unexpected(
                        std::format("line {} has a row that is not hex", line_number)
                    );
                }
                lit = (lit << 4) | static_cast<uint32>(value);
            }
            made.rows_.push_back(line.size() == 8 ? lit : lit << (32 - (4 * line.size())));
            --rows_left;
            continue;
        }

        const auto read = [&](std::string_view keyword, std::span<int32> into)
            -> std::expected<void, std::string> {
            if (!numbers_after(line, keyword.size(), into)) {
                return std::unexpected(
                    std::format("line {} has {} without its numbers", line_number, keyword)
                );
            }
            return {};
        };
        std::expected<void, std::string> held{};
        if (starts(line, "ENCODING")) {
            held = read("ENCODING", {&code, 1});
        } else if (starts(line, "DWIDTH")) {
            held = read("DWIDTH", {&advance, 1});
        } else if (starts(line, "BBX")) {
            held = read("BBX", box);
        } else if (starts(line, "FONT_ASCENT")) {
            held = read("FONT_ASCENT", {&ascent, 1});
        } else if (starts(line, "FONT_DESCENT")) {
            held = read("FONT_DESCENT", {&descent, 1});
        } else if (starts(line, "DEFAULT_CHAR")) {
            held = read("DEFAULT_CHAR", {&default_code, 1});
        } else if (starts(line, "FONTBOUNDINGBOX")) {
            std::array<int32, 4> whole{0, 0, 0, 0};
            held        = read("FONTBOUNDINGBOX", whole);
            box_ascent  = whole[1] + whole[3];
            box_descent = -whole[3];
        } else if (starts(line, "ENDCHAR")) {
            code = -1;
        } else if (starts(line, "BITMAP")) {
            const int32 top = ascent != unset ? ascent : box_ascent;
            if (top == unset) {
                return std::unexpected(
                    std::format(
                        "line {} draws a glyph before the font says its ascent", line_number
                    )
                );
            }
            const int32 offset_y = top - (box[3] + box[1]);
            const bool fits      = code >= 0 && static_cast<std::size_t>(code) < plane_size &&
                box[0] >= 0 && box[0] <= widest_glyph && box[1] >= 0 && box[1] <= 255 &&
                advance >= 0 && advance <= 255 && box[2] >= -128 && box[2] <= 127 &&
                offset_y >= -128 && offset_y <= 127;
            if (fits) {
                made.index_[static_cast<std::size_t>(code)] =
                    static_cast<int32>(made.entries_.size());
                made.entries_.push_back({
                    .first_row = static_cast<uint32>(made.rows_.size()),
                    .advance   = static_cast<uint8>(advance),
                    .width     = static_cast<uint8>(box[0]),
                    .height    = static_cast<uint8>(box[1]),
                    .offset_x  = static_cast<int8>(box[2]),
                    .offset_y  = static_cast<int8>(offset_y),
                });
                rows_left = box[1];
                tallest   = std::max(tallest, box[1]);
            }
        }
        if (!held) {
            return std::unexpected(held.error());
        }
    }

    if (!opened) {
        return std::unexpected(std::string{"the font does not open with STARTFONT"});
    }
    if (rows_left > 0) {
        return std::unexpected(std::string{"the font ends in the middle of a glyph"});
    }
    if (made.entries_.empty()) {
        return std::unexpected(std::string{"the font holds no glyphs"});
    }

    const int32 top    = ascent != unset ? ascent : box_ascent;
    const int32 bottom = descent != unset ? descent : (box_descent != unset ? box_descent : 0);
    if (top + bottom <= 0) {
        return std::unexpected(std::string{"the font has no line height"});
    }
    made.line_height_   = top + bottom;
    made.tallest_glyph_ = std::max(tallest, 1);

    const bool has_default = default_code >= 0 &&
        static_cast<std::size_t>(default_code) < plane_size &&
        made.index_[static_cast<std::size_t>(default_code)] >= 0;
    if (made.index_[missing_glyph] < 0 && has_default) {
        made.index_[missing_glyph] = made.index_[static_cast<std::size_t>(default_code)];
    }
    return made;
}

auto font::find(
    char32_t code
) const -> std::optional<glyph> {
    if (code >= plane_size || index_[code] < 0) {
        return std::nullopt;
    }
    const entry& held = entries_[static_cast<std::size_t>(index_[code])];
    return glyph{
        .advance = held.advance,
        .size    = {held.width, held.height},
        .offset  = {held.offset_x, held.offset_y},
        .rows    = std::span<const uint32>{rows_}.subspan(held.first_row, held.height),
    };
}

auto font::find_or_missing(
    char32_t code
) const -> std::optional<glyph> {
    const auto found = find(code);
    return found ? found : find(missing_glyph);
}

auto font::glyph_count() const -> uint32 {
    return static_cast<uint32>(entries_.size());
}

glyph_sheet::glyph_sheet(
    const font& from
)
    : font_(&from)
    , pixels_(static_cast<std::size_t>(side) * static_cast<std::size_t>(side) * 4, 0) {}

auto glyph_sheet::forget_all_() -> void {
    std::ranges::fill(pixels_, uint8{0});
    held_.clear();
    pen_ = {0, 0};
}

auto glyph_sheet::take_cell_(
    vec2i size
) -> std::optional<vec2i> {
    const int32 row_height = font_->tallest_glyph() + (margin * 2);
    if (pen_.x + size.x > side) {
        pen_ = {0, pen_.y + row_height};
    }
    if (pen_.y + size.y > side) {
        return std::nullopt;
    }
    const vec2i taken = pen_;
    pen_.x += size.x;
    return taken;
}

auto glyph_sheet::cells_of(
    char32_t code
) -> pair {
    if (const auto known = held_.find(code); known != held_.end()) {
        return known->second;
    }

    const auto shape = font_->find_or_missing(code);
    if (!shape) {
        return {};
    }
    if (shape->size.x == 0 || shape->size.y == 0) {
        const pair blank{
            .fill = {.advance = shape->advance}, .outline = {.advance = shape->advance}
        };
        held_.emplace(code, blank);
        return blank;
    }

    const vec2i size{shape->size.x + (margin * 2), shape->size.y + (margin * 2)};
    auto fill_at    = take_cell_(size);
    auto outline_at = fill_at ? take_cell_(size) : std::nullopt;
    if (!fill_at || !outline_at) {
        forget_all_();
        fill_at    = take_cell_(size);
        outline_at = take_cell_(size);
    }

    const auto light = [&](vec2i cell, int32 x, int32 y) {
        const std::size_t at =
            ((static_cast<std::size_t>(cell.y + y) * static_cast<std::size_t>(side)) +
             static_cast<std::size_t>(cell.x + x)) *
            4;
        pixels_[at]     = 255;
        pixels_[at + 1] = 255;
        pixels_[at + 2] = 255;
        pixels_[at + 3] = 255;
    };
    for (int32 y = 0; y < size.y; ++y) {
        for (int32 x = 0; x < size.x; ++x) {
            const int32 gx = x - margin;
            const int32 gy = y - margin;
            if (shape->is_lit(gx, gy)) {
                light(*fill_at, x, y);
            }
            bool near = false;
            for (int32 dy = -1; dy <= 1 && !near; ++dy) {
                for (int32 dx = -1; dx <= 1 && !near; ++dx) {
                    near = shape->is_lit(gx + dx, gy + dy);
                }
            }
            if (near) {
                light(*outline_at, x, y);
            }
        }
    }

    const pair made{
        .fill = {.at = *fill_at, .size = size, .offset = shape->offset, .advance = shape->advance},
        .outline = {
            .at = *outline_at, .size = size, .offset = shape->offset, .advance = shape->advance
        },
    };
    held_.emplace(code, made);
    ++revision_;
    return made;
}

}  // namespace vw::ui
