export module vw.physics:clock;

import std;

import vw.core;

// см. docs/physics-plan.md#кооператив-что-закладываем-сейчас
export namespace vw::physics {

class step_clock final {
public:
    static constexpr float32 step_seconds   = 1.0f / 60.0f;
    static constexpr uint32 most_owed_steps = 5;

    auto advance(float32 delta_seconds) -> void;
    auto take_step() -> uint64;

    [[nodiscard]] auto owes_step() const -> bool {
        return owed_seconds_ >= step_seconds;
    }

    [[nodiscard]] auto get_tick() const -> uint64 {
        return tick_;
    }

    [[nodiscard]] auto get_owed_seconds() const -> float32 {
        return owed_seconds_;
    }

    [[nodiscard]] auto into_step() const -> float32 {
        return std::clamp(owed_seconds_ / step_seconds, 0.0f, 1.0f);
    }

private:
    float32 owed_seconds_ = 0.0f;
    uint64 tick_          = 0;
};

}  // namespace vw::physics
