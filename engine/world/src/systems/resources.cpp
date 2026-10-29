module vw.world;

import std;
import vw.core;

namespace vw::ecs {
namespace detail {

auto next_resource_id() -> uint32 {
    static std::atomic<uint32> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace detail

resource_store::~resource_store() {
    for (const uint32 id : order_ | std::views::reverse) {
        auto& held = held_[id];
        held.destroy(held.value);
        held.value = nullptr;
    }
}

}  // namespace vw::ecs
