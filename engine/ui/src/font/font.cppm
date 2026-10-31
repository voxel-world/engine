export module vw.ui:font;

import std;

import vw.core;

// см. docs/architecture/ui.md#интерфейс-игры
export namespace vw::ui {

inline constexpr char32_t missing_glyph = U'�';

[[nodiscard]] auto decode_utf8(std::string_view text, std::size_t& at) -> char32_t;

struct glyph final {
    int32 advance = 0;
    vec2i size{0, 0};
    vec2i offset{0, 0};
    std::span<const uint32> rows;

    [[nodiscard]] auto is_lit(int32 x, int32 y) const -> bool {
        return x >= 0 && x < size.x && y >= 0 && y < size.y &&
            ((rows[static_cast<std::size_t>(y)] >> (31 - x)) & 1U) != 0;
    }
};

class font final {
public:
    static constexpr int32 widest_glyph = 32;

    [[nodiscard]] static auto parse_hex(std::string_view text) -> std::expected<font, std::string>;
    [[nodiscard]] static auto parse_bdf(std::string_view text) -> std::expected<font, std::string>;

    [[nodiscard]] auto find(char32_t code) const -> std::optional<glyph>;
    [[nodiscard]] auto find_or_missing(char32_t code) const -> std::optional<glyph>;
    [[nodiscard]] auto glyph_count() const -> uint32;

    [[nodiscard]] auto line_height() const -> int32 {
        return line_height_;
    }

    [[nodiscard]] auto tallest_glyph() const -> int32 {
        return tallest_glyph_;
    }

private:
    struct entry final {
        uint32 first_row = 0;
        uint8 advance    = 0;
        uint8 width      = 0;
        uint8 height     = 0;
        int8 offset_x    = 0;
        int8 offset_y    = 0;
    };

    std::vector<int32> index_;
    std::vector<entry> entries_;
    std::vector<uint32> rows_;
    int32 line_height_   = 16;
    int32 tallest_glyph_ = 16;
};

struct sheet_cell final {
    vec2i at{0, 0};
    vec2i size{0, 0};
    vec2i offset{0, 0};
    int32 advance = 0;
};

// см. docs/architecture/ui.md#интерфейс-игры
class glyph_sheet final {
public:
    static constexpr int32 side   = 1024;
    static constexpr int32 margin = 1;

    explicit glyph_sheet(const font& from);

    struct pair final {
        sheet_cell fill;
        sheet_cell outline;
    };

    [[nodiscard]] auto cells_of(char32_t code) -> pair;

    [[nodiscard]] auto source() const -> const font& {
        return *font_;
    }

    [[nodiscard]] auto pixels() const -> std::span<const uint8> {
        return pixels_;
    }

    [[nodiscard]] auto revision() const -> uint64 {
        return revision_;
    }

    [[nodiscard]] auto held_glyphs() const -> uint32 {
        return static_cast<uint32>(held_.size());
    }

private:
    [[nodiscard]] auto take_cell_(vec2i size) -> std::optional<vec2i>;
    auto forget_all_() -> void;

    const font* font_;
    std::vector<uint8> pixels_;
    std::unordered_map<char32_t, pair> held_;
    vec2i pen_{0, 0};
    uint64 revision_ = 1;
};

}  // namespace vw::ui
