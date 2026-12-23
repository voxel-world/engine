export module vw.game:drops.loot_drop;

import std;

import vw.core;
import vw.world;
import :items;
import :loot;
import :dice;

export namespace vw::game {

class loot_drop_system final {
public:
    static constexpr std::string_view system_name = "loot_drop";

    loot_drop_system(ecs::world& w, loot_catalog loot = {});

    auto update(float32 delta_time) -> void;

    auto loot(
        const vec3f& at, const loot_source& source, ecs::entity receiver = ecs::invalid_entity
    ) -> uint32;
    [[nodiscard]] auto roll(const loot_source& source, ecs::entity receiver)
        -> std::span<const item>;
    [[nodiscard]] auto roll(const loot_source& source, ecs::entity receiver, dice& with)
        -> std::span<const item>;

    [[nodiscard]] auto loot_rules() const -> const loot_catalog& {
        return loot_;
    }

private:
    auto loot_slain_(ecs::entity slain, ecs::entity slayer) -> void;
    auto spill_fallen_() -> void;

    ecs::world* world_;
    loot_catalog loot_;
    std::vector<item> looted_;
    std::vector<ecs::entity> fallen_;
    ecs::tick_event_cursor death_cursor_;
};

}  // namespace vw::game
