export module vw.world:light.sky_column;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

using namespace ::vw::content;

struct sky_light_scratch {
    std::vector<uint8> levels;
    std::vector<uint64> solid;
    std::vector<uint64> sky;
    std::vector<int32> frontier;
    std::vector<int32> next;

    std::array<std::vector<int32>, 16> seeds;
};

class sky_light_column {
public:
    static constexpr int32 side      = voxel_occupancy::side;
    static constexpr int32 apron     = 15;
    static constexpr int32 span      = side + (2 * apron);
    static constexpr uint8 max_level = light_field::max_level;

    using column_slice  = std::span<const voxel_occupancy* const>;
    using neighbourhood = std::array<column_slice, 9>;

    sky_light_column(const neighbourhood& around, sky_light_scratch scratch);

    explicit sky_light_column(column_slice chunks_bottom_up);

    [[nodiscard]] auto release() && -> sky_light_scratch {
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

    auto build_solid_(const neighbourhood& around) -> void;
    auto seed_sky_() -> void;
    auto spread_() -> void;

    int32 height_ = 0;
    sky_light_scratch buffers_;
};

}  // namespace vw::ecs
