module vw.world;

import std;
import vw.core;

namespace vw::physics {

auto step_clock::advance(
    float32 delta_seconds
) -> void {
    owed_seconds_ = std::min(
        owed_seconds_ + std::max(delta_seconds, 0.0f),
        step_seconds * static_cast<float32>(most_owed_steps)
    );
}

auto step_clock::take_step() -> uint64 {
    owed_seconds_ -= step_seconds;
    return ++tick_;
}

}  // namespace vw::physics
