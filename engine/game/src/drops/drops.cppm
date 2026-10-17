export module vw.game:drops;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import :equipment;
import :interaction;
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

// см. docs/ENGINE.md#сундук
struct chest_component final {
    static constexpr std::size_t slots = 8;

    [[nodiscard]] auto get_contents() const -> std::span<const std::optional<item>> {
        return contents_;
    }

    [[nodiscard]] auto is_open() const -> bool {
        return opened_;
    }

private:
    friend class drop_system;

    std::array<std::optional<item>, slots> contents_{};
    uint32 tier_ = 1;
    bool opened_ = false;
    bool rolled_ = false;
};

struct drop_tuning final {
    std::string_view fallback_prefab = "p_loot_bag";
    float32 least_side               = 4.0f;
    float32 held_tilt_degrees        = 90.0f;
    float32 ground_friction          = 500.0f;
    uint32 facings                   = 4;
    float32 scatter_speed            = 45.0f;
    float32 scatter_lift             = 70.0f;
    float32 scatter_crowd            = 4.0f;
    float32 support_share            = 0.6f;
    float32 support_skin             = 1.0f;
    float32 slide_speed              = 40.0f;
    float32 kick_share               = 0.9f;
    float32 kick_lift                = 30.0f;
    float32 kick_least_speed         = 10.0f;
    float32 kick_most_speed          = 100.0f;
    float32 loot_height              = 14.0f;
    std::string_view lid_open_parameter = "open";
    float32 toss_ahead               = 14.0f;
    float32 toss_speed               = 50.0f;
    float32 toss_lift                = 40.0f;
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
    auto toss(ecs::entity fighter, const item& thing) -> ecs::entity;

    auto make_chest(ecs::entity chest, std::string_view prefab, uint32 tier = 1) -> void;
    auto open(ecs::entity opener, ecs::entity chest) -> bool;
    auto close(ecs::entity chest) -> void;
    auto take(ecs::entity taker, ecs::entity chest, std::size_t index, std::optional<std::size_t> into = std::nullopt)
        -> uint32;
    auto store(
        ecs::entity giver, std::size_t bag_index, ecs::entity chest, std::optional<std::size_t> into = std::nullopt
    ) -> uint32;
    auto store(ecs::entity giver, item_slot slot, ecs::entity chest, std::optional<std::size_t> into = std::nullopt)
        -> uint32;
    auto shift(ecs::entity chest, std::size_t from, std::size_t to) -> bool;
    auto take_out(ecs::entity chest, std::size_t index) -> std::optional<item>;

    [[nodiscard]] auto opened() const -> std::span<const interaction_use> {
        return opened_;
    }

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
    auto pick_up_kept_arrows_() -> void;
    auto pin_(ecs::entity stuck, const item& thing) -> void;
    auto yield_to_walkers_() -> void;
    auto loot_slain_(ecs::entity slain, ecs::entity slayer) -> void;
    auto spill_fallen_() -> void;
    auto roll_(const loot_source& source, ecs::entity receiver) -> void;
    auto show_lid_(ecs::entity chest, bool open) -> void;
    [[nodiscard]] auto room_in_(const chest_component& chest, const item& thing) const -> uint32;
    auto put_(chest_component& chest, const item& thing, std::optional<std::size_t> into) -> uint32;

    ecs::world* world_;
    asset::asset_storage* assets_;
    drop_tuning tuning_;
    loot_catalog loot_;
    std::vector<item> looted_;
    std::vector<resting> resting_;
    std::vector<walker> walkers_;
    std::vector<ecs::entity> fallen_;
    std::vector<interaction_use> opened_;
    std::mt19937 dice_{0x10075eedU};
};

}  // namespace vw::game
