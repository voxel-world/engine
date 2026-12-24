export module vw.world:terrain.generator;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

inline constexpr int32 default_world_units_per_voxel = 16;

struct chunk_data {
    vec3i coord;
    std::shared_ptr<::vw::content::chunk_volume> volume;
    ::vw::content::model_owner owner{};
    std::vector<::vw::content::fixture_record> fixtures{};
};

struct terrain_chunk_draft {
    vec3i coord;
    ::vw::content::model_draft voxels;
    ::vw::content::cover_layer cover;
    std::optional<::vw::content::light_field> sky{};
    std::vector<::vw::content::fixture_record> fixtures{};

    [[nodiscard]] auto publish(
        ::vw::content::model_store& store
    ) && -> std::expected<chunk_data, ::vw::content::model_error> {
        if (!voxels.valid())
            return std::unexpected(::vw::content::model_error::invalid_handle);
        if (voxels.read().size() != vec3i{::vw::content::chunk_volume::side}) {
            return std::unexpected(::vw::content::model_error::invalid_extents);
        }
        auto owner = store.create_dynamic(std::move(voxels));
        if (!owner) {
            return std::unexpected(owner.error());
        }
        auto volume =
            std::make_shared<::vw::content::chunk_volume>(owner->handle(), std::move(cover));
        if (sky) {
            volume->set_light(std::move(*sky));
        }
        return chunk_data{coord, std::move(volume), std::move(*owner), std::move(fixtures)};
    }
};

struct chunk_y_range {
    int32 min_y = 0;
    int32 max_y = 0;
};

struct solid_level {
    int32 y = 0;
    voxel value{};

    auto operator==(const solid_level&) const -> bool = default;
};

struct terrain_context {
    int32 cx;
    int32 cz;
    int32 voxels_per_cell = 1;
    std::vector<terrain_chunk_draft> chunks;
    std::vector<solid_level> solid{};
};

class terrain_generator {
public:
    virtual ~terrain_generator()                        = default;
    virtual auto generate(terrain_context& ctx) -> void = 0;

    [[nodiscard]] virtual auto regions_of(
        ::vw::content::tile_coord
    ) const -> std::optional<::vw::content::region_raster> {
        return std::nullopt;
    }
};

}  // namespace vw::ecs
