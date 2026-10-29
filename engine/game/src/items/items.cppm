export module vw.game:items;

import std;

import vw.core;
import vw.ecs;
import :combat.rules;
import :dice;
import :equipment;

// см. docs/ENGINE.md#предметы
export namespace vw::game {

enum class item_slot : uint8 {
    head,
    body,
    hands,
    feet,
    weapon,
    offhand,
    back,
    none,
};

inline constexpr std::size_t item_slot_count = 7;

enum class item_use : uint8 {
    none,
    heal,
};

enum class armor_line : uint8 {
    none,
    medium,
    heavy,
};

enum class item_rarity : uint8 {
    common,
    uncommon,
    rare,
};

inline constexpr std::size_t item_rarity_count = 3;

enum class attribute_kind : uint8 {
    none,
    strength,
    agility,
};

inline constexpr std::size_t attribute_kind_count = 3;
inline constexpr std::size_t armor_line_count     = 3;
inline constexpr std::size_t held_kind_count      = 4;
inline constexpr std::string_view arrow_item     = "arrows";
inline constexpr std::size_t item_tier_count   = 5;

struct showcase_part final {
    std::string prefab;
    vec3f at{0.0f, 0.0f, 0.0f};
    vec3f turn_degrees{0.0f, 0.0f, 0.0f};
    bool mirror = false;
};

inline constexpr std::size_t showcase_part_limit = 4;

// см. docs/ENGINE.md#витрина-предмета
struct item_showcase final {
    std::vector<showcase_part> parts;
    float32 yaw_degrees   = 28.0f;
    float32 pitch_degrees = 22.0f;
    float32 roll_degrees  = 0.0f;
};

struct wear_spec final {
    item_slot slot  = item_slot::head;
    armor_line line = armor_line::none;
    item_kind holds = item_kind::none;
    bool two_handed = false;
    uint32 capacity = 0;
};

struct base_stats final {
    uint32 tier              = 1;
    float32 damage           = 0.0f;
    float32 armor            = 0.0f;
    float32 vitality         = 0.0f;
    float32 weight           = 0.0f;
    float32 block_threshold  = 0.0f;
    float32 block_durability = 0.0f;
};

struct stack_spec final {
    uint32 bag    = 1;
    uint32 pocket = 0;
};

struct use_spec final {
    item_use effect = item_use::none;
    float32 amount  = 0.0f;
};

struct item_looks final {
    std::vector<std::string> prefabs;
    item_showcase showcase;
};

struct item_template final {
    std::string id;
    wear_spec wear;
    base_stats stats;
    stack_spec stack;
    use_spec use;
    item_looks looks;

    [[nodiscard]] auto is_worn() const -> bool {
        return wear.slot != item_slot::none;
    }
};

struct item_rules final {
    float32 base_spread = 0.1f;
    std::array<float32, item_rarity_count> base_floor{-0.1f, -0.1f, -0.1f};
    std::array<attribute_kind, armor_line_count> line_attributes{};
    std::array<attribute_kind, held_kind_count> held_attributes{};
    float32 attribute_share = 0.8f;
    std::array<std::array<uint32, item_tier_count>, item_rarity_count> attribute_units{};
    std::array<uint32, item_rarity_count> first_tier{1, 1, 2};
    float32 crit_roll_chance = 0.5f;
    std::array<vec2f, item_rarity_count> crit_range{};
};

inline constexpr std::array<std::string_view, held_kind_count> held_names{
    "none", "sword", "shield", "bow",
};

struct item final {
    uint32 kind         = 0;
    uint32 count        = 1;
    item_rarity rarity  = item_rarity::common;
    float32 damage      = 0.0f;
    float32 armor       = 0.0f;
    float32 block_threshold  = 0.0f;
    float32 block_durability = 0.0f;
    attribute_kind attribute = attribute_kind::none;
    uint32 main_attribute    = 0;
    uint32 vitality_bonus    = 0;
    float32 crit_chance      = 0.0f;

    [[nodiscard]] auto operator==(const item&) const -> bool = default;
};

class item_catalog final {
public:
    [[nodiscard]] static auto parse(std::string_view text) -> std::expected<item_catalog, std::string>;
    [[nodiscard]] static auto load(const std::filesystem::path& file) -> std::expected<item_catalog, std::string>;

    [[nodiscard]] auto find(std::string_view id) const -> std::optional<uint32>;

    [[nodiscard]] auto arrow_kind() const -> std::optional<uint32> {
        return arrow_kind_;
    }

    [[nodiscard]] auto kinds() const -> std::span<const item_template> {
        return kinds_;
    }

    [[nodiscard]] auto kind(uint32 index) const -> const item_template& {
        return kinds_[index];
    }

    [[nodiscard]] auto rules() const -> const item_rules& {
        return rules_;
    }

    [[nodiscard]] auto highest_rarity(uint32 tier, item_rarity wanted) const -> item_rarity;
    [[nodiscard]] auto roll(
        uint32 kind_index, item_rarity wanted, dice& dice,
        attribute_kind attribute = attribute_kind::none
    ) const -> item;
    [[nodiscard]] auto plain(uint32 kind_index) const -> item;

private:
    std::vector<item_template> kinds_;
    item_rules rules_;
    std::optional<uint32> arrow_kind_;
};

class item_system final {
public:
    static constexpr std::string_view system_name = "items";

    item_system(ecs::world& w, item_catalog catalog, character_rules character);

    auto update(float32 delta_time) -> void;

    [[nodiscard]] auto catalog() const -> const item_catalog& {
        return catalog_;
    }

    [[nodiscard]] auto character() const -> const character_rules& {
        return character_;
    }

private:
    item_catalog catalog_;
    character_rules character_;
};

[[nodiscard]] auto name_of(item_slot slot) -> std::string_view;
[[nodiscard]] auto name_of(item_rarity rarity) -> std::string_view;
[[nodiscard]] auto name_of(armor_line line) -> std::string_view;

}  // namespace vw::game
