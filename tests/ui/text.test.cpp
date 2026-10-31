#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.ui;

using namespace vw;

namespace {

constexpr std::string_view small_font =
    "0041:0000000018242442427E424242420000\n"
    "0042:000000007C4242427C4242427C000000\n"
    "4E00:0000000000000000000000000000FFFF000000000000000000000000000000FF\n"
    "FFFD:FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF\n";

constexpr std::string_view small_bdf =
    "STARTFONT 2.1\n"
    "FONTBOUNDINGBOX 12 16 0 -3\n"
    "STARTPROPERTIES 3\n"
    "FONT_ASCENT 13\n"
    "FONT_DESCENT 3\n"
    "DEFAULT_CHAR 65534\n"
    "ENDPROPERTIES\n"
    "CHARS 4\n"
    "STARTCHAR .notdef\n"
    "ENCODING 65534\n"
    "DWIDTH 12 0\n"
    "BBX 12 2 0 -1\n"
    "BITMAP\n"
    "FFF0\n"
    "8010\n"
    "ENDCHAR\n"
    "STARTCHAR i\n"
    "ENCODING 105\n"
    "DWIDTH 3 0\n"
    "BBX 1 9 1 0\n"
    "BITMAP\n"
    "80\n00\n80\n80\n80\n80\n80\n80\n80\n"
    "ENDCHAR\n"
    "STARTCHAR g\n"
    "ENCODING 103\n"
    "DWIDTH 6 0\n"
    "BBX 5 8 0 -2\n"
    "BITMAP\n"
    "78\n88\n88\n88\n88\n78\n08\n70\n"
    "ENDCHAR\n"
    "STARTCHAR space\n"
    "ENCODING 32\n"
    "DWIDTH 4 0\n"
    "BBX 0 0 0 0\n"
    "BITMAP\n"
    "ENDCHAR\n"
    "STARTCHAR beyond\n"
    "ENCODING 131072\n"
    "DWIDTH 12 0\n"
    "BBX 12 1 0 0\n"
    "BITMAP\n"
    "FFF0\n"
    "ENDCHAR\n"
    "ENDFONT\n";

auto small() -> ui::font {
    return *ui::font::parse_hex(small_font);
}

auto whole_asset(std::string_view name) -> std::string {
    std::ifstream file{std::string{VW_ASSET_DIR} + std::string{name}, std::ios::binary};
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

auto decoded(std::string_view text) -> std::vector<char32_t> {
    std::vector<char32_t> out;
    for (std::size_t at = 0; at < text.size();) {
        out.push_back(ui::decode_utf8(text, at));
    }
    return out;
}

}  // namespace

// см. docs/architecture/ui.md#интерфейс-игры
TEST_CASE("text is read as code points whatever the script", "[ui][font]") {
    CHECK(decoded("Az") == std::vector<char32_t>{U'A', U'z'});
    CHECK(decoded("Ёж") == std::vector<char32_t>{U'Ё', U'ж'});
    CHECK(decoded("体力") == std::vector<char32_t>{U'体', U'力'});
    CHECK(decoded("\xF0\x9F\x98\x80") == std::vector<char32_t>{char32_t{0x1F600}});
    CHECK(decoded("a\xFFz") == std::vector<char32_t>{U'a', ui::missing_glyph, U'z'});
    CHECK(decoded("\xD0") == std::vector<char32_t>{ui::missing_glyph});
    CHECK(decoded("\xC0\x80") == std::vector<char32_t>{ui::missing_glyph});
}

TEST_CASE("a hex font gives narrow and wide glyphs their lit pixels", "[ui][font]") {
    const auto made = ui::font::parse_hex(small_font);
    REQUIRE(made.has_value());
    CHECK(made->glyph_count() == 4);

    const auto narrow = made->find(U'A');
    REQUIRE(narrow.has_value());
    CHECK(narrow->advance == 8);
    CHECK(narrow->size == vec2i{8, 16});
    CHECK(narrow->offset == vec2i{0, 0});
    CHECK(made->line_height() == 16);
    CHECK(narrow->is_lit(3, 4));
    CHECK(narrow->is_lit(4, 4));
    CHECK_FALSE(narrow->is_lit(0, 4));
    CHECK_FALSE(narrow->is_lit(3, 0));
    CHECK_FALSE(narrow->is_lit(8, 4));
    CHECK_FALSE(narrow->is_lit(-1, 4));

    const auto wide = made->find(U'一');
    REQUIRE(wide.has_value());
    CHECK(wide->advance == 16);
    CHECK(wide->is_lit(15, 7));
    CHECK(wide->is_lit(15, 15));
    CHECK_FALSE(wide->is_lit(0, 15));

    CHECK_FALSE(made->find(U'Z').has_value());
    CHECK_FALSE(made->find(char32_t{0x1F600}).has_value());
}

TEST_CASE("a hex font that is not one is refused with the line that broke it", "[ui][font]") {
    CHECK_FALSE(ui::font::parse_hex("").has_value());
    CHECK_FALSE(ui::font::parse_hex("0041 no colon\n").has_value());
    CHECK_FALSE(ui::font::parse_hex("0041:1234\n").has_value());
    CHECK_FALSE(ui::font::parse_hex("00G1:0000000018242442427E424242420000\n").has_value());
    CHECK_FALSE(ui::font::parse_hex("0041:00000000182424424Z7E424242420000\n").has_value());
    CHECK(ui::font::parse_hex("0041:0000000018242442427E424242420000\r\n\r\n").has_value());
}

// см. docs/architecture/ui.md#интерфейс-игры
TEST_CASE("a bdf font places each glyph by its own box on the line", "[ui][font]") {
    const auto made = ui::font::parse_bdf(small_bdf);
    REQUIRE(made.has_value());
    CHECK(made->glyph_count() == 4);
    CHECK(made->line_height() == 16);
    CHECK(made->tallest_glyph() == 9);

    const auto dotted = made->find(U'i');
    REQUIRE(dotted.has_value());
    CHECK(dotted->advance == 3);
    CHECK(dotted->size == vec2i{1, 9});
    CHECK(dotted->offset == vec2i{1, 4});
    CHECK(dotted->is_lit(0, 0));
    CHECK_FALSE(dotted->is_lit(0, 1));
    CHECK(dotted->is_lit(0, 8));
    CHECK_FALSE(dotted->is_lit(1, 0));

    const auto hung = made->find(U'g');
    REQUIRE(hung.has_value());
    CHECK(hung->offset == vec2i{0, 7});
    CHECK(hung->offset.y + hung->size.y == 15);
    CHECK(hung->is_lit(4, 6));
    CHECK_FALSE(hung->is_lit(0, 6));

    const auto blank = made->find(U' ');
    REQUIRE(blank.has_value());
    CHECK(blank->advance == 4);
    CHECK(blank->size == vec2i{0, 0});

    CHECK_FALSE(made->find(U'Z').has_value());
    const auto stand_in = made->find_or_missing(U'Z');
    REQUIRE(stand_in.has_value());
    CHECK(stand_in->advance == 12);
    CHECK(stand_in->size == vec2i{12, 2});
}

TEST_CASE("a bdf font that is not one is refused", "[ui][font]") {
    CHECK_FALSE(ui::font::parse_bdf("").has_value());
    CHECK_FALSE(ui::font::parse_bdf("0041:0000000018242442427E424242420000\n").has_value());
    CHECK_FALSE(ui::font::parse_bdf("STARTFONT 2.1\nFONT_ASCENT 13\nFONT_DESCENT 3\n").has_value());
    CHECK_FALSE(
        ui::font::parse_bdf("STARTFONT 2.1\nENCODING 65\nDWIDTH 6 0\nBBX 1 1 0 0\nBITMAP\n80\nENDCHAR\n").has_value()
    );
    CHECK_FALSE(
        ui::font::parse_bdf("STARTFONT 2.1\nFONT_ASCENT 9\nENCODING 65\nDWIDTH 6 0\nBBX 1 two 0 0\n").has_value()
    );
    CHECK_FALSE(
        ui::font::parse_bdf("STARTFONT 2.1\nFONT_ASCENT 9\nENCODING 65\nDWIDTH 6 0\nBBX 1 1 0 0\nBITMAP\nZZ\n")
            .has_value()
    );
    CHECK_FALSE(
        ui::font::parse_bdf("STARTFONT 2.1\nFONT_ASCENT 9\nENCODING 65\nDWIDTH 6 0\nBBX 1 2 0 0\nBITMAP\n80\n")
            .has_value()
    );
    CHECK(
        ui::font::parse_bdf(
            "STARTFONT 2.1\r\nFONTBOUNDINGBOX 6 12 0 -3\r\nENCODING 65\r\nDWIDTH 6 0\r\nBBX 1 1 0 0\r\nBITMAP\r\n80\r\nENDCHAR\r\n"
        ).has_value()
    );
}

TEST_CASE("the font shipped with the game holds every letter the interface needs", "[ui][font]") {
    const auto made = ui::font::parse_bdf(whole_asset("/ui/fonts/fusion-pixel-10.bdf"));
    REQUIRE(made.has_value());
    CHECK(made->glyph_count() > 20000);
    CHECK(made->line_height() == 14);
    CHECK(made->find(U'体')->advance == 10);

    for (const char32_t code : std::u32string_view{U"AZaz09 !?%/+-АЯаяЁёЩщ体力たカ체"}) {
        INFO(static_cast<uint32>(code));
        CHECK(made->find(code).has_value());
    }
    CHECK(made->find_or_missing(char32_t{0xE000}).has_value());
    const int32 digit = made->find(U'0')->advance;
    for (const char32_t code : std::u32string_view{U"123456789"}) {
        CHECK(made->find(code)->advance == digit);
    }
}

// см. docs/architecture/ui.md#интерфейс-игры
TEST_CASE("a glyph is drawn into the sheet once, with an outline around it", "[ui][font]") {
    const auto from = small();
    ui::glyph_sheet sheet{from};
    const uint64 fresh = sheet.revision();

    const auto first = sheet.cells_of(U'A');
    CHECK(sheet.revision() == fresh + 1);
    CHECK(first.fill.size == vec2i{10, 18});
    CHECK(first.outline.size == vec2i{10, 18});
    CHECK(first.fill.at != first.outline.at);
    CHECK(first.fill.advance == 8);

    const auto again = sheet.cells_of(U'A');
    CHECK(sheet.revision() == fresh + 1);
    CHECK(again.fill.at == first.fill.at);

    const auto alpha = [&](vec2i cell, int32 x, int32 y) {
        const std::size_t at =
            ((static_cast<std::size_t>(cell.y + y) * ui::glyph_sheet::side) + static_cast<std::size_t>(cell.x + x)) * 4;
        return sheet.pixels()[at + 3];
    };
    uint32 lit      = 0;
    uint32 outlined = 0;
    for (int32 y = 0; y < 18; ++y) {
        for (int32 x = 0; x < 10; ++x) {
            const bool filled = alpha(first.fill.at, x, y) != 0;
            const bool around = alpha(first.outline.at, x, y) != 0;
            lit += filled ? 1 : 0;
            outlined += around ? 1 : 0;
            CHECK((!filled || around));
        }
    }
    CHECK(lit == 24);
    CHECK(outlined > lit);
    CHECK(alpha(first.fill.at, 4, 5) == 255);
    CHECK(alpha(first.fill.at, 0, 0) == 0);

    const auto wide = sheet.cells_of(U'一');
    CHECK(wide.fill.size == vec2i{18, 18});
    CHECK(wide.fill.advance == 16);

    const auto unknown = sheet.cells_of(U'Z');
    CHECK(unknown.fill.advance == 8);
    CHECK(sheet.held_glyphs() == 3);
}

TEST_CASE("a glyph with its own box takes a cell of that box and remembers where it sits", "[ui][font]") {
    const auto from = *ui::font::parse_bdf(small_bdf);
    ui::glyph_sheet sheet{from};

    const auto hung = sheet.cells_of(U'g');
    CHECK(hung.fill.size == vec2i{7, 10});
    CHECK(hung.fill.offset == vec2i{0, 7});
    CHECK(hung.fill.advance == 6);
    CHECK(hung.outline.offset == vec2i{0, 7});

    const uint64 before = sheet.revision();
    const auto blank    = sheet.cells_of(U' ');
    CHECK(blank.fill.size == vec2i{0, 0});
    CHECK(blank.fill.advance == 4);
    CHECK(sheet.revision() == before);
}

// см. docs/architecture/ui.md#текст
TEST_CASE("letters of a proportional font step by their own width and hang below the line", "[ui][canvas]") {
    const auto from  = *ui::font::parse_bdf(small_bdf);
    const auto atlas = *ui::atlas::parse(R"({"size": [8, 8], "regions": {}})");
    ui::glyph_sheet sheet{from};
    ui::canvas canvas;
    canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));

    canvas.text(sheet, "i g", {10.0F, 20.0F}, {.outlined = false});
    const auto quads = canvas.quads();
    REQUIRE(quads.size() == 2);
    CHECK(quads[0].low == vec2f{11.0F, 24.0F});
    CHECK(quads[0].high == vec2f{14.0F, 35.0F});
    CHECK(quads[1].low == vec2f{17.0F, 27.0F});
    CHECK(quads[1].high == vec2f{24.0F, 37.0F});

    CHECK(canvas.measure(from, "i g") == vec2f{15.0F, 18.0F});
    CHECK(canvas.measure(from, "i\ng").y == Catch::Approx(36.0F));
}

// см. docs/architecture/ui.md#текст
TEST_CASE("a line of text is its outlines first and its letters over them", "[ui][canvas]") {
    const auto from  = small();
    const auto atlas = *ui::atlas::parse(R"({"size": [8, 8], "regions": {}})");
    ui::glyph_sheet sheet{from};
    ui::canvas canvas;
    canvas.begin(atlas, ui::screen::fit({1280.0F, 720.0F}));

    canvas.text(sheet, "AB", {100.4F, 50.0F});
    const auto quads = canvas.quads();
    REQUIRE(quads.size() == 4);
    for (const auto& one : quads) {
        CHECK(one.sheet == ui::sheet_kind::glyphs);
    }
    CHECK(quads[0].tint.value == ui::dark_outline.value);
    CHECK(quads[1].tint.value == ui::dark_outline.value);
    CHECK(quads[2].tint.value == ui::plain_tint.value);

    CHECK(quads[2].low == vec2f{100.0F, 50.0F});
    CHECK(quads[2].high == vec2f{120.0F, 86.0F});
    CHECK(quads[3].low.x == Catch::Approx(116.0F));

    CHECK(canvas.measure(from, "AB") == vec2f{36.0F, 36.0F});
    CHECK(canvas.measure(from, "A\nAB").y == Catch::Approx(72.0F));
    CHECK(canvas.measure(from, "A\nAB").x == Catch::Approx(36.0F));
    CHECK(canvas.measure(from, "AB", {.bold = true}).x == Catch::Approx(40.0F));
    CHECK(canvas.measure(from, "AB", {.scale = 3}) == vec2f{108.0F, 108.0F});

    canvas.begin(atlas, ui::screen::fit({1280.0F, 720.0F}));
    canvas.text(sheet, "A", {0.0F, 0.0F}, {.outlined = false, .scale = 3});
    REQUIRE(canvas.quads().size() == 1);
    CHECK(canvas.quads()[0].high == vec2f{60.0F, 108.0F});
}

TEST_CASE("plain text has no outline and bold text is drawn twice", "[ui][canvas]") {
    const auto from  = small();
    const auto atlas = *ui::atlas::parse(R"({"size": [8, 8], "regions": {}})");
    ui::glyph_sheet sheet{from};
    ui::canvas canvas;
    canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));

    canvas.text(sheet, "A", {0.0F, 0.0F}, {.outlined = false});
    CHECK(canvas.quads().size() == 1);

    canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
    canvas.text(sheet, "A", {0.0F, 0.0F}, {.fill = color{255, 0, 0, 255}, .bold = true});
    REQUIRE(canvas.quads().size() == 4);
    CHECK(canvas.quads()[3].low.x == Catch::Approx(1.0F));
    CHECK(canvas.quads()[3].tint.value == color{255, 0, 0, 255}.value);

    canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
    canvas.text(sheet, "A\nB", {10.0F, 10.0F}, {.outlined = false});
    REQUIRE(canvas.quads().size() == 2);
    CHECK(canvas.quads()[1].low == vec2f{10.0F, 28.0F});
}

// см. docs/architecture/ui.md#интерфейс-игры
TEST_CASE("a line is found by its key, and a missing one shows the key", "[ui][text]") {
    const auto made = ui::text_table::parse(R"({"hud.health": "Здоровье", "a": "b"})");
    REQUIRE(made.has_value());
    CHECK(made->size() == 2);
    CHECK(made->get("hud.health") == "Здоровье");
    CHECK(made->get("a") == "b");
    CHECK(made->has("a"));
    CHECK_FALSE(made->has("hud.rage"));
    CHECK(made->get("hud.rage") == "hud.rage");

    CHECK_FALSE(ui::text_table::parse("[]").has_value());
    CHECK_FALSE(ui::text_table::parse(R"({"a": 1})").has_value());
    CHECK_FALSE(ui::text_table::parse("nonsense").has_value());
}
