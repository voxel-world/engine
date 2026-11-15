export module vw.game:abilities;

import std;

import vw.core;
import vw.world;
import :commands;
import :combat.resource;

export namespace vw::game {

enum class ability_id : uint8 {
    whirl,
    pommel,
    charge,
    volley,
    pin,
    backstep,
    fury,
    focus,
};

[[nodiscard]] constexpr auto action_of(
    ability_slot slot
) -> command_action {
    switch (slot) {
        case ability_slot::first:
            return command_action::ability_1;
        case ability_slot::second:
            return command_action::ability_2;
        case ability_slot::third:
            return command_action::ability_3;
        case ability_slot::class_ability:
            break;
    }
    return command_action::ability_class;
}

struct ability_def final {
    ability_id id{};
    std::string_view name;
    ability_slot slot = ability_slot::first;
    std::string_view icon;

    [[nodiscard]] constexpr auto action() const -> command_action {
        return action_of(slot);
    }
};

inline constexpr auto ability_defs = std::to_array<ability_def>({
    {.id = ability_id::whirl, .name = "whirl", .slot = ability_slot::first, .icon = "icon_whirl"},
    {.id   = ability_id::pommel,
     .name = "pommel",
     .slot = ability_slot::second,
     .icon = "icon_pommel"},
    {.id   = ability_id::charge,
     .name = "charge",
     .slot = ability_slot::third,
     .icon = "icon_charge"},
    {.id   = ability_id::volley,
     .name = "volley",
     .slot = ability_slot::first,
     .icon = "icon_volley"},
    {.id = ability_id::pin, .name = "pin", .slot = ability_slot::second, .icon = "icon_pin"},
    {.id   = ability_id::backstep,
     .name = "backstep",
     .slot = ability_slot::third,
     .icon = "icon_backstep"},
    {.id   = ability_id::fury,
     .name = "fury",
     .slot = ability_slot::class_ability,
     .icon = "icon_fury"},
    {.id   = ability_id::focus,
     .name = "focus",
     .slot = ability_slot::class_ability,
     .icon = "icon_focus"},
});

[[nodiscard]] constexpr auto ability_def_of(
    ability_id id
) -> const ability_def& {
    return ability_defs[std::to_underlying(id)];
}

struct ability_state final {
    ability_id id{};
    float32 cost         = 0.0f;
    float32 seconds_left = 0.0f;
    float32 seconds_full = 0.0f;
    float32 active_left  = 0.0f;
    bool held            = false;
    bool affordable      = true;
    bool stocked         = true;

    [[nodiscard]] auto is_ready() const -> bool {
        return held && affordable && stocked && seconds_left <= 0.0f && active_left <= 0.0f;
    }
};

using ability_states = std::array<ability_state, ability_slot_count>;

auto offer(ability_states& offered, ability_id id, float32 cost) -> ability_state&;

[[nodiscard]] auto abilities_of(const ecs::world& w, ecs::entity fighter) -> ability_states;

}  // namespace vw::game
