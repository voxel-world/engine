module vw.physics;

import std;
import vw.core;

namespace vw::physics {

auto validate_collision_filter(
    const collision_filter& filter
) -> std::expected<void, collision_filter_error> {
    if (!std::has_single_bit(filter.category)) {
        return std::unexpected{collision_filter_error::invalid_category};
    }
    if ((filter.block_mask & filter.overlap_mask) != 0) {
        return std::unexpected{collision_filter_error::overlapping_masks};
    }
    if (filter.mode != collision_mode::disabled && !queries_enabled(filter.mode) &&
        !physics_enabled(filter.mode)) {
        return std::unexpected{collision_filter_error::invalid_mode};
    }
    if (filter.overlap_events && !queries_enabled(filter.mode)) {
        return std::unexpected{collision_filter_error::overlap_events_without_queries};
    }
    if (filter.contact_events && !physics_enabled(filter.mode)) {
        return std::unexpected{collision_filter_error::contact_events_without_physics};
    }
    return {};
}

}  // namespace vw::physics
