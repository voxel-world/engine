export module vw.world.content:grid.chunk_volume;

import std;

import vw.core;
import :grid.cover_layer;

export namespace vw::content {

struct model_boundary {
    spatial::cube::per_face<face_occupancy> faces{};
    spatial::cube::per_face<face_occupancy> leaf_faces{};

    uint8 valid = 0;
};

class chunk_volume {
public:
    explicit chunk_volume(
        model_resource voxels, cover_layer cover = {}
    )
        : voxels_{std::move(voxels)}, cover_payload_{std::move(cover)} {}
    explicit chunk_volume(
        std::shared_ptr<model> voxels, cover_layer cover = {}
    )
        : chunk_volume(legacy_model_resource(std::move(voxels)), std::move(cover)) {}
    chunk_volume(const chunk_volume& other);
    chunk_volume(chunk_volume&& other) noexcept                    = default;
    auto operator=(const chunk_volume&) -> chunk_volume&           = delete;
    auto operator=(chunk_volume&& other) noexcept -> chunk_volume& = default;
    [[nodiscard]] auto voxel_resource() const -> const model_resource& {
        return voxels_;
    }
    auto bind_voxels(model_resource voxels) -> std::expected<void, model_error>;
    auto retain_voxels(model_read_lease&& voxels) -> std::expected<void, model_error>;
    [[nodiscard]] auto boundary_revision() const -> uint64 {
        return boundary_revision_;
    }
    [[nodiscard]] auto read_voxels() const -> content_read_view {
        return retained_voxels_.valid() ? retained_voxels_.view() : voxels_.read();
    }
    [[nodiscard]] auto edit_voxels() -> model_edit_access {
        return voxels_.edit();
    }

    [[nodiscard]] auto voxels() -> model& {
        if (voxels_.managed()) {
            throw std::logic_error{"managed terrain has no mutable model facade"};
        }
        return *voxels_.legacy_model();
    }

    [[nodiscard]] auto voxels() const -> const model& {
        if (voxels_.managed()) {
            throw std::logic_error{"managed terrain has no model facade"};
        }
        return *voxels_.legacy_model();
    }

    [[nodiscard]] auto shared_voxels() const -> const std::shared_ptr<model>& {
        if (voxels_.managed()) {
            throw std::logic_error{"managed terrain has no shared model facade"};
        }
        return voxels_.legacy_model();
    }

    auto set_boundary_slice(
        spatial::cube::face face,
        content_read_view neighbor,
        const material_set& swaying = default_voxel_catalog().materials.swaying()
    ) -> void;
    auto set_boundary_slice(
        spatial::cube::face face,
        const model& neighbor,
        const material_set& swaying = default_voxel_catalog().materials.swaying()
    ) -> void {
        set_boundary_slice(face, neighbor.read_view(), swaying);
    }

    auto set_boundary_air(spatial::cube::face face) -> void;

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

private:
    chunk_volume(const chunk_volume& other, std::nullptr_t);
    model_resource voxels_;
    model_read_lease retained_voxels_;
    cover_layer cover_payload_;
    std::shared_ptr<model_boundary> boundary_;
    uint64 boundary_revision_ = 0;
};

}  // namespace vw::content
