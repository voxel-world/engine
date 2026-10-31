export module vw.world:grid.chunk;
import :grid.visibility;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.physics;
import :light;

export namespace vw::ecs {

// см. docs/architecture/world.md#мировая-сетка
struct fixture_entry final {
    entity owner;
    std::vector<physics::oriented_box> boxes;
    vec3f low{};
    vec3f high{};
    vec3i under_low{};
    vec3i under_high{};
    physics::layer_mask layer = 0;
    std::vector<physics::body_id> bodies;
};

class chunk {
public:
    static constexpr int32 size   = 64;
    static constexpr int32 volume = size * size * size;

    chunk(world& w, vec3i coord, std::shared_ptr<asset::chunk_volume> content,
          int32 world_units_per_voxel = 1);
    ~chunk();

    chunk(const chunk&)                    = delete;
    auto operator=(const chunk&) -> chunk& = delete;
    chunk(chunk&& other) noexcept;
    auto operator=(chunk&& other) noexcept -> chunk&;

    [[nodiscard]] auto get_voxel(int32 x, int32 y, int32 z) const -> voxel {
        return volume_->voxels().get_voxel(x, y, z);
    }

    [[nodiscard]] auto get_voxel(vec3i local) const -> voxel {
        return volume_->voxels().get_voxel(local);
    }

    [[nodiscard]] auto get_matter(vec3i local) const -> matter;
    auto set_voxel(int32 x, int32 y, int32 z, matter v) -> void;
    auto set_voxel(vec3i local, matter v) -> void;

    // см. docs/architecture/world.md#мировая-сетка
    auto fill_box(vec3i from, vec3i to, matter v, bool only_empty, std::vector<vec3i>& written)
        -> void;
    [[nodiscard]] auto is_empty(int32 x, int32 y, int32 z) const -> bool {
        return volume_->voxels().is_empty(x, y, z);
    }

    [[nodiscard]] auto get_model() const -> const std::shared_ptr<asset::model>& {
        return volume_->shared_voxels();
    }

    [[nodiscard]] auto get_volume() const -> const std::shared_ptr<asset::chunk_volume>&;

    [[nodiscard]] auto get_entity() const -> entity;
    [[nodiscard]] auto is_drawn() const -> bool;
    [[nodiscard]] auto is_solid() const -> bool;
    [[nodiscard]] auto get_fill() const -> asset::model_fill {
        return fill_;
    }

    [[nodiscard]] auto known_neighbors() const -> uint8;

    auto ensure_entity() -> bool;

    [[nodiscard]] static constexpr auto contains(int32 x, int32 y, int32 z) -> bool {
        return x >= 0 && x < size && y >= 0 && y < size && z >= 0 && z < size;
    }

    auto set_known_neighbors(uint8 mask) -> void;

    // см. docs/architecture/world.md#мировая-сетка
    auto seat_fixture(fixture_entry entry) -> void;
    auto unseat_fixture(entity owner) -> std::optional<fixture_entry>;
    [[nodiscard]] auto get_fixtures() const -> std::span<const fixture_entry>;

    // см. docs/architecture/world.md#мировая-сетка
    auto check_support(const std::function<bool(vec3i)>& solid_cell, std::vector<fixture_entry>& broken)
        -> void;

    [[nodiscard]] auto fixture_at(vec3i local) const -> entity;
    auto cover(vec3i local, entity owner) -> void;
    auto uncover(entity owner) -> void;

    [[nodiscard]] auto has_fixture_cells() const -> bool {
        return !fixture_cells_.empty();
    }

    [[nodiscard]] auto holds_fixture(vec3i local) const -> bool {
        const std::size_t bit = cell_bit_(local);
        return !fixture_cells_.empty() && ((fixture_cells_[bit / 64] >> (bit % 64)) & 1U) != 0;
    }

private:
    [[nodiscard]] static constexpr auto cell_bit_(vec3i local) -> std::size_t {
        return static_cast<std::size_t>((((local.y * size) + local.z) * size) + local.x);
    }

    auto mark_fixture_cell_(vec3i local) -> void;
    auto create_entity_() -> void;
    auto release_bodies_(fixture_entry& entry) -> void;

    world* world_;
    vec3i coord_{};
    int32 world_units_per_voxel_{1};
    entity ent_;
    std::shared_ptr<asset::chunk_volume> volume_;
    asset::model_fill fill_ = asset::model_fill::mixed;
    uint8 known_neighbors_  = 0;
    std::vector<fixture_entry> fixtures_;
    std::vector<std::pair<vec3i, entity>> covered_;
    std::vector<uint64> fixture_cells_;
};

}  // namespace vw::ecs
