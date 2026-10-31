export module vw.game:drops.ground;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import :items;

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
export namespace vw::game {

class ground_item_system;

struct dropped_component final {
    using written_by = ground_item_system;

    dropped_component() = default;

    explicit dropped_component(const item& made)
        : thing{made} {}

    [[nodiscard]] auto get_rarity() const -> item_rarity {
        return thing.rarity;
    }

    [[nodiscard]] auto is_tossed() const -> bool {
        return tossed > 0.0f;
    }

    item thing;
    ecs::entity shown;
    float32 tossed = 0.0f;
};

struct tick_drop final {
    ecs::entity dropped;
    item thing;
    vec3f at{0.0f, 0.0f, 0.0f};
};

struct tick_pickup final {
    ecs::entity taker;
    item thing;
    vec3f at{0.0f, 0.0f, 0.0f};
};

struct ground_item_tuning final {
    std::string_view fallback_prefab = "p_loot_bag";
    float32 least_side               = 4.0f;
    float32 held_tilt_degrees        = 90.0f;
    uint32 facings                   = 4;
    float32 scatter_speed            = 45.0f;
    float32 scatter_lift             = 70.0f;
    float32 scatter_crowd            = 4.0f;
    float32 throw_spin               = 6.0f;
    float32 loot_height              = 14.0f;
    float32 toss_ahead               = 14.0f;
    float32 toss_speed               = 50.0f;
    float32 toss_lift                = 40.0f;
    float32 toss_keep_seconds        = 1.5f;
};

class ground_item_system final {
public:
    static constexpr std::string_view system_name = "ground_items";

    ground_item_system(ecs::world& w, asset::asset_storage& assets);

    auto update(float32 delta_time) -> void;

    auto drop(const vec3f& at, const item& thing, const vec3f& toss = {0.0f, 0.0f, 0.0f}) -> ecs::entity;
    auto scatter(const vec3f& at, std::span<const item> things) -> void;
    auto remove(ecs::entity dropped) -> void;
    auto pick_up(ecs::entity taker, ecs::entity dropped) -> uint32;
    auto toss(ecs::entity fighter, const item& thing) -> ecs::entity;

    [[nodiscard]] auto tuning() -> ground_item_tuning& {
        return tuning_;
    }

private:
    ecs::world* world_;
    asset::asset_storage* assets_;
    ground_item_tuning tuning_;
    ecs::tick_event_cursor use_cursor_;
};

}  // namespace vw::game
