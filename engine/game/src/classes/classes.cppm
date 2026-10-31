export module vw.game:classes;

import std;

import vw.core;
import :effects;
import :abilities;
import :equipment;
import :items;
import :humanoid.dodge;
import :moves.table;
import :combat.rules;
import :combat.resource;
import :brain.mind;

// см. docs/architecture/game-combat.md#игра-и-бой
export namespace vw::game {

enum class class_kind : uint8 {
    none,
};

struct class_gear final {
    attribute_kind attribute = attribute_kind::none;
    float32 carry_capacity   = 0.0f;
    bool gathers_arrows      = false;
    std::vector<item_kind> holds;
    std::vector<std::string> kit;

    [[nodiscard]] auto allows(const item_template& kind) const -> bool {
        if (!kind.is_worn()) {
            return false;
        }
        if (kind.wear.slot != item_slot::weapon && kind.wear.slot != item_slot::offhand) {
            return true;
        }
        return holds.empty() || std::ranges::contains(holds, kind.wear.holds);
    }
};

struct class_ability final {
    ability_id id            = ability_id::fury;
    effect_kind effect       = effect_kind::fury;
    float32 cost             = 0.0f;
    float32 seconds          = 0.0f;
    float32 cooldown_seconds = 0.0f;
};

struct class_def final {
    std::string id;
    class_kind kind        = class_kind::none;
    resource_kind resource = resource_kind::none;
    loadout arms           = loadout::unarmed;
    dodge_kind dodge       = dodge_kind::roll;
    poise steadiness       = poise::none;
    float32 armor          = 0.0f;
    int32 health           = 100;
    class_gear gear;
    std::optional<class_ability> ability;
    brain_profile brain;
};

class class_catalog final {
public:
    class_catalog();

    [[nodiscard]] static auto parse(std::string_view text) -> std::expected<class_catalog, std::string>;
    [[nodiscard]] static auto load(const std::filesystem::path& file)
        -> std::expected<class_catalog, std::string>;

    [[nodiscard]] auto find(std::string_view id) const -> std::optional<class_kind>;
    [[nodiscard]] auto get(class_kind kind) const -> const class_def&;

    [[nodiscard]] auto defs() const -> std::span<const class_def> {
        return std::span{defs_}.subspan(1);
    }

private:
    std::vector<class_def> defs_;
};

}  // namespace vw::game
