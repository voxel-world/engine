export module vw.world:grid.cell_activity;

import std;
import vw.core;

export namespace vw::ecs {

using cell_activity = std::bitset<512>;

struct page_activity {
    uint16 page = 0;
    cell_activity cells{};

    auto operator==(const page_activity&) const -> bool = default;
};

}  // namespace vw::ecs
