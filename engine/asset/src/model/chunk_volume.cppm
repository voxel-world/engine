export module vw.asset:model.chunk;

import std;

import vw.core;
import :model.occupancy;
import :model.cover;
import :model.volume;

export namespace vw::asset {

class chunk_volume {
public:
    explicit chunk_volume(std::shared_ptr<model> voxels, cover_layer cover = {})
        : voxels_{std::move(voxels)}, cover_{std::move(cover)} {}

    [[nodiscard]] auto voxels() -> model& {
        return *voxels_;
    }

    [[nodiscard]] auto voxels() const -> const model& {
        return *voxels_;
    }

    [[nodiscard]] auto shared_voxels() const -> const std::shared_ptr<model>& {
        return voxels_;
    }

    auto set_boundary_slice(spatial::cube::face face, const model& neighbor) -> void;

    // см. docs/architecture/render-geometry.md#геометрия-и-мешинг
    auto set_boundary_air(spatial::cube::face face) -> void;

    [[nodiscard]] auto get_boundary_face(spatial::cube::face face) const -> const face_occupancy& {
        return boundary_->faces[face];
    }

    [[nodiscard]] auto has_boundary_slice(spatial::cube::face face) const -> bool {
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

    [[nodiscard]] auto cover() -> cover_layer& {
        return cover_;
    }

    [[nodiscard]] auto cover() const -> const cover_layer& {
        return cover_;
    }

private:
    std::shared_ptr<model> voxels_;
    cover_layer cover_;
    std::shared_ptr<model_boundary> boundary_;
};

}  // namespace vw::asset
