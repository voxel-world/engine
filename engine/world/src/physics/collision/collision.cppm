export module vw.world:physics.collision;

import std;

import vw.core;
import vw.world.content;

export namespace vw::physics {

enum class collision_mode : uint8 {
    disabled,
    queries,
    physics,
    both,
};

enum class collision_response : uint8 {
    ignore,
    overlap,
    block,
};

using collision_response_mask = uint8;

struct collision_filter final {
    uint32 category     = 0;
    uint32 block_mask   = 0;
    uint32 overlap_mask = 0;
    collision_mode mode = collision_mode::disabled;
    bool overlap_events = false;
    bool contact_events = false;

    [[nodiscard]] auto operator==(const collision_filter&) const -> bool = default;
};

enum class collision_filter_error : uint8 {
    invalid_category,
    overlapping_masks,
    invalid_mode,
    overlap_events_without_queries,
    contact_events_without_physics,
};

[[nodiscard]] constexpr auto queries_enabled(
    collision_mode mode
) -> bool {
    return mode == collision_mode::queries || mode == collision_mode::both;
}

[[nodiscard]] constexpr auto physics_enabled(
    collision_mode mode
) -> bool {
    return mode == collision_mode::physics || mode == collision_mode::both;
}

[[nodiscard]] auto validate_collision_filter(const collision_filter& filter)
    -> std::expected<void, collision_filter_error>;

[[nodiscard]] constexpr auto response_bit(
    collision_response response
) -> collision_response_mask {
    switch (response) {
        case collision_response::overlap:
            return 1U;
        case collision_response::block:
            return 2U;
        default:
            return 0U;
    }
}

[[nodiscard]] constexpr auto response_to(
    const collision_filter& source, uint32 category
) -> collision_response {
    if (!std::has_single_bit(category)) {
        return collision_response::ignore;
    }
    if ((source.block_mask & category) != 0) {
        return collision_response::block;
    }
    if ((source.overlap_mask & category) != 0) {
        return collision_response::overlap;
    }
    return collision_response::ignore;
}

[[nodiscard]] constexpr auto resolve_pair(
    const collision_filter& first, const collision_filter& second
) -> collision_response {
    const auto first_response  = response_to(first, second.category);
    const auto second_response = response_to(second, first.category);
    if (first_response == collision_response::ignore ||
        second_response == collision_response::ignore) {
        return collision_response::ignore;
    }
    if (first_response == collision_response::overlap ||
        second_response == collision_response::overlap) {
        return collision_response::overlap;
    }
    return collision_response::block;
}

[[nodiscard]] constexpr auto blocks_physics(
    const collision_filter& first, const collision_filter& second
) -> bool {
    return physics_enabled(first.mode) && physics_enabled(second.mode) &&
        resolve_pair(first, second) == collision_response::block;
}

[[nodiscard]] constexpr auto matches_query_mask(
    const collision_filter& target, uint32 targets
) -> bool {
    return queries_enabled(target.mode) && (target.category & targets) != 0;
}

[[nodiscard]] constexpr auto matches_query_profile(
    const collision_filter& source, const collision_filter& target, collision_response_mask accepted
) -> bool {
    return queries_enabled(source.mode) && queries_enabled(target.mode) &&
        (response_bit(resolve_pair(source, target)) & accepted) != 0;
}

}  // namespace vw::physics
