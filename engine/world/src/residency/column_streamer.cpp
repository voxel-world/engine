module vw.world;

import std;
import vw.core;

namespace vw::ecs {

auto column_streamer::plan(
    const residency_planner& planner
) -> void {
    order_.clear();
    cursor_ = 0;
    planner.for_each_wanted_column([&](vec2i column) {
        order_.push_back({.distance = planner.distance_sq(column), .column = column});
    });
    std::ranges::sort(order_, [](const ranked_column& a, const ranked_column& b) {
        return std::tie(a.distance, a.column.x, a.column.y) <
            std::tie(b.distance, b.column.x, b.column.y);
    });
}

auto column_streamer::rewind() -> void {
    cursor_ = 0;
}

auto column_streamer::clear() -> void {
    order_.clear();
    cursor_ = 0;
}

auto column_streamer::begin_frame() -> void {
    allowance_ = columns_per_frame;
}

auto column_streamer::next() -> std::optional<vec2i> {
    if (is_done() || allowance_ == 0) {
        return std::nullopt;
    }
    --allowance_;
    return order_[cursor_++].column;
}

}  // namespace vw::ecs
