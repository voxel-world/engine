export module vw.game:items;

import std;

import vw.core;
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

struct item_template final {
    std::string id;
    item_slot slot    = item_slot::head;
    armor_line line   = armor_line::none;
    item_kind holds   = item_kind::none;
    uint32 tier       = 1;
    float32 damage    = 0.0f;
    float32 armor     = 0.0f;
    float32 vitality  = 0.0f;
    float32 weight    = 0.0f;
    float32 block_threshold  = 0.0f;
    float32 block_durability = 0.0f;
    bool two_handed   = false;
    uint32 stack        = 1;
    uint32 pocket_stack = 0;
    uint32 capacity     = 0;
    item_use use        = item_use::none;
    float32 use_amount  = 0.0f;
    std::vector<std::string> prefabs;
    item_showcase showcase;

    [[nodiscard]] auto is_worn() const -> bool {
        return slot != item_slot::none;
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

struct character_rules final {
    float32 base_health         = 20.0f;
    float32 health_per_vitality = 10.0f;
    float32 body_vitality       = 4.0f;
    float32 base_crit           = 0.05f;
    float32 crit_cap            = 0.35f;
    float32 carry_capacity      = 40.0f;
    float32 loaded_from         = 0.5f;
    float32 loaded_pace         = 0.9f;
    float32 overloaded_pace     = 0.6f;
    float32 dash_weight         = 10.0f;
    uint32 bag_slots            = 8;
};

inline constexpr std::size_t gear_class_count = 3;
inline constexpr std::array<std::string_view, gear_class_count> gear_class_names{"none", "warrior", "archer"};
inline constexpr std::array<std::string_view, held_kind_count> held_names{
    "none", "sword", "shield", "bow",
};

struct class_gear final {
    attribute_kind attribute = attribute_kind::none;
    float32 carry_capacity   = 0.0f;
    bool gathers_arrows      = false;
    std::vector<item_kind> holds;
    std::vector<uint32> kit;

    [[nodiscard]] auto allows(const item_template& kind) const -> bool {
        if (!kind.is_worn()) {
            return false;
        }
        if (kind.slot != item_slot::weapon && kind.slot != item_slot::offhand) {
            return true;
        }
        return holds.empty() || std::ranges::contains(holds, kind.holds);
    }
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

    [[nodiscard]] auto character() const -> const character_rules& {
        return character_;
    }

    [[nodiscard]] auto gear_of(std::size_t class_index) const -> const class_gear& {
        return gear_[class_index < gear_class_count ? class_index : 0];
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
    character_rules character_;
    std::array<class_gear, gear_class_count> gear_;
    std::optional<uint32> arrow_kind_;
};

[[nodiscard]] auto name_of(item_slot slot) -> std::string_view;
[[nodiscard]] auto name_of(item_rarity rarity) -> std::string_view;
[[nodiscard]] auto name_of(armor_line line) -> std::string_view;

}  // namespace vw::game
