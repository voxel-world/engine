export module vw.game:drops;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import :equipment;
import :items;
import :loot;
import :outfit;

// см. docs/ENGINE.md#вещь-в-мире
export namespace vw::game {

class drop_system;

struct dropped_component final {
    [[nodiscard]] auto get_thing() const -> const item& {
        return thing_;
    }

    [[nodiscard]] auto get_shown() const -> ecs::entity {
        return shown_;
    }

    [[nodiscard]] auto get_rarity() const -> item_rarity {
        return thing_.rarity;
    }

private:
    friend class drop_system;

    item thing_;
    ecs::entity shown_;
};

struct drop_tuning final {
    std::string_view fallback_prefab = "p_loot_bag";
    float32 least_side               = 4.0f;
    float32 held_tilt_degrees        = 90.0f;
    float32 ground_friction          = 500.0f;
    uint32 facings                   = 4;
    float32 scatter_speed            = 45.0f;
    float32 scatter_lift             = 70.0f;
    float32 support_share            = 0.6f;
    float32 support_skin             = 1.0f;
    float32 slide_speed              = 40.0f;
    float32 kick_share               = 0.9f;
    float32 kick_lift                = 30.0f;
    float32 kick_least_speed         = 10.0f;
    float32 kick_most_speed          = 100.0f;
    float32 loot_height              = 14.0f;
};

class drop_system final {
public:
    static constexpr std::string_view system_name = "drops";

    drop_system(ecs::world& w, asset::asset_storage& assets, loot_catalog loot = {});

    auto update(float32 delta_time) -> void;

    auto drop(const vec3f& at, const item& thing, const vec3f& toss = {0.0f, 0.0f, 0.0f}) -> ecs::entity;
    auto scatter(const vec3f& at, std::span<const item> things) -> void;
    auto remove(ecs::entity dropped) -> void;
    auto pick_up(ecs::entity taker, ecs::entity dropped) -> uint32;
    auto loot(const vec3f& at, const loot_source& source, ecs::entity receiver = ecs::invalid_entity) -> uint32;

    [[nodiscard]] auto loot_rules() const -> const loot_catalog& {
        return loot_;
    }

    [[nodiscard]] auto tuning() -> drop_tuning& {
        return tuning_;
    }

private:
    struct resting final {
        ecs::entity thing;
        vec3f centre;
        vec3f half;
        vec3f velocity;
        bool grounded = false;
    };

    struct walker final {
        vec3f centre;
        vec3f half;
        vec3f velocity;
    };

    auto slide_off_small_supports_() -> void;
    auto yield_to_walkers_() -> void;
    auto loot_slain_(ecs::entity slain, ecs::entity slayer) -> void;

    ecs::world* world_;
    asset::asset_storage* assets_;
    drop_tuning tuning_;
    loot_catalog loot_;
    std::vector<item> looted_;
    std::vector<resting> resting_;
    std::vector<walker> walkers_;
    std::mt19937 dice_{0x10075eedU};
};

}  // namespace vw::game
