export module vw.world:light.column;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

using namespace ::vw::content;

struct light_seed {
    vec3i at{};
    uint8 level = 0;
};

struct light_column_scratch {
    std::array<std::vector<uint8>, light_channel_count> levels;
    std::vector<uint64> solid;
    std::vector<uint64> open;
    std::array<std::vector<int32>, 256> buckets;
};

class light_column {
public:
    static constexpr int32 side          = voxel_occupancy::side;
    static constexpr uint8 max_level     = light_field::max_level;
    static constexpr uint8 sky_falloff   = light_level_step;
    static constexpr uint8 block_falloff = light_level_step;
    static constexpr int32 apron         = max_level;
    static constexpr int32 span          = side + (2 * apron);

    static_assert(apron * sky_falloff >= max_level);
    static_assert(apron * block_falloff >= max_level);

    using column_slice  = std::span<const voxel_occupancy* const>;
    using neighbourhood = std::array<column_slice, 9>;

    light_column(
        const neighbourhood& around,
        std::span<const light_seed> emitters,
        light_column_scratch scratch
    );

    explicit light_column(column_slice chunks_bottom_up, std::span<const light_seed> emitters = {});

    [[nodiscard]] auto release() && -> light_column_scratch {
        return std::move(buffers_);
    }

    [[nodiscard]] auto height() const -> int32 {
        return height_;
    }

    [[nodiscard]] auto level_at(
        light_channel channel, int32 middle_column_x, int32 y_from_bottom, int32 middle_column_z
    ) const -> uint8 {
        return levels_(channel)[static_cast<std::size_t>(
            index_(middle_column_x + apron, y_from_bottom, middle_column_z + apron)
        )];
    }

    [[nodiscard]] auto bake(light_channel channel, int32 y_base) const -> light_field;

    [[nodiscard]] static constexpr auto falloff_of(
        light_channel channel
    ) -> uint8 {
        return channel == light_channel::sky ? sky_falloff : block_falloff;
    }

    [[nodiscard]] static constexpr auto carried(
        light_channel channel, uint8 level, bool downward
    ) -> uint8 {
        if (channel == light_channel::sky && downward && level == max_level) {
            return max_level;
        }
        const uint8 falloff = falloff_of(channel);
        return level > falloff ? static_cast<uint8>(level - falloff) : uint8{0};
    }

private:
    [[nodiscard]] auto levels_(
        light_channel channel
    ) const -> const std::vector<uint8>& {
        return buffers_.levels[static_cast<std::size_t>(channel)];
    }

    [[nodiscard]] auto row_(
        light_channel channel, int32 y, int32 z
    ) const -> const uint8* {
        return &levels_(channel)[static_cast<std::size_t>(index_(apron, y, z + apron))];
    }

    [[nodiscard]] static auto index_(
        int32 x, int32 y, int32 z
    ) -> int32 {
        return (((y * span) + z) * span) + x;
    }

    [[nodiscard]] auto is_solid_(int32 x, int32 y, int32 z) const -> bool;

    auto build_solid_(const neighbourhood& around) -> void;
    auto seed_sky_() -> void;
    auto seed_emitters_(std::span<const light_seed> emitters) -> void;
    auto spread_(light_channel channel) -> void;

    int32 height_ = 0;
    light_column_scratch buffers_;
};

}  // namespace vw::ecs
