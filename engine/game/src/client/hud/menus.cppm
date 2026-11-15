export module vw.game.client:hud.menus;

import vw.game;
import std;

import vw.core;
import vw.gfx;
import :hud.draw;

namespace vw::client {
using namespace ::vw::game;
}

export namespace vw::client {

enum class menu_choice : uint8 {
    none,
    resume,
    language,
    respawn,
    quit,
};

struct menu_words final {
    std::string_view title;
    std::string_view resume;
    std::string_view language;
    std::string_view quit;
};

[[nodiscard]] auto draw_game_menu(
    ui::canvas& on,
    const hud_skin& skin,
    ui::menu& buttons,
    const ui::menu_input& input,
    const menu_words& words
) -> menu_choice;

struct class_choice_words final {
    std::string_view title;
    std::span<const std::string_view> classes;
};

[[nodiscard]] auto draw_class_choice(
    ui::canvas& on,
    const hud_skin& skin,
    ui::menu& buttons,
    const ui::menu_input& input,
    const class_choice_words& words
) -> std::optional<std::size_t>;

struct death_words final {
    std::string_view title;
    std::string_view respawn;
    std::string_view quit;
};

[[nodiscard]] auto draw_death_screen(
    ui::canvas& on,
    const hud_skin& skin,
    ui::menu& buttons,
    const ui::menu_input& input,
    const death_words& words,
    float32 shown_share = 1.0f
) -> menu_choice;
}  // namespace vw::client
