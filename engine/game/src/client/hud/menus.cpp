module vw.game.client;

import std;
import vw.core;
import vw.gfx;

namespace vw::client {
using namespace ::vw::game;
namespace {

constexpr float32 menu_width         = 132.0f;
constexpr float32 menu_pad           = 8.0f;
constexpr float32 menu_title         = 16.0f;
constexpr float32 button_height      = 18.0f;
constexpr float32 button_gap         = 4.0f;
constexpr float32 death_buttons_drop = 24.0f;
constexpr float32 death_title_gap    = 14.0f;
constexpr int32 death_title_scale    = 3;
auto button_column(
    ui::canvas& on,
    const hud_skin& skin,
    ui::menu& buttons,
    const ui::menu_input& input,
    const ui::rect& within,
    float32 drop,
    std::span<const std::string_view> rows,
    uint8 opacity = 255
) -> std::optional<std::size_t> {
    const float32 unit = on.shown().units(1.0f);
    const bool listens = opacity == 255;
    std::optional<std::size_t> chosen;
    buttons.begin(input);
    for (std::size_t index = 0; index < rows.size(); ++index) {
        const float32 down = drop + (static_cast<float32>(index) * (button_height + button_gap));
        const ui::rect at  = ui::place_in(
            within,
            ui::anchor::top,
            {(menu_width - (menu_pad * 2.0f)) * unit, button_height * unit},
            {0.0f, down * unit}
        );
        const ui::item_state state =
            listens ? buttons.item(at) : ui::item_state{.focused = index == 0};
        ui::draw_button(on, *skin.atlas, skin.glyphs, at, rows[index], state, opacity);
        if (state.chosen) {
            chosen = index;
        }
    }
    buttons.end();
    return chosen;
}
auto column_height(
    std::size_t rows
) -> float32 {
    const auto count = static_cast<float32>(rows);
    return (count * button_height) + ((count - 1.0f) * button_gap);
}

}  // namespace

auto draw_game_menu(
    ui::canvas& on,
    const hud_skin& skin,
    ui::menu& buttons,
    const ui::menu_input& input,
    const menu_words& words
) -> menu_choice {
    if (skin.atlas == nullptr) {
        return menu_choice::none;
    }
    const ui::screen& screen = on.shown();
    const float32 unit       = screen.units(1.0f);
    if (const auto* veil = skin.atlas->find("veil")) {
        on.sprite(*veil, {{0.0f, 0.0f}, screen.extent});
    }

    const std::array<std::string_view, 3> rows{words.resume, words.language, words.quit};
    constexpr std::array<menu_choice, 3> choices{
        menu_choice::resume, menu_choice::language, menu_choice::quit
    };
    const float32 height  = (menu_pad * 2.0f) + menu_title + column_height(rows.size());
    const ui::rect window = screen.place(ui::anchor::centre, {menu_width, height});
    if (const auto* panel = skin.atlas->find("panel")) {
        on.frame(*panel, window);
    }
    if (skin.glyphs != nullptr) {
        const ui::text_style style{.fill = color{250, 224, 136, 255}};
        const vec2f size = on.measure(skin.glyphs->source(), words.title, style);
        const ui::rect head{
            window.low, {window.high.x, window.low.y + ((menu_pad + menu_title) * unit)}
        };
        on.text(
            *skin.glyphs,
            words.title,
            ui::place_in(head, ui::anchor::centre, size, {0.0f, 2.0f * unit}).low,
            style
        );
    }
    const auto picked =
        button_column(on, skin, buttons, input, window, menu_pad + menu_title, rows);
    return picked ? choices[*picked] : menu_choice::none;
}

auto draw_class_choice(
    ui::canvas& on,
    const hud_skin& skin,
    ui::menu& buttons,
    const ui::menu_input& input,
    const class_choice_words& words
) -> std::optional<std::size_t> {
    if (skin.atlas == nullptr) {
        return std::nullopt;
    }
    const ui::screen& screen = on.shown();
    const float32 unit       = screen.units(1.0f);
    if (const auto* veil = skin.atlas->find("veil")) {
        on.sprite(*veil, {{0.0f, 0.0f}, screen.extent});
    }

    const std::span<const std::string_view> rows = words.classes;
    const float32 height  = (menu_pad * 2.0f) + menu_title + column_height(rows.size());
    const ui::rect window = screen.place(ui::anchor::centre, {menu_width, height});
    if (const auto* panel = skin.atlas->find("panel")) {
        on.frame(*panel, window);
    }
    if (skin.glyphs != nullptr) {
        const ui::text_style style{.fill = color{250, 224, 136, 255}};
        const vec2f size = on.measure(skin.glyphs->source(), words.title, style);
        const ui::rect head{
            window.low, {window.high.x, window.low.y + ((menu_pad + menu_title) * unit)}
        };
        on.text(
            *skin.glyphs,
            words.title,
            ui::place_in(head, ui::anchor::centre, size, {0.0f, 2.0f * unit}).low,
            style
        );
    }
    return button_column(on, skin, buttons, input, window, menu_pad + menu_title, rows);
}

auto draw_death_screen(
    ui::canvas& on,
    const hud_skin& skin,
    ui::menu& buttons,
    const ui::menu_input& input,
    const death_words& words,
    float32 shown_share
) -> menu_choice {
    if (skin.atlas == nullptr) {
        return menu_choice::none;
    }
    const ui::screen& screen = on.shown();
    const float32 unit       = screen.units(1.0f);
    const float32 share      = std::clamp(shown_share, 0.0f, 1.0f);
    const float32 eased      = share * share * (3.0f - (2.0f * share));
    const auto alpha         = static_cast<uint8>(std::lround(255.0f * eased));
    if (const auto* veil = skin.atlas->find("veil")) {
        on.sprite(*veil, {{0.0f, 0.0f}, screen.extent}, color{255, 255, 255, alpha});
    }

    const std::array<std::string_view, 2> rows{words.respawn, words.quit};
    constexpr std::array<menu_choice, 2> choices{menu_choice::respawn, menu_choice::quit};
    const ui::rect column = screen.place(
        ui::anchor::centre, {menu_width, column_height(rows.size())}, {0.0f, death_buttons_drop}
    );
    if (skin.glyphs != nullptr) {
        const ui::text_style style{
            .fill    = color{214, 72, 58, alpha},
            .outline = color{(ui::dark_outline.value & 0xFFFFFF00U) | alpha},
            .scale   = death_title_scale,
        };
        const vec2f size = on.measure(skin.glyphs->source(), words.title, style);
        const ui::rect head{
            {0.0f, column.low.y - (death_title_gap * unit) - size.y},
            {screen.extent.x, column.low.y - (death_title_gap * unit)}
        };
        on.text(*skin.glyphs, words.title, ui::place_in(head, ui::anchor::centre, size).low, style);
    }
    const auto picked = button_column(on, skin, buttons, input, column, 0.0f, rows, alpha);
    return picked ? choices[*picked] : menu_choice::none;
}

}  // namespace vw::client
