module vw.world;

import std;
import vw.core;
import vw.ecs;

namespace vw::ecs {
namespace detail {

auto next_system_id() -> uint32 {
    static std::atomic<uint32> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace detail

system_scheduler::system_scheduler(
    registry& reg
)
    : registry_{&reg} {}

auto system_scheduler::add(
    uint32 system_id, tick_stage stage, const detail::system_slot& slot
) -> void {
    if (instance(system_id) != nullptr) {
        throw std::logic_error("the system is already added to this world");
    }
    if (system_id >= instances_.size()) {
        instances_.resize(static_cast<std::size_t>(system_id) + 1, nullptr);
    }
    instances_[system_id] = slot.instance;

    const auto at = static_cast<uint32>(slots_.size());
    slots_.push_back(slot);
    slot_stages_.push_back(stage);
    order_[std::to_underlying(stage)].push_back(at);
    if (slot.show != nullptr && stage != tick_stage::shown) {
        order_[std::to_underlying(tick_stage::shown)].push_back(at);
    }

    timings_.clear();
    timing_of_slot_.assign(slots_.size(), 0);
    for (std::size_t i = 0; i < tick_stage_count; ++i) {
        for (const uint32 one : order_[i]) {
            if (std::to_underlying(slot_stages_[one]) != i) {
                continue;
            }
            timing_of_slot_[one] = static_cast<uint32>(timings_.size());
            timings_.push_back({.name = slots_[one].name, .stage = slot_stages_[one]});
        }
    }
}

auto system_scheduler::run(
    tick_stage stage, float32 seconds
) -> void {
    const bool showing = stage == tick_stage::shown;
    for (const uint32 one : order_[std::to_underlying(stage)]) {
        const auto& slot = slots_[one];
        const auto step  = showing && slot.show != nullptr ? slot.show : slot.update;
        registry_->set_change_actor(one);
        timings_[timing_of_slot_[one]].ms += measure_ms([&] { step(slot.instance, seconds); });
    }
}

auto system_scheduler::open_frame() -> void {
    for (auto& timing : timings_) {
        timing.ms = 0.0f;
    }
}

auto system_scheduler::shutdown_all() noexcept -> void {
    for (const auto& slot : slots_ | std::views::reverse) {
        if (slot.shutdown != nullptr) {
            slot.shutdown(slot.instance);
        }
    }
}

auto system_scheduler::destroy_all() noexcept -> void {
    for (auto& slot : slots_ | std::views::reverse) {
        slot.destroy(slot.instance);
        slot.instance = nullptr;
    }
    std::ranges::fill(instances_, nullptr);
}

auto system_scheduler::actor_name(
    uint32 actor
) const -> std::string_view {
    return actor < slots_.size() ? slots_[actor].name : std::string_view{};
}

}  // namespace vw::ecs
