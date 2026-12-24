export module vw.core:time.timing;

import std;

import :types;

export namespace vw {

template <typename F>
auto measure_ms(
    F&& fn
) -> float32 {
    using clock      = std::chrono::high_resolution_clock;
    const auto start = clock::now();
    fn();
    return std::chrono::duration<float32>(clock::now() - start).count() * 1000.0F;
}

class frame_budget {
public:
    using clock = std::chrono::steady_clock;

    auto start(
        float32 ms, float32 pace = 1.0F
    ) -> void {
        pace_    = pace;
        allowed_ = std::chrono::duration_cast<clock::duration>(
            std::chrono::duration<float32, std::milli>(ms * pace)
        );
        spent_ = clock::duration::zero();
    }

    [[nodiscard]] auto pace() const -> float32 {
        return pace_;
    }

    [[nodiscard]] auto has_time() const -> bool {
        return spent_ < allowed_;
    }

    [[nodiscard]] auto left() const -> clock::duration {
        return allowed_ - spent_;
    }

    [[nodiscard]] auto spent_ms() const -> float32 {
        return std::chrono::duration<float32, std::milli>(spent_).count();
    }

    auto spend(
        clock::duration taken
    ) -> void {
        spent_ += taken;
    }

private:
    clock::duration allowed_ = clock::duration::max();
    clock::duration spent_   = clock::duration::zero();
    float32 pace_            = 1.0F;
};

class budget_slice {
public:
    using clock = frame_budget::clock;

    budget_slice(
        frame_budget& frame, float32 own_ms
    )
        : frame_{&frame}
        , began_{clock::now()}
        , own_{std::chrono::duration_cast<clock::duration>(
              std::chrono::duration<float32, std::milli>(own_ms * frame.pace())
          )} {}

    ~budget_slice() {
        frame_->spend(clock::now() - began_);
    }

    budget_slice(const budget_slice&)                    = delete;
    auto operator=(const budget_slice&) -> budget_slice& = delete;
    budget_slice(budget_slice&&)                         = delete;
    auto operator=(budget_slice&&) -> budget_slice&      = delete;

    auto done_one() -> void {
        worked_ = true;
    }

    [[nodiscard]] auto worked() const -> bool {
        return worked_;
    }

    [[nodiscard]] auto exhausted() const -> bool {
        if (!worked_) {
            return false;
        }
        const auto taken = clock::now() - began_;
        return taken >= own_ || taken >= frame_->left();
    }

private:
    frame_budget* frame_;
    clock::time_point began_;
    clock::duration own_;
    bool worked_ = false;
};

inline constexpr float32 streaming_pace_frame_ms = 2.5F;
inline constexpr float32 streaming_pace_most     = 6.0F;

[[nodiscard]] constexpr auto streaming_pace(
    float32 frame_ms
) -> float32 {
    return std::clamp(frame_ms / streaming_pace_frame_ms, 1.0F, streaming_pace_most);
}

}  // namespace vw
