export module vw.world:light.column;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

using namespace ::vw::content;

struct light_column_scratch {
    std::vector<uint8> levels;
    std::vector<uint64> solid;
    std::vector<uint64> open;
    std::array<std::vector<int32>, 256> buckets;
};

class light_column {
public:
    static constexpr int32 side        = voxel_occupancy::side;
    static constexpr uint8 max_level   = light_field::max_level;
    static constexpr uint8 sky_falloff = light_level_step;
    static constexpr int32 apron       = max_level;
    static constexpr int32 span        = side + (2 * apron);

    static_assert(apron * sky_falloff >= max_level);

    using column_slice  = std::span<const voxel_occupancy* const>;
    using neighbourhood = std::array<column_slice, 9>;

    light_column(const neighbourhood& around, light_column_scratch scratch);

    explicit light_column(column_slice chunks_bottom_up);

    [[nodiscard]] auto release() && -> light_column_scratch {
        return std::move(buffers_);
    }

    [[nodiscard]] auto height() const -> int32 {
        return height_;
    }

    [[nodiscard]] auto level_at(
        int32 middle_column_x, int32 y_from_bottom, int32 middle_column_z
    ) const -> uint8 {
        return buffers_.levels[static_cast<std::size_t>(
            index_(middle_column_x + apron, y_from_bottom, middle_column_z + apron)
        )];
    }

    [[nodiscard]] auto bake(int32 y_base) const -> light_field;

    [[nodiscard]] static constexpr auto carried(
        uint8 level, bool downward
    ) -> uint8 {
        if (downward && level == max_level) {
            return max_level;
        }
        return level > sky_falloff ? static_cast<uint8>(level - sky_falloff) : uint8{0};
    }

private:
    [[nodiscard]] auto row_(
        int32 y, int32 z
    ) const -> const uint8* {
        return &buffers_.levels[static_cast<std::size_t>(index_(apron, y, z + apron))];
    }

    [[nodiscard]] static auto index_(
        int32 x, int32 y, int32 z
    ) -> int32 {
        return (((y * span) + z) * span) + x;
    }

    [[nodiscard]] auto is_solid_(int32 x, int32 y, int32 z) const -> bool;

    auto build_solid_(const neighbourhood& around) -> void;
    auto seed_sky_() -> void;
    auto spread_() -> void;

    int32 height_ = 0;
    light_column_scratch buffers_;
};

}  // namespace vw::ecs
