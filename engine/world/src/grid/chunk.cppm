export module vw.world:grid.chunk;
import :grid.cell_activity;
import :grid.visibility;
import :storage.chunk_metadata;

import std;

import vw.core;
import vw.world.content;
import :ecs;

export namespace vw::ecs {

class world_grid_system;
class checkpoint_writer;

class chunk {
public:
    static constexpr int32 size   = ::vw::content::chunk_volume::side;
    static constexpr int32 volume = size * size * size;

    chunk(
        world& w,
        vec3i coord,
        std::shared_ptr<::vw::content::chunk_volume> content,
        int32 world_units_per_voxel      = 1,
        ::vw::content::model_owner owner = {}
    );
    ~chunk();

    chunk(const chunk&)                    = delete;
    auto operator=(const chunk&) -> chunk& = delete;
    chunk(chunk&& other) noexcept;
    auto operator=(chunk&& other) noexcept -> chunk&;

    [[nodiscard]] auto get_color(
        int32 x, int32 y, int32 z
    ) const -> color_id {
        return volume_->read_voxels().voxel_at({x, y, z}).color;
    }

    [[nodiscard]] auto get_color(
        vec3i local
    ) const -> color_id {
        return volume_->read_voxels().voxel_at(local).color;
    }

    [[nodiscard]] auto get_voxel(vec3i local) const -> voxel;
    auto set_voxel(int32 x, int32 y, int32 z, voxel v) -> void;
    auto set_voxel(vec3i local, voxel v) -> void;
    auto set_state(vec3i local, voxel_state state) -> void;

    // см. docs/architecture/world.md#мировая-сетка
    auto fill_box(vec3i from, vec3i to, voxel v, bool only_empty, std::vector<vec3i>& written)
        -> void;
    auto refresh_fill() -> void;
    [[nodiscard]] auto is_empty(
        int32 x, int32 y, int32 z
    ) const -> bool {
        return volume_->read_voxels().voxel_at({x, y, z}).is_empty();
    }

    [[nodiscard]] auto get_model() const -> const ::vw::content::model& {
        return volume_->voxel_resource();
    }

    [[nodiscard]] auto get_volume() const -> const std::shared_ptr<::vw::content::chunk_volume>&;

    [[nodiscard]] auto get_entity() const -> entity;
    [[nodiscard]] auto is_drawn() const -> bool;
    [[nodiscard]] auto has_loaded_terrain() const -> bool {
        return loaded_terrain_;
    }
    [[nodiscard]] auto is_solid() const -> bool;
    [[nodiscard]] auto get_fill() const -> ::vw::content::model_fill {
        return fill_;
    }

    [[nodiscard]] auto known_neighbors() const -> uint8;

    [[nodiscard]] auto activity() const -> const cell_activity& {
        return metadata_.activity;
    }

    [[nodiscard]] auto activity_revision() const -> uint64 {
        return activity_revision_;
    }

    auto set_activity(const cell_activity& value) -> void;
    [[nodiscard]] auto active_cells(
        std::size_t page
    ) const -> const cell_activity* {
        return metadata_.active_cells(page);
    }
    auto set_active_cells(std::size_t page, const cell_activity& cells) -> bool;

    auto ensure_entity() -> bool;

    [[nodiscard]] auto is_bared_stone() const -> bool {
        return bared_stone_;
    }

    [[nodiscard]] static constexpr auto contains(
        int32 x, int32 y, int32 z
    ) -> bool {
        return x >= 0 && x < size && y >= 0 && y < size && z >= 0 && z < size;
    }

    auto set_known_neighbors(uint8 mask) -> void;

private:
    friend class world_grid;
    friend class world_grid_system;
    friend class checkpoint_writer;
    friend struct world_edit_storage;
    chunk(
        world& w,
        vec3i coord,
        std::shared_ptr<::vw::content::chunk_volume> content,
        int32 world_units_per_voxel,
        std::nullptr_t
    );
    auto create_owner_(::vw::content::model_owner owner) -> void;
    auto create_entity_() -> void;

    world* world_;
    vec3i coord_{};
    int32 world_units_per_voxel_{1};
    entity ent_;
    std::shared_ptr<::vw::content::chunk_volume> volume_;
    ::vw::content::model_fill fill_ = ::vw::content::model_fill::mixed;
    uint8 known_neighbors_          = 0;
    bool drawn_                     = false;
    bool loaded_terrain_            = false;
    bool bared_stone_               = false;
    chunk_metadata metadata_;
    uint64 activity_revision_ = 0;
};

}  // namespace vw::ecs
