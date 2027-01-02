export module vw.world.content:grid.chunk_volume;

import std;

import vw.core;
import :grid.cover_layer;
import :light.field;

export namespace vw::content {

struct model_boundary {
    spatial::cube::per_face<face_occupancy> faces{};
    spatial::cube::per_face<face_occupancy> leaf_faces{};
    spatial::cube::per_face<std::shared_ptr<const face_occupancy>> simulated_faces{};

    uint8 valid = 0;
};

class chunk_volume {
public:
    static constexpr int32 side = face_occupancy::side;
    explicit chunk_volume(
        model handle, cover_layer cover = {}
    )
        : voxels_{handle}, cover_payload_{std::move(cover)} {}
    chunk_volume(const chunk_volume& other);
    chunk_volume(chunk_volume&& other) noexcept                    = default;
    auto operator=(const chunk_volume&) -> chunk_volume&           = delete;
    auto operator=(chunk_volume&& other) noexcept -> chunk_volume& = default;
    [[nodiscard]] auto voxel_resource() const -> const model& {
        return voxels_;
    }
    auto bind_voxels(model voxels) -> std::expected<void, model_error>;
    auto retain_voxels(model_snapshot&& voxels) -> std::expected<void, model_error>;
    [[nodiscard]] auto retained_voxels() const -> const model_snapshot& {
        return retained_voxels_;
    }
    [[nodiscard]] auto boundary_revision() const -> uint64 {
        return boundary_revision_;
    }
    [[nodiscard]] auto read_voxels() const -> model_view {
        return retained_voxels_.valid() ?
            retained_voxels_.read() :
            voxels_.read().value_or(model_view{});
    }
    [[nodiscard]] auto stationary_voxels() const -> model_view {
        return stationary_ ? stationary_->read() : read_voxels();
    }
    [[nodiscard]] auto stationary_snapshot() const -> const std::shared_ptr<const model_draft>& {
        return stationary_;
    }
    [[nodiscard]] auto stationary_revision() const -> model_revision {
        return stationary_revision_;
    }
    auto set_stationary(
        std::shared_ptr<const model_draft> snapshot, model_revision revision
    ) -> void {
        stationary_          = std::move(snapshot);
        stationary_revision_ = revision;
    }
    auto set_boundary_slice(
        spatial::cube::face face,
        model_view neighbor,
        const material_set& swaying   = default_voxel_catalog().materials.swaying(),
        const material_set& simulated = default_voxel_catalog().materials.simulated()
    ) -> void;
    auto set_boundary_air(spatial::cube::face face) -> void;
    auto set_boundary_stone(spatial::cube::face face) -> void;
    [[nodiscard]] auto closes_face(spatial::cube::face face, const material_set& swaying) const
        -> bool;

    [[nodiscard]] auto get_boundary_face(
        spatial::cube::face face
    ) const -> const face_occupancy& {
        return boundary_->faces[face];
    }

    [[nodiscard]] auto has_boundary_slice(
        spatial::cube::face face
    ) const -> bool {
        return boundary_ != nullptr && (boundary_->valid & spatial::cube::face_mask(face)) != 0;
    }

    [[nodiscard]] auto is_boundary_solid(spatial::cube::face face, int32 x, int32 y, int32 z) const
        -> bool;

    [[nodiscard]] auto boundaries_are_solid() const -> bool;

    auto release_boundary() -> void {
        boundary_.reset();
    }

    [[nodiscard]] auto share_boundary() const -> std::shared_ptr<const model_boundary> {
        return boundary_;
    }

    [[nodiscard]] auto cover_payload() const -> const cover_layer& {
        return cover_payload_;
    }
    [[nodiscard]] auto take_cover_payload() -> cover_layer;
    auto set_cover_payload(cover_layer payload) -> void;
    [[nodiscard]] auto clone_terrain() const -> chunk_volume;

    auto set_light(
        light_field sky
    ) -> void {
        light_ = std::make_unique<light_field>(std::move(sky));
    }
    [[nodiscard]] auto take_light() -> std::unique_ptr<light_field> {
        return std::move(light_);
    }
    auto adopt_light(
        std::unique_ptr<light_field> sky
    ) -> void {
        light_ = std::move(sky);
    }
    [[nodiscard]] auto is_lit() const -> bool {
        return light_ != nullptr;
    }
    [[nodiscard]] auto light() -> light_field* {
        return light_.get();
    }
    [[nodiscard]] auto light() const -> const light_field* {
        return light_.get();
    }

private:
    chunk_volume(const chunk_volume& other, std::nullptr_t);
    model voxels_;
    model_snapshot retained_voxels_;
    std::shared_ptr<const model_draft> stationary_;
    model_revision stationary_revision_ = 0;
    cover_layer cover_payload_;
    std::shared_ptr<model_boundary> boundary_;
    uint64 boundary_revision_ = 0;
    std::unique_ptr<light_field> light_;
};

}  // namespace vw::content
