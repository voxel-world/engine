export module vw.game:interaction;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :input.mapper;

// см. docs/ENGINE.md#взаимодействие
export namespace vw::game {

class interaction_system;

struct interactable_component final {
    [[nodiscard]] auto get_reach() const -> float32 {
        return reach_;
    }

private:
    friend class interaction_system;

    float32 reach_ = 0.0f;
};

struct interaction_tuning final {
    float32 reach      = 40.0f;
    float32 aim_slack  = 2.0f;
    float32 aim_cone_degrees = 9.0f;
    float32 eye_height = 30.0f;
};

struct interaction_use final {
    ecs::entity actor;
    ecs::entity target;
};

class interaction_system final {
public:
    static constexpr std::string_view system_name = "interaction";

    explicit interaction_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto offer(ecs::entity target, float32 reach = 0.0f) -> void;

    [[nodiscard]] auto focus_of(ecs::entity actor, const input_frame& frame) const -> ecs::entity;

    [[nodiscard]] auto uses() const -> std::span<const interaction_use> {
        return uses_;
    }

    [[nodiscard]] auto tuning() -> interaction_tuning& {
        return tuning_;
    }

private:
    [[nodiscard]] auto standing_of_(ecs::entity actor) const -> const ecs::transform_component*;
    [[nodiscard]] auto reaches_(
        const vec3f& from,
        const interactable_component& offered,
        const ecs::transform_component& placed
    ) const -> bool;
    [[nodiscard]] auto still_reaches_(ecs::entity actor, ecs::entity target) const -> bool;

    ecs::world* world_;
    interaction_tuning tuning_;
    std::vector<interaction_use> uses_;
};

}  // namespace vw::game
