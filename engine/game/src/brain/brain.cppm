export module vw.game:brain;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :input.mapper;

// см. docs/ENGINE.md#мозг
export namespace vw::game {

class brain_system;

enum class brain_behavior : uint8 {
    melee,
};

enum class brain_state : uint8 {
    idle,
    chasing,
    striking,
    guarding,
};

struct brain_profile final {
    brain_behavior behavior      = brain_behavior::melee;
    float32 sight_range          = 700.0f;
    float32 forget_range         = 1000.0f;
    float32 strike_range         = 38.0f;
    float32 reach_range          = 54.0f;
    float32 first_strike_seconds = 0.3f;
    float32 strike_pause_seconds = 1.4f;
    uint32 heavy_every           = 3;
    uint32 combo_every           = 2;
    uint32 guard_every           = 2;
    float32 guard_seconds        = 1.5f;

    [[nodiscard]] auto operator==(const brain_profile&) const -> bool = default;
};

struct brain_wish final {
    std::optional<vec3f> go_to;
    std::optional<vec3f> face;
    bool strike = false;
    bool heavy  = false;
    bool guard  = false;
};

struct brain_component final {
    [[nodiscard]] auto get_profile() const -> const brain_profile& {
        return profile_;
    }

    [[nodiscard]] auto get_state() const -> brain_state {
        return state_;
    }

    [[nodiscard]] auto get_target() const -> ecs::entity {
        return target_;
    }

    [[nodiscard]] auto get_strike_count() const -> uint32 {
        return strikes_;
    }

private:
    friend class brain_system;

    brain_profile profile_;
    ecs::entity target_;
    float32 wait_left_        = 0.0f;
    float32 guard_left_       = 0.0f;
    float32 look_yaw_degrees_ = 0.0f;
    uint32 strikes_           = 0;
    uint32 plain_strikes_     = 0;
    input_action_mask held_   = 0;
    brain_state state_        = brain_state::idle;
    bool guard_owed_          = false;
    bool combo_owed_          = false;
};

class brain_system final {
public:
    static constexpr std::string_view system_name = "brain";

    explicit brain_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter, const brain_profile& profile = {}) -> void;
    auto revoke(ecs::entity fighter) -> void;

private:
    struct seen_fighter {
        ecs::entity fighter;
        vec3f position;
        uint8 side = 0;
    };

    struct written_frame {
        ecs::entity fighter;
        input_frame frame;
    };

    auto sense_(ecs::entity ent, brain_component& mind) const -> void;
    [[nodiscard]] auto decide_melee_(ecs::entity ent, brain_component& mind, float32 delta_time) const
        -> brain_wish;
    [[nodiscard]] auto steer_(ecs::entity ent, brain_component& mind, const brain_wish& wish) const
        -> input_frame;
    [[nodiscard]] auto place_of_(ecs::entity fighter) const -> const seen_fighter*;

    ecs::world* world_;
    std::vector<seen_fighter> seen_;
    std::vector<written_frame> frames_;
};

}  // namespace vw::game
