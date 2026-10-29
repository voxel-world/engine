export module vw.game:hud;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import vw.ui;
import :combat.resource;
import :effects;
import :abilities;
import :input.mapper;
import :drops;
import :items;
import :hud.showcase;
import :outfit;
import :spawn.fighter;

// см. docs/ui.md#нижняя-панель
export namespace vw::game {

struct ability_card final {
    std::string_view icon;
    float32 cost         = 0.0f;
    float32 seconds_left = 0.0f;
    float32 seconds_full = 0.0f;
    float32 active_left  = 0.0f;
    bool held            = false;
    bool affordable      = true;

    [[nodiscard]] auto is_active() const -> bool {
        return active_left > 0.0f;
    }

    [[nodiscard]] auto is_cooling() const -> bool {
        return seconds_left > 0.0f;
    }

    [[nodiscard]] auto share_left() const -> float32 {
        return seconds_full > 0.0f ? std::clamp(seconds_left / seconds_full, 0.0f, 1.0f) : 0.0f;
    }
};

// см. docs/ui.md#экран-снаряжения
struct item_entry final {
    const item_template* kind = nullptr;
    item made;
};

// см. docs/ui.md#витрина
struct inventory_models final {
    std::span<const showcase_shape> shapes;
    std::vector<showcase_piece>* pieces = nullptr;
    float32 spin_degrees                = 0.0f;
    const showcase_shape* doll          = nullptr;
};

struct combat_panel final {
    std::array<item_entry, outfit_component::pocket_count> pockets{};
    std::size_t pockets_open = 0;
    int32 health            = 0;
    int32 max_health        = 0;
    resource_kind resource  = resource_kind::none;
    float32 resource_value  = 0.0f;
    float32 resource_max    = 0.0f;
    std::array<ability_card, ability_slot_count> abilities{};
    uint32 stamina_segments = 0;
    float32 stamina         = 0.0f;
    float32 guard_share  = 0.0f;
    bool guard_shown     = false;
    bool guard_broken    = false;
    std::optional<uint32> arrows;
    bool arrows_short    = false;
    std::array<bool, effect_kind_count> effects{};
};

[[nodiscard]] auto read_combat_panel(const ecs::world& w, ecs::entity fighter) -> combat_panel;

// см. docs/ui.md#клавиши-из-привязок
struct hud_keys final {
    std::array<std::string, ability_slot_count> abilities;
    std::array<std::string, outfit_component::pocket_count> pockets;
    std::string interact;
};

[[nodiscard]] auto label_hud_keys(const input_bindings& bindings, const ui::text_table& words) -> hud_keys;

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

// см. docs/ui.md#полосы-над-существами
struct creature_mark final {
    vec3f anchor{0.0f, 0.0f, 0.0f};
    float32 health_share = 1.0f;
    float32 guard_share  = 0.0f;
    bool has_guard       = false;
    bool guard_broken    = false;
    bool stunned         = false;
    bool has_bars        = true;
    bool is_ally         = false;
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
    ecs::tick_event_cursor blow_cursor;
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

// см. docs/ui.md#выбор-класса
struct class_choice_words final {
    std::string_view title;
    std::span<const std::string_view> classes;
};

[[nodiscard]] auto draw_class_choice(
    ui::canvas& on, const hud_skin& skin, ui::menu& buttons, const ui::menu_input& input,
    const class_choice_words& words
) -> std::optional<std::size_t>;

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

struct inventory_view final {
    std::array<item_entry, item_slot_count> worn{};
    std::array<item_entry, outfit_component::pocket_count> pockets{};
    std::size_t pockets_open = 0;
    std::array<item_entry, inventory_component::most_slots> bag{};
    std::array<item_entry, chest_component::slots> chest{};
    std::size_t bag_open   = 0;
    bool chest_shown       = false;
    attribute_kind attribute = attribute_kind::none;
    int32 health           = 0;
    int32 max_health       = 0;
    float32 damage         = 0.0f;
    float32 main_attribute = 0.0f;
    float32 armor          = 0.0f;
    float32 crit_chance    = 0.0f;
    float32 load           = 0.0f;
    float32 capacity       = 0.0f;
    float32 loaded_from    = 0.0f;
    float32 pace           = 1.0f;
    float32 vitality       = 0.0f;
    bool is_open           = false;
};

struct inventory_look final {
    std::string_view refusal;
    bool stats_open         = false;
    std::size_t stats_first = 0;
    inventory_models models;
};

// см. docs/ui.md#перетаскивание
struct inventory_cell final {
    enum class place : uint8 {
        none,
        worn,
        bag,
        chest,
        pocket,
    };

    place where       = place::none;
    std::size_t index = 0;
};

struct inventory_choice final {
    enum class kind : uint8 {
        none,
        wear,
        take_off,
        toggle_stats,
        take,
        store,
        move,
        throw_away,
    };

    kind what             = kind::none;
    std::size_t bag_index = 0;
    item_slot slot        = item_slot::head;
    inventory_cell from;
    inventory_cell to;
    std::size_t stats_first = 0;
};

inline constexpr std::size_t inventory_cell_count =
    item_slot_count + 1 + outfit_component::pocket_count + inventory_component::most_slots + chest_component::slots;

[[nodiscard]] auto read_inventory(const ecs::world& w, ecs::entity fighter, ecs::entity chest = ecs::invalid_entity)
    -> inventory_view;

auto apply_inventory_choice(ecs::world& w, ecs::entity fighter, ecs::entity chest, const inventory_choice& chosen)
    -> outfit_system::outcome;

// см. docs/ui.md#карточка-вещи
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

// см. docs/ui.md#подсказка-подбора
struct pickup_hint final {
    item_entry thing;
    attribute_kind attribute = attribute_kind::none;
    bool fits      = true;
    bool opens     = false;
    bool shown     = false;
};

[[nodiscard]] auto read_pickup_hint(ecs::world& w, ecs::entity viewer, ecs::entity focus)
    -> pickup_hint;

auto draw_pickup_hint(ui::canvas& on, const hud_skin& skin, const pickup_hint& hint) -> void;

// см. docs/ui.md#кукла
[[nodiscard]] auto read_doll(const ecs::world& w, ecs::entity fighter) -> showcase_shape;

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
