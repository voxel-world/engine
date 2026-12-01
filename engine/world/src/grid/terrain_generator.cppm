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
};

struct terrain_chunk_draft {
    vec3i coord;
    ::vw::content::model_draft voxels;
    ::vw::content::cover_layer cover;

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
        return chunk_data{
            coord,
            std::make_shared<::vw::content::chunk_volume>(owner->handle(), std::move(cover)),
            std::move(*owner)
        };
    }
};

struct chunk_y_range {
    int32 min_y = 0;
    int32 max_y = 0;
};

struct terrain_context {
    int32 cx;
    int32 cz;
    int32 voxels_per_cell = 1;
    std::vector<terrain_chunk_draft> chunks;
};

class terrain_generator {
public:
    virtual ~terrain_generator()                        = default;
    virtual auto generate(terrain_context& ctx) -> void = 0;
};

}  // namespace vw::ecs
