export module vw.core:timing;

import std;

import :types;

export namespace vw {

template <typename F>
auto measure_ms(F&& fn) -> float32 {
    using clock = std::chrono::high_resolution_clock;
    const auto start = clock::now();
    fn();
    return std::chrono::duration<float32>(clock::now() - start).count() * 1000.0F;
}

// см. docs/optimization.md#общий-бюджет-загрузки
class frame_budget {
public:
    using clock = std::chrono::steady_clock;

    auto start(float32 ms) -> void {
        deadline_ = clock::now() + std::chrono::duration_cast<clock::duration>(
                                       std::chrono::duration<float32, std::milli>(ms)
                                   );
    }

    [[nodiscard]] auto has_time() const -> bool {
        return deadline_ == clock::time_point::max() || clock::now() < deadline_;
    }

private:
    clock::time_point deadline_ = clock::time_point::max();
};

class budget_slice {
public:
    using clock = frame_budget::clock;

    budget_slice(const frame_budget& frame, float32 own_ms)
        : frame_{&frame}
        , own_end_{clock::now() + std::chrono::duration_cast<clock::duration>(
                                      std::chrono::duration<float32, std::milli>(own_ms)
                                  )} {}

    auto done_one() -> void {
        worked_ = true;
    }

    [[nodiscard]] auto worked() const -> bool {
        return worked_;
    }

    [[nodiscard]] auto exhausted() const -> bool {
        return worked_ && (clock::now() >= own_end_ || !frame_->has_time());
    }

private:
    const frame_budget* frame_;
    clock::time_point own_end_;
    bool worked_ = false;
};

}  // namespace vw
