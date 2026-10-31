export module vw.game:hud.views;

import std;

import vw.core;
import vw.ecs;
import vw.ui;
import :combat.resource;
import :effects;
import :abilities;
import :input.mapper;
import :drops;
import :items;
import :hud.showcase;
import :outfit;

// см. docs/architecture/ui.md#интерфейс-игры
export namespace vw::game {

// см. docs/architecture/ui.md#интерфейс-игры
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

// см. docs/architecture/ui.md#интерфейс-игры
struct item_entry final {
    const item_template* kind = nullptr;
    item made;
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

// см. docs/architecture/ui.md#интерфейс-игры
struct hud_keys final {
    std::array<std::string, ability_slot_count> abilities;
    std::array<std::string, outfit_component::pocket_count> pockets;
    std::string interact;
};

[[nodiscard]] auto label_hud_keys(const input_bindings& bindings, const ui::text_table& words) -> hud_keys;

// см. docs/architecture/ui.md#интерфейс-игры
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

// см. docs/architecture/ui.md#интерфейс-игры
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

[[nodiscard]] auto read_inventory(const ecs::world& w, ecs::entity fighter, ecs::entity chest = ecs::invalid_entity)
    -> inventory_view;

// см. docs/architecture/ui.md#интерфейс-игры
struct pickup_hint final {
    item_entry thing;
    attribute_kind attribute = attribute_kind::none;
    bool fits      = true;
    bool opens     = false;
    bool shown     = false;
};

[[nodiscard]] auto read_pickup_hint(ecs::world& w, ecs::entity viewer, ecs::entity focus)
    -> pickup_hint;

// см. docs/architecture/ui.md#интерфейс-игры
[[nodiscard]] auto read_doll(const ecs::world& w, ecs::entity fighter) -> showcase_shape;

}  // namespace vw::game
