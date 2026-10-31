export module vw.game:moves.table;

import std;

import vw.core;
import vw.ecs;
import :equipment;
import :abilities;

// см. docs/architecture/game-combat.md#игра-и-бой
export namespace vw::game {

struct sword_table final {
    bool chains     = true;
    bool charges    = true;
    bool whirls     = true;
    bool pommels    = true;
    bool telegraphs = false;

    [[nodiscard]] auto operator==(const sword_table&) const -> bool = default;
};

struct shield_table final {
    bool charges  = true;
    bool parries  = true;
    float32 block = 30.0f;
    float32 guard = 120.0f;

    [[nodiscard]] auto operator==(const shield_table&) const -> bool = default;
};

struct bow_table final {
    bool quick_shots = true;
    bool abilities   = true;

    [[nodiscard]] auto operator==(const bow_table&) const -> bool = default;
};

struct move_table final {
    sword_table sword;
    shield_table shield;
    bow_table bow;

    [[nodiscard]] auto operator==(const move_table&) const -> bool = default;
};

inline constexpr move_table skeleton_moves{
    .sword  = {.chains = true, .charges = false, .whirls = false, .pommels = false, .telegraphs = true},
    .shield = {.charges = false, .parries = false, .block = 8.0f, .guard = 40.0f},
    .bow    = {.quick_shots = false, .abilities = false},
};

enum class loadout : uint8 {
    unarmed,
    melee,
    bow,
};

enum class threat_kind : uint8 {
    none,
    strike,
    charge,
    shot,
};

// см. docs/architecture/game-ai.md#ии-и-арена
struct combat_tell_component final {
    threat_kind kind = threat_kind::none;
    vec3f aim{0.0f, 0.0f, 1.0f};
    uint32 id     = 0;
    bool warning  = false;
    bool imminent = false;
};

// см. docs/architecture/game-combat.md#игра-и-бой
struct move_set final {
    item_kind item = item_kind::none;
    loadout arms   = loadout::unarmed;
    std::function<void(ecs::entity, const move_table&)> grant;
    std::function<void(ecs::entity)> revoke;
    std::function<void(ecs::entity, ability_states&)> offer;
};

}  // namespace vw::game
