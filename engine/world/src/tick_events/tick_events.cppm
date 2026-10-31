export module vw.world:tick_events;

import std;

import vw.core;

namespace vw::ecs::detail {

auto next_tick_event_id() -> uint32;

}  // namespace vw::ecs::detail

// см. docs/architecture/world-systems.md#события-тика
export namespace vw::ecs {

inline constexpr uint64 tick_event_kept_ticks = 60;

template <typename T>
class tick_event_channel;

class tick_event_cursor final {
private:
    template <typename T>
    friend class tick_event_channel;

    uint64 next_ = 0;
};

class tick_event_channel_base {
public:
    tick_event_channel_base()                                                = default;
    tick_event_channel_base(const tick_event_channel_base&)                  = delete;
    auto operator=(const tick_event_channel_base&) -> tick_event_channel_base& = delete;
    virtual ~tick_event_channel_base()                                       = default;

    virtual auto forget_before(uint64 tick) -> void = 0;
};

template <typename T>
class tick_event_channel final : public tick_event_channel_base {
public:
    auto post(
        uint64 tick, T body
    ) -> void {
        ticks_.push_back(tick);
        bodies_.push_back(std::move(body));
    }

    [[nodiscard]] auto read(
        tick_event_cursor& cursor
    ) const -> std::span<const T> {
        const uint64 from = std::max(cursor.next_, first_);
        cursor.next_      = first_ + bodies_.size();
        return std::span{bodies_}.subspan(static_cast<std::size_t>(from - first_));
    }

    auto forget_before(
        uint64 tick
    ) -> void override {
        const auto kept = std::ranges::lower_bound(ticks_, tick);
        const auto gone = kept - ticks_.begin();
        ticks_.erase(ticks_.begin(), kept);
        bodies_.erase(bodies_.begin(), bodies_.begin() + gone);
        first_ += static_cast<uint64>(gone);
    }

private:
    std::vector<uint64> ticks_;
    std::vector<T> bodies_;
    uint64 first_ = 0;
};

template <typename T>
auto tick_event_id_of() -> uint32 {
    static const uint32 id = detail::next_tick_event_id();
    return id;
}

class tick_event_bus final {
public:
    template <typename T>
    auto post(
        uint64 tick, T body
    ) -> void {
        channel_<T>().post(tick, std::move(body));
    }

    template <typename T>
    [[nodiscard]] auto read(
        tick_event_cursor& cursor
    ) const -> std::span<const T> {
        const uint32 id = tick_event_id_of<T>();
        if (id >= channels_.size() || channels_[id] == nullptr) {
            return {};
        }
        return static_cast<const tick_event_channel<T>&>(*channels_[id]).read(cursor);
    }

    auto forget_before(uint64 tick) -> void;

private:
    template <typename T>
    auto channel_() -> tick_event_channel<T>& {
        const uint32 id = tick_event_id_of<T>();
        if (id >= channels_.size()) {
            channels_.resize(static_cast<std::size_t>(id) + 1);
        }
        if (channels_[id] == nullptr) {
            channels_[id] = std::make_unique<tick_event_channel<T>>();
        }
        return static_cast<tick_event_channel<T>&>(*channels_[id]);
    }

    std::vector<std::unique_ptr<tick_event_channel_base>> channels_;
};

}  // namespace vw::ecs
