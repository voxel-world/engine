export module vw.game:hud.draw;

import std;

import vw.core;
import vw.ui;
import :items;
import :hud.showcase;
import :hud.views;
import :outfit.inventory_actions;

// см. docs/architecture/ui.md#интерфейс-игры
export namespace vw::game {

// см. docs/architecture/ui.md#интерфейс-игры
struct inventory_models final {
    std::span<const showcase_shape> shapes;
    std::vector<showcase_piece>* pieces = nullptr;
    float32 spin_degrees                = 0.0f;
    const showcase_shape* doll          = nullptr;
};

struct hud_skin final {
    const ui::atlas* atlas        = nullptr;
    ui::glyph_sheet* glyphs       = nullptr;
    const hud_keys* keys          = nullptr;
    std::string_view blocked_word = "block";
    const ui::text_table* words   = nullptr;
};

auto draw_combat_panel(
    ui::canvas& on, const hud_skin& skin, const combat_panel& shown, const inventory_models& models = {}
) -> void;

struct hud_view final {
    mat4f view_projection;
    vec3f eye{0.0f, 0.0f, 0.0f};
    float32 reach = 900.0f;
};

auto draw_creature_marks(
    ui::canvas& on, const hud_skin& skin, const hud_view& view, std::span<const creature_mark> marks
) -> void;

// см. docs/architecture/ui.md#интерфейс-игры
auto draw_crosshair(ui::canvas& on, const hud_skin& skin) -> void;

auto draw_damage_numbers(
    ui::canvas& on, const hud_skin& skin, const hud_view& view, std::span<const damage_number> numbers
) -> void;

struct inventory_look final {
    std::string_view refusal;
    bool stats_open         = false;
    std::size_t stats_first = 0;
    inventory_models models;
};

// см. docs/architecture/ui.md#интерфейс-игры
struct card_line final {
    std::string text;
    color fill;
};

[[nodiscard]] auto tint_of(item_rarity rarity) -> color;

auto item_card_lines(
    const hud_skin& skin, const item_entry& shown, attribute_kind wearer, std::vector<card_line>& into
) -> void;
[[nodiscard]] auto item_card_size(ui::canvas& on, const hud_skin& skin, std::span<const card_line> lines) -> vec2f;
auto draw_item_card(ui::canvas& on, const hud_skin& skin, std::span<const card_line> lines, vec2f low) -> void;

auto draw_pickup_hint(ui::canvas& on, const hud_skin& skin, const pickup_hint& hint) -> void;

[[nodiscard]] auto draw_inventory(
    ui::canvas& on, const hud_skin& skin, ui::menu& slots, const ui::menu_input& input,
    const inventory_view& shown, const inventory_look& look = {}
) -> inventory_choice;

}  // namespace vw::game

namespace vw::game {

auto draw_item_picture(
    ui::canvas& on, const hud_skin& skin, const inventory_models& models, const ui::rect& at, const item_entry& held,
    std::string_view hint, bool spinning
) -> void;

}  // namespace vw::game
