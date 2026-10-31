export module vw.game:layers;

import std;

import vw.core;
import vw.ecs;
import vw.world;

// см. docs/architecture/game-combat.md#игра-и-бой
export namespace vw::game {

struct game_layers final {
    [[nodiscard]] static auto from(
        ecs::layer_table& table
    ) -> game_layers {
        return {
            .projectile = table.ensure("projectile"),
            .limb       = table.ensure("limb"),
            .hurtbox    = table.ensure("hurtbox"),
            .hitbox     = table.ensure("hitbox"),
        };
    }

    ecs::layer_mask projectile = 0;
    ecs::layer_mask limb       = 0;
    ecs::layer_mask hurtbox    = 0;
    ecs::layer_mask hitbox     = 0;
};

}  // namespace vw::game
