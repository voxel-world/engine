export module vw.world:residency.shells;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

// см. docs/architecture/world.md#резидентность
[[nodiscard]] constexpr auto inside_round(
    vec2i offset, int32 radius, int32 margin = 0
) -> bool {
    const int32 x = std::max(std::max(offset.x, -offset.x) - margin, 0);
    const int32 z = std::max(std::max(offset.y, -offset.y) - margin, 0);
    return (x * x) + (z * z) <= radius * (radius + 2);
}

struct shell_range {
    int32 radius      = 0;
    int32 half_height = 0;
    int32 margin      = 0;

    [[nodiscard]] constexpr auto holds_column(
        vec2i offset
    ) const -> bool {
        return inside_round(offset, radius, margin);
    }

    [[nodiscard]] constexpr auto holds_level(
        int32 offset
    ) const -> bool {
        return std::max(offset, -offset) <= half_height + margin;
    }

    [[nodiscard]] constexpr auto contains(
        vec3i offset
    ) const -> bool {
        return holds_level(offset.y) && holds_column({offset.x, offset.z});
    }

    [[nodiscard]] constexpr auto grown(
        int32 by
    ) const -> shell_range {
        return {.radius = radius, .half_height = half_height, .margin = margin + by};
    }

    auto operator==(const shell_range&) const -> bool = default;
};

struct residency_shells {
    shell_range near{.radius = 3, .half_height = 3};
    shell_range visible{.radius = 8, .half_height = 4};
    int32 far_tiles       = 6;
    int32 unload_margin   = 1;
    int32 lookahead_tiles = 1;

    auto operator==(const residency_shells&) const -> bool = default;
};

inline constexpr int32 residency_apron = 1;
inline constexpr int32 residency_guard = 1;

inline constexpr residency_shells default_shells{};

inline constexpr uint32 default_view_distance = static_cast<uint32>(default_shells.visible.radius);

struct residency_viewer {
    vec3i chunk{};
    residency_shells shells{};
    vec2i heading{};

    auto operator==(const residency_viewer&) const -> bool = default;
};

enum class tile_priority : uint8 { near, visible, edge, ahead, far };

struct planned_tile {
    ::vw::content::tile_coord tile{};
    tile_priority priority = tile_priority::far;
    int64 distance         = 0;
};

// см. docs/architecture/world.md#резидентность
class residency_planner {
public:
    auto set_viewers(std::span<const residency_viewer> viewers) -> bool;

    [[nodiscard]] auto viewers() const -> std::span<const residency_viewer> {
        return viewers_;
    }

    [[nodiscard]] auto is_near(vec3i chunk) const -> bool;
    [[nodiscard]] auto is_visible(vec3i chunk) const -> bool;
    [[nodiscard]] auto is_wanted(vec3i chunk) const -> bool;
    [[nodiscard]] auto is_kept(vec3i chunk) const -> bool;
    [[nodiscard]] auto visible_levels(vec2i column) const -> ::vw::content::level_set;
    [[nodiscard]] auto wanted_levels(vec2i column) const -> ::vw::content::level_set;
    [[nodiscard]] auto distance_sq(vec2i column) const -> int64;
    [[nodiscard]] auto keeps_column(vec2i column) const -> bool;
    [[nodiscard]] auto keeps_tile(::vw::content::tile_coord tile) const -> bool;
    [[nodiscard]] auto distance_sq(vec3i chunk) const -> int64;

    template <typename Each>
    auto for_each_visible_column(
        Each&& each
    ) const -> void {
        for_each_column_(visible_range_, std::forward<Each>(each));
    }

    template <typename Each>
    auto for_each_wanted_column(
        Each&& each
    ) const -> void {
        for_each_column_(wanted_range_, std::forward<Each>(each));
    }

    template <typename Each>
    auto for_each_visible(
        Each&& each
    ) const -> void {
        for_each_column_(visible_range_, [&](vec2i column) {
            levels_in_(visible_range_, column).for_each([&](int32 level) {
                each(vec3i{column.x, level, column.y});
            });
        });
    }

    template <typename Each>
    auto for_each_guarded(
        Each&& each
    ) const -> void {
        for_each_column_(guarded_range_, [&](vec2i column) {
            (levels_in_(guarded_range_, column) & visible_levels(column))
                .for_each([&](int32 level) { each(vec3i{column.x, level, column.y}); });
        });
    }

    template <typename Each>
    auto for_each_near(
        Each&& each
    ) const -> void {
        for_each_column_(near_range_, [&](vec2i column) {
            levels_in_(near_range_, column).for_each([&](int32 level) {
                each(vec3i{column.x, level, column.y});
            });
        });
    }

    [[nodiscard]] auto tile_plan() const -> std::vector<planned_tile>;

private:
    using range_of = shell_range (*)(const residency_viewer&);

    static constexpr range_of near_range_ = [](const residency_viewer& viewer) {
        return viewer.shells.near;
    };
    static constexpr range_of guarded_range_ = [](const residency_viewer& viewer) {
        return viewer.shells.near.grown(residency_guard);
    };
    static constexpr range_of visible_range_ = [](const residency_viewer& viewer) {
        return viewer.shells.visible;
    };
    static constexpr range_of wanted_range_ = [](const residency_viewer& viewer) {
        return viewer.shells.visible.grown(residency_apron);
    };

    [[nodiscard]] auto levels_in_(range_of range, vec2i column) const -> ::vw::content::level_set;

    template <typename Each>
    auto for_each_column_(
        range_of range, Each&& each
    ) const -> void {
        for (std::size_t index = 0; index < viewers_.size(); ++index) {
            const auto& viewer      = viewers_[index];
            const shell_range shell = range(viewer);
            const int32 reach       = shell.radius + shell.margin;
            for (int32 dz = -reach; dz <= reach; ++dz) {
                for (int32 dx = -reach; dx <= reach; ++dx) {
                    if (!shell.holds_column({dx, dz})) {
                        continue;
                    }
                    const vec2i column{viewer.chunk.x + dx, viewer.chunk.z + dz};
                    const bool seen = std::any_of(
                        viewers_.begin(),
                        viewers_.begin() + static_cast<std::ptrdiff_t>(index),
                        [&](const residency_viewer& earlier) {
                            return range(earlier).holds_column(
                                {column.x - earlier.chunk.x, column.y - earlier.chunk.z}
                            );
                        }
                    );
                    if (!seen) {
                        each(column);
                    }
                }
            }
        }
    }

    std::vector<residency_viewer> viewers_;
};

}  // namespace vw::ecs
