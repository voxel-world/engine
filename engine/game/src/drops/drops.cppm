export module vw.game:drops;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import :equipment;
import :items;
import :outfit;

// см. docs/ENGINE.md#вещь-в-мире
export namespace vw::game {

class drop_system;

struct dropped_component final {
    [[nodiscard]] auto get_things() const -> std::span<const item> {
        return things_;
    }

    [[nodiscard]] auto get_shown() const -> ecs::entity {
        return shown_;
    }

    [[nodiscard]] auto is_bag() const -> bool {
        return bag_;
    }

private:
    friend class drop_system;

    std::vector<item> things_;
    ecs::entity shown_;
    bool bag_ = false;
};

struct drop_tuning final {
    std::string_view bag_prefab = "p_loot_bag";
    float32 least_side          = 4.0f;
    float32 held_tilt_degrees   = 90.0f;
    float32 ground_friction     = 500.0f;
    uint32 facings              = 4;
};

class drop_system final {
public:
    static constexpr std::string_view system_name = "drops";

    drop_system(ecs::world& w, asset::asset_storage& assets);

    auto update(float32 delta_time) -> void;

    auto drop(const vec3f& at, std::span<const item> things, const vec3f& toss = {0.0f, 0.0f, 0.0f}) -> ecs::entity;
    auto remove(ecs::entity dropped) -> void;

    [[nodiscard]] auto tuning() -> drop_tuning& {
        return tuning_;
    }

private:
    ecs::world* world_;
    asset::asset_storage* assets_;
    drop_tuning tuning_;
    std::mt19937 dice_{0x10075eedU};
};

}  // namespace vw::game
