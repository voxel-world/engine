export module vw.game:humanoid.stamina;

import std;

import vw.core;
import vw.ecs;
import vw.world;

// см. docs/ENGINE.md#выносливость
export namespace vw::game {

class stamina_system;

struct stamina_tuning final {
    uint32 segments           = 1;
    float32 segment           = 100.0f;
    float32 regen             = 85.0f;
    float32 regen_delay       = 0.4f;
    float32 sprint_per_second = 20.0f;

    [[nodiscard]] auto most() const -> float32 {
        return segment * static_cast<float32>(segments);
    }
};

struct stamina_component final {
    [[nodiscard]] auto get_stamina() const -> float32 {
        return stamina_;
    }

    [[nodiscard]] auto get_rest_left() const -> float32 {
        return rest_left_;
    }

    [[nodiscard]] auto is_barred() const -> bool {
        return barred_;
    }

private:
    friend class stamina_system;

    float32 stamina_   = 0.0f;
    float32 rest_left_ = 0.0f;
    bool barred_       = false;
};

class stamina_system final {
public:
    static constexpr std::string_view system_name = "stamina";

    explicit stamina_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter) -> void;
    auto bar(ecs::entity fighter, bool barred) -> void;
    [[nodiscard]] auto can_pay(ecs::entity fighter, float32 amount) const -> bool;
    auto pay(ecs::entity fighter, float32 amount) -> bool;
    auto drain(ecs::entity fighter, float32 amount) -> bool;

    [[nodiscard]] auto tuning() -> stamina_tuning& {
        return tuning_;
    }

    [[nodiscard]] auto tuning() const -> const stamina_tuning& {
        return tuning_;
    }

private:
    ecs::world* world_;
    stamina_tuning tuning_;
};

}  // namespace vw::game
