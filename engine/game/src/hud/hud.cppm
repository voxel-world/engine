export module vw.game:hud;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import vw.ui;
import :combat.resource;

// см. docs/ui.md#нижняя-панель
export namespace vw::game {

struct ability_card final {
    std::string_view icon;
    float32 cost         = 0.0f;
    float32 seconds_left = 0.0f;
    float32 seconds_full = 0.0f;
    bool held            = false;
    bool affordable      = true;

    [[nodiscard]] auto is_cooling() const -> bool {
        return seconds_left > 0.0f;
    }

    [[nodiscard]] auto share_left() const -> float32 {
        return seconds_full > 0.0f ? std::clamp(seconds_left / seconds_full, 0.0f, 1.0f) : 0.0f;
    }
};

struct combat_panel final {
    int32 health            = 0;
    int32 max_health        = 0;
    resource_kind resource  = resource_kind::none;
    float32 resource_value  = 0.0f;
    float32 resource_max    = 0.0f;
    std::array<ability_card, ability_slot_count> abilities{};
    uint32 dodge_charges     = 0;
    uint32 most_dodge_charges = 0;
    float32 dodge_recharge_share = 0.0f;
    float32 guard_share  = 0.0f;
    bool guard_shown     = false;
    bool guard_broken    = false;
};

[[nodiscard]] auto read_combat_panel(const ecs::world& w, ecs::entity fighter) -> combat_panel;

struct hud_skin final {
    const ui::atlas* atlas  = nullptr;
    ui::glyph_sheet* glyphs = nullptr;
    std::array<std::string_view, ability_slot_count> keys{"Q", "E", "R"};
    std::string_view blocked_word = "block";
};

auto draw_combat_panel(ui::canvas& on, const hud_skin& skin, const combat_panel& shown) -> void;

// см. docs/ui.md#полосы-над-существами
struct creature_mark final {
    vec3f anchor{0.0f, 0.0f, 0.0f};
    float32 health_share = 1.0f;
    float32 guard_share  = 0.0f;
    bool has_guard       = false;
    bool guard_broken    = false;
    bool stunned         = false;
    bool has_bars        = true;
};

auto read_creature_marks(ecs::world& w, ecs::entity viewer, std::vector<creature_mark>& into) -> void;

struct hud_view final {
    mat4f view_projection;
    vec3f eye{0.0f, 0.0f, 0.0f};
    float32 reach = 900.0f;
};

auto draw_creature_marks(
    ui::canvas& on, const hud_skin& skin, const hud_view& view, std::span<const creature_mark> marks
) -> void;

// см. docs/ui.md#прицел
auto draw_crosshair(ui::canvas& on, const hud_skin& skin) -> void;

// см. docs/ui.md#числа-урона
enum class damage_look : uint8 {
    dealt,
    crit,
    blocked,
    taken,
};

struct damage_number final {
    static constexpr float32 life_seconds = 0.7f;

    vec3f at{0.0f, 0.0f, 0.0f};
    int32 amount     = 0;
    damage_look look = damage_look::dealt;
    float32 age      = 0.0f;
    int32 lane       = 0;
};

struct hud_memory final {
    std::vector<damage_number> numbers;
    uint32 shown_count = 0;
};

auto remember_blows(ecs::world& w, ecs::entity viewer, hud_memory& memory, float32 delta_time) -> void;

auto draw_damage_numbers(
    ui::canvas& on, const hud_skin& skin, const hud_view& view, std::span<const damage_number> numbers
) -> void;

// см. docs/ui.md#меню-игры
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
    ui::canvas& on, const hud_skin& skin, ui::menu& buttons, const ui::menu_input& input,
    const menu_words& words
) -> menu_choice;

// см. docs/ui.md#экран-смерти
struct death_words final {
    std::string_view title;
    std::string_view respawn;
    std::string_view quit;
};

[[nodiscard]] auto draw_death_screen(
    ui::canvas& on, const hud_skin& skin, ui::menu& buttons, const ui::menu_input& input,
    const death_words& words, float32 shown_share = 1.0f
) -> menu_choice;

}  // namespace vw::game
