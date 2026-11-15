export module vw.gfx:resource.clusters;

import std;
import vw.core;

export namespace vw::gfx {

struct depth_range {
    float32 near_depth;
    float32 far_depth;
};

struct cluster_grid {
    uint32 screen_width  = 1280;
    uint32 screen_height = 720;
    uint32 tile_size     = 32;
    uint32 slices        = 24;

    float32 near_depth = 0.1F;
    float32 far_depth  = 4096.0F;

    float32 proj_x = 1.0F;
    float32 proj_y = -1.0F;

    bool orthographic = false;

    [[nodiscard]] auto operator==(const cluster_grid&) const -> bool = default;

    [[nodiscard]] auto tiles_x() const -> uint32 {
        return (screen_width + tile_size - 1) / tile_size;
    }

    [[nodiscard]] auto tiles_y() const -> uint32 {
        return (screen_height + tile_size - 1) / tile_size;
    }

    [[nodiscard]] auto cluster_count() const -> uint32 {
        return tiles_x() * tiles_y() * slices;
    }

    [[nodiscard]] auto z_scale() const -> float32 {
        return static_cast<float32>(slices) / std::log(far_depth / near_depth);
    }

    [[nodiscard]] auto z_bias() const -> float32 {
        return -z_scale() * std::log(near_depth);
    }

    [[nodiscard]] auto slice_of(
        float32 depth
    ) const -> uint32 {
        const float32 held = std::clamp(depth, near_depth, far_depth);
        const auto raw     = static_cast<int32>(std::floor(std::log(held) * z_scale() + z_bias()));

        return static_cast<uint32>(std::clamp(raw, 0, static_cast<int32>(slices) - 1));
    }

    [[nodiscard]] auto z_range_of(
        uint32 slice
    ) const -> depth_range {
        const float32 ratio = far_depth / near_depth;
        const auto count    = static_cast<float32>(slices);

        return {
            .near_depth = near_depth * std::pow(ratio, static_cast<float32>(slice) / count),
            .far_depth  = near_depth * std::pow(ratio, static_cast<float32>(slice + 1) / count),
        };
    }

    [[nodiscard]] auto cluster_index(
        uint32 tile_x, uint32 tile_y, uint32 slice
    ) const -> uint32 {
        return ((slice * tiles_y()) + tile_y) * tiles_x() + tile_x;
    }
};

struct view_depth_point {
    float32 x;
    float32 y;
    float32 depth;
};

struct view_sphere {
    view_depth_point center;
    float32 radius;
};

struct view_capsule {
    view_depth_point end_a;
    view_depth_point end_b;
    float32 radius;
};

[[nodiscard]] constexpr auto as_capsule(
    const view_sphere& ball
) -> view_capsule {
    return {.end_a = ball.center, .end_b = ball.center, .radius = ball.radius};
}

struct tile_rect {
    uint32 min_x = 1;
    uint32 min_y = 1;
    uint32 max_x = 0;
    uint32 max_y = 0;

    [[nodiscard]] auto is_empty() const -> bool {
        return min_x > max_x || min_y > max_y;
    }
};

[[nodiscard]] auto scatter_slice(const cluster_grid& grid, const view_capsule& shape, uint32 slice)
    -> tile_rect;

[[nodiscard]] inline auto scatter_slice(
    const cluster_grid& grid, const view_sphere& light, uint32 slice
) -> tile_rect {
    return scatter_slice(grid, as_capsule(light), slice);
}

class cluster_lights {
public:
    cluster_lights(const cluster_grid& grid, uint32 cap);

    auto clear() -> void;
    auto add(uint32 index, const view_capsule& shape) -> void;

    auto add(
        uint32 index, const view_sphere& light
    ) -> void {
        add(index, as_capsule(light));
    }

    [[nodiscard]] auto get_grid() const -> const cluster_grid& {
        return grid_;
    }

    [[nodiscard]] auto get_cap() const -> uint32 {
        return cap_;
    }

    [[nodiscard]] auto count_of(
        uint32 cluster
    ) const -> uint32 {
        return counts_[cluster];
    }

    [[nodiscard]] auto lights_of(uint32 cluster) const -> std::span<const uint32>;

    [[nodiscard]] auto get_assignment_count() const -> uint64 {
        return assignments_;
    }

    [[nodiscard]] auto get_overflow_count() const -> uint64 {
        return overflow_;
    }

private:
    auto place_(uint32 index, uint32 slice, const tile_rect& rect) -> void;

    cluster_grid grid_;
    uint32 cap_;
    std::vector<uint32> counts_;
    std::vector<uint32> indices_;
    uint64 assignments_ = 0;
    uint64 overflow_    = 0;
};

struct cluster_check {
    uint64 clusters_compared = 0;
    uint64 count_mismatches  = 0;
    uint64 set_mismatches    = 0;
    bool overflow_matches    = true;

    uint32 first_bad       = 0;
    uint32 reference_count = 0;
    uint32 actual_count    = 0;

    [[nodiscard]] auto ok() const -> bool {
        return count_mismatches == 0 && set_mismatches == 0 && overflow_matches;
    }
};

[[nodiscard]] auto check_clusters(
    const cluster_lights& reference,
    std::span<const uint32> cluster_counts,
    uint32 overflow_count,
    std::span<const uint32> indices
) -> cluster_check;

}  // namespace vw::gfx
