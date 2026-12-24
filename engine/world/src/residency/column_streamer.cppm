export module vw.world:residency.column_streamer;

import std;

import vw.core;
import :residency.shells;

export namespace vw::ecs {

// см. docs/architecture/world.md#резидентность
class column_streamer {
public:
    static constexpr uint32 columns_per_frame = 512;

    auto plan(const residency_planner& planner) -> void;
    auto rewind() -> void;
    auto clear() -> void;

    auto begin_frame() -> void;
    [[nodiscard]] auto next() -> std::optional<vec2i>;

    [[nodiscard]] auto left() const -> uint32 {
        return static_cast<uint32>(order_.size() - cursor_);
    }
    [[nodiscard]] auto is_done() const -> bool {
        return cursor_ == order_.size();
    }

private:
    struct ranked_column {
        int64 distance = 0;
        vec2i column{};
    };

    std::vector<ranked_column> order_;
    std::size_t cursor_ = 0;
    uint32 allowance_   = columns_per_frame;
};

}  // namespace vw::ecs
