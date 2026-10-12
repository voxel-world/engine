export module vw.game:items;

import std;

import vw.core;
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
};

inline constexpr std::size_t item_slot_count = 6;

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
inline constexpr std::size_t item_tier_count   = 5;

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
    std::vector<std::string> prefabs;
};

struct item_rules final {
    float32 base_spread = 0.1f;
    std::array<std::array<uint32, item_tier_count>, item_rarity_count> attribute_units{};
    std::array<uint32, item_rarity_count> first_tier{1, 1, 2};
    float32 crit_roll_chance = 0.5f;
    std::array<vec2f, item_rarity_count> crit_range{};
};

struct item final {
    uint32 kind         = 0;
    item_rarity rarity  = item_rarity::common;
    float32 damage      = 0.0f;
    float32 armor       = 0.0f;
    float32 block_threshold  = 0.0f;
    float32 block_durability = 0.0f;
    uint32 main_attribute = 0;
    uint32 vitality_bonus = 0;
    float32 crit_chance   = 0.0f;

    [[nodiscard]] auto operator==(const item&) const -> bool = default;
};

class item_catalog final {
public:
    [[nodiscard]] static auto parse(std::string_view text) -> std::expected<item_catalog, std::string>;
    [[nodiscard]] static auto load(const std::filesystem::path& file) -> std::expected<item_catalog, std::string>;

    [[nodiscard]] auto find(std::string_view id) const -> std::optional<uint32>;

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
    [[nodiscard]] auto roll(uint32 kind_index, item_rarity wanted, std::mt19937& dice) const -> item;
    [[nodiscard]] auto plain(uint32 kind_index) const -> item;

private:
    std::vector<item_template> kinds_;
    item_rules rules_;
};

[[nodiscard]] auto name_of(item_slot slot) -> std::string_view;
[[nodiscard]] auto name_of(item_rarity rarity) -> std::string_view;
[[nodiscard]] auto name_of(armor_line line) -> std::string_view;

}  // namespace vw::game
