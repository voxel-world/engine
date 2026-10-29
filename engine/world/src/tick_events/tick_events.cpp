module vw.world;

import std;
import vw.core;

namespace vw::ecs {
namespace detail {

auto next_tick_event_id() -> uint32 {
    static std::atomic<uint32> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace detail

auto tick_event_bus::forget_before(
    uint64 tick
) -> void {
    for (const auto& channel : channels_) {
        if (channel != nullptr) {
            channel->forget_before(tick);
        }
    }
}

}  // namespace vw::ecs
