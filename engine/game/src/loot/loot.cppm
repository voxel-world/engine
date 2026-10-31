export module vw.game:loot;

import std;

import vw.core;
import :dice;
import :equipment;
import :items;
import :classes;

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
export namespace vw::game {

enum class loot_origin : uint8 {
    creature,
    chest,
};

enum class loot_rank : uint8 {
    common,
    elite,
    boss,
};

struct loot_place final {
    uint32 floor = 0;

    [[nodiscard]] auto is_surface() const -> bool {
        return floor == 0;
    }
};

struct loot_source final {
    loot_origin origin = loot_origin::creature;
    std::string_view who;
    item_kind arms = item_kind::none;
    loot_rank rank = loot_rank::common;
    uint32 tier    = 1;
    loot_place place;
    std::string_view region;
};

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
struct loot_identity_component final {
    std::string kind;
    loot_rank rank = loot_rank::common;
};

struct loot_entry final {
    float32 chance       = 1.0f;
    float32 older_chance = 0.0f;
    uint32 least         = 1;
    uint32 most          = 1;
    bool gear            = false;
    uint32 kind          = 0;
    std::array<float32, item_rarity_count> rarity_weights{1.0f, 0.0f, 0.0f};
    std::vector<std::pair<class_kind, float32>> class_chance;

    [[nodiscard]] auto chance_for(class_kind wearer) const -> float32 {
        const auto found = std::ranges::find(class_chance, wearer, &std::pair<class_kind, float32>::first);
        return found != class_chance.end() ? found->second : chance;
    }
};

struct loot_table final {
    std::string id;
    std::vector<loot_entry> entries;
};

struct loot_rule final {
    std::optional<loot_origin> origin;
    std::string who;
    std::optional<item_kind> arms;
    std::optional<loot_rank> rank;
    uint32 tier_from  = 1;
    uint32 tier_to    = item_tier_count;
    uint32 floor_from = 0;
    uint32 floor_to   = std::numeric_limits<uint32>::max();
    std::string region;
    bool extra   = false;
    uint32 table = 0;

    [[nodiscard]] auto suits(const loot_source& source) const -> bool {
        return (!origin || *origin == source.origin) && (who.empty() || who == source.who) &&
            (!arms || *arms == source.arms) && (!rank || *rank == source.rank) &&
            source.tier >= tier_from && source.tier <= tier_to &&
            source.place.floor >= floor_from && source.place.floor <= floor_to &&
            (region.empty() || region == source.region);
    }
};

class loot_catalog final {
public:
    [[nodiscard]] static auto parse(
        std::string_view text, const item_catalog& items, const class_catalog& classes
    ) -> std::expected<loot_catalog, std::string>;
    [[nodiscard]] static auto load(
        const std::filesystem::path& file, const item_catalog& items, const class_catalog& classes
    ) -> std::expected<loot_catalog, std::string>;

    [[nodiscard]] auto tables() const -> std::span<const loot_table> {
        return tables_;
    }

    [[nodiscard]] auto rules() const -> std::span<const loot_rule> {
        return rules_;
    }

    [[nodiscard]] auto class_share() const -> float32 {
        return class_share_;
    }

    [[nodiscard]] auto last_common_tier() const -> uint32 {
        return last_common_tier_;
    }

    auto tables_for(const loot_source& source, std::vector<uint32>& chosen) const -> void;
    auto roll(
        const loot_source& source, const item_catalog& items, const class_def& wearer, dice& dice,
        std::vector<item>& into
    ) const -> void;

private:
    auto roll_gear_(
        const loot_entry& entry, uint32 tier, const item_catalog& items, const class_gear* wearer, dice& dice,
        std::vector<item>& into
    ) const -> void;

    std::vector<loot_table> tables_;
    std::vector<loot_rule> rules_;
    float32 class_share_     = 0.75f;
    uint32 last_common_tier_ = 2;
};

}  // namespace vw::game
