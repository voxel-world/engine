export module vw.world:systems.scheduler;

import std;

import vw.core;
import vw.world.content;
import :ecs;

namespace vw::ecs::detail {

auto next_system_id() -> uint32;

struct system_slot {
    void* instance                 = nullptr;
    void (*update)(void*, float32) = nullptr;
    void (*show)(void*, float32)   = nullptr;
    void (*shutdown)(void*)        = nullptr;
    void (*destroy)(void*)         = nullptr;
    std::string_view name;
};

struct component_hook {
    void* system                  = nullptr;
    void (*invoke)(void*, entity) = nullptr;
};

using component_hook_table = std::vector<std::vector<component_hook>>;

}  // namespace vw::ecs::detail

export namespace vw::ecs {

enum class tick_stage : uint8 {
    intent,
    simulate,
    post_physics,
    pose,
    react,
    prepare,
    stream,
    shown
};

inline constexpr std::size_t tick_stage_count = 8;

inline constexpr std::array<tick_stage, 5> tick_stages{
    tick_stage::intent,
    tick_stage::simulate,
    tick_stage::post_physics,
    tick_stage::pose,
    tick_stage::react,
};

inline constexpr std::array<tick_stage, 3> frame_stages{
    tick_stage::prepare, tick_stage::stream, tick_stage::shown
};

template <typename... Cs>
struct component_list final {};

template <typename S>
auto system_id_of() -> uint32 {
    static const uint32 id = detail::next_system_id();
    return id;
}

template <typename S>
concept world_system = requires(S& s, float32 delta_time) {
    { S::system_name } -> std::convertible_to<std::string_view>;
    { s.update(delta_time) } -> std::same_as<void>;
};

template <typename S>
concept shows_each_frame = requires(S& s, float32 frame_seconds) {
    { s.show(frame_seconds) } -> std::same_as<void>;
};

template <typename S>
concept has_observed_components = requires { typename S::observed_components; };

struct system_timing {
    std::string_view name;
    tick_stage stage = tick_stage::intent;
    float32 ms       = 0.0f;
};

class system_scheduler final {
public:
    explicit system_scheduler(registry& reg);

    system_scheduler(const system_scheduler&)                    = delete;
    auto operator=(const system_scheduler&) -> system_scheduler& = delete;
    system_scheduler(system_scheduler&&)                         = delete;
    auto operator=(system_scheduler&&) -> system_scheduler&      = delete;

    auto validate_before(uint32 system_id, tick_stage stage) const -> void;
    auto add(
        uint32 system_id,
        tick_stage stage,
        const detail::system_slot& slot,
        std::optional<uint32> before = std::nullopt
    ) -> void;
    auto run(tick_stage stage, float32 seconds) -> void;
    auto open_frame() -> void;
    auto shutdown_all() noexcept -> void;
    auto destroy_all() noexcept -> void;

    [[nodiscard]] auto instance(
        uint32 system_id
    ) const -> void* {
        return system_id < instances_.size() ? instances_[system_id] : nullptr;
    }

    [[nodiscard]] auto timings() const -> std::span<const system_timing> {
        return timings_;
    }

    [[nodiscard]] auto actor_name(uint32 actor) const -> std::string_view;

private:
    [[nodiscard]] auto anchor_slot_(uint32 system_id, tick_stage stage) const -> uint32;

    registry* registry_;
    std::vector<detail::system_slot> slots_;
    std::vector<tick_stage> slot_stages_;
    std::vector<void*> instances_;
    std::array<std::vector<uint32>, tick_stage_count> order_;
    std::vector<system_timing> timings_;
    std::vector<uint32> timing_of_slot_;
};

}  // namespace vw::ecs
