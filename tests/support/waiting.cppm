export module vw.testing:waiting;

import std;

import vw.core;

export namespace vw::testing {

inline constexpr int32 default_wait_steps = 4000;

template <class Done, class Step>
auto wait_until(
    Done&& done, Step&& step, int32 limit = default_wait_steps
) -> bool {
    for (int32 taken = 0; taken < limit && !done(); ++taken) {
        step();
    }
    return done();
}

inline constexpr std::chrono::seconds background_work_limit{60};

template <typename Done>
auto wait_for_background_work(
    Done&& done
) -> bool {
    const auto deadline = std::chrono::steady_clock::now() + background_work_limit;
    while (!done()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    return true;
}

}  // namespace vw::testing
