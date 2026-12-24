export module vw.world:residency.shells;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

struct shell_box {
    int32 radius      = 0;
    int32 half_height = 0;

    [[nodiscard]] constexpr auto contains(
        vec3i offset
    ) const -> bool {
        return offset.x >= -radius && offset.x <= radius && offset.z >= -radius &&
            offset.z <= radius && offset.y >= -half_height && offset.y <= half_height;
    }

    [[nodiscard]] constexpr auto grown(
        int32 by
    ) const -> shell_box {
        return {.radius = radius + by, .half_height = half_height + by};
    }

    auto operator==(const shell_box&) const -> bool = default;
};

struct residency_shells {
    shell_box near{.radius = 3, .half_height = 3};
    shell_box visible{.radius = 8, .half_height = 4};
    int32 far_tiles       = 6;
    int32 unload_margin   = 1;
    int32 lookahead_tiles = 1;

    auto operator==(const residency_shells&) const -> bool = default;
};

inline constexpr int32 residency_apron = 1;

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
    [[nodiscard]] auto keeps_column(vec2i column) const -> bool;
    [[nodiscard]] auto keeps_tile(::vw::content::tile_coord tile) const -> bool;
    [[nodiscard]] auto distance_sq(vec3i chunk) const -> int64;

    template <typename Each>
    auto for_each_wanted(
        Each&& each
    ) const -> void {
        for_each_in_(
            [](const residency_viewer& viewer) {
                return viewer.shells.visible.grown(residency_apron);
            },
            std::forward<Each>(each)
        );
    }

    template <typename Each>
    auto for_each_visible(
        Each&& each
    ) const -> void {
        for_each_in_(
            [](const residency_viewer& viewer) { return viewer.shells.visible; },
            std::forward<Each>(each)
        );
    }

    template <typename Each>
    auto for_each_near(
        Each&& each
    ) const -> void {
        for_each_in_(
            [](const residency_viewer& viewer) { return viewer.shells.near; },
            std::forward<Each>(each)
        );
    }

    [[nodiscard]] auto tile_plan() const -> std::vector<planned_tile>;

private:
    template <typename Shell, typename Each>
    auto for_each_in_(
        Shell&& shell_of, Each&& each
    ) const -> void {
        for (std::size_t index = 0; index < viewers_.size(); ++index) {
            const auto& viewer  = viewers_[index];
            const shell_box box = shell_of(viewer);
            for (int32 dy = -box.half_height; dy <= box.half_height; ++dy) {
                const int32 y = viewer.chunk.y + dy;
                if (!::vw::content::inside_world_height(y)) {
                    continue;
                }
                for (int32 dz = -box.radius; dz <= box.radius; ++dz) {
                    for (int32 dx = -box.radius; dx <= box.radius; ++dx) {
                        const vec3i chunk = viewer.chunk + vec3i{dx, dy, dz};
                        bool seen         = false;
                        for (std::size_t earlier = 0; earlier < index && !seen; ++earlier) {
                            seen = shell_of(viewers_[earlier])
                                       .contains(chunk - viewers_[earlier].chunk);
                        }
                        if (!seen) {
                            each(chunk);
                        }
                    }
                }
            }
        }
    }

    std::vector<residency_viewer> viewers_;
};

}  // namespace vw::ecs
