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

}  // namespace vw::testing
