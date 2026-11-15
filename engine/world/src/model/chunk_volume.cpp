module vw.world.content;

import std;
import vw.core;

namespace vw::content {

namespace {

[[nodiscard]] auto swaying_materials() -> const material_set& {
    static const material_set swaying = default_material_table().swaying();
    return swaying;
}

}  // namespace

chunk_volume::chunk_volume(
    const chunk_volume& other
)
    : chunk_volume(other, nullptr) {
    cover_payload_ = other.cover_payload_;
}

chunk_volume::chunk_volume(
    const chunk_volume& other, std::nullptr_t
)
    : voxels_{other.voxels_}
    , boundary_{other.boundary_}
    , boundary_revision_{other.boundary_revision_} {
    if (other.retained_voxels_.valid()) {
        auto retained = other.retained_voxels_.retain();
        if (!retained) {
            throw std::logic_error{"retained terrain cannot be copied after store shutdown"};
        }
        retained_voxels_ = std::move(*retained);
    }
}

auto chunk_volume::take_cover_payload() -> cover_layer {
    return std::exchange(cover_payload_, {});
}

auto chunk_volume::set_cover_payload(
    cover_layer payload
) -> void {
    cover_payload_ = std::move(payload);
}

auto chunk_volume::clone_terrain() const -> chunk_volume {
    return chunk_volume{*this, nullptr};
}

auto chunk_volume::retain_voxels(
    model_read_lease&& voxels
) -> std::expected<void, model_error> {
    if (!voxels_.managed() || !voxels.valid()) {
        return std::unexpected(model_error::invalid_handle);
    }
    const auto source = read_voxels();
    if (!source.valid()) {
        return std::unexpected(model_error::stale_handle);
    }
    const auto retained = voxels.view();
    if (retained.size() != source.size()) {
        return std::unexpected(model_error::invalid_extents);
    }
    if (retained.world_units_per_voxel() != source.world_units_per_voxel()) {
        return std::unexpected(model_error::invalid_units);
    }
    retained_voxels_ = std::move(voxels);
    return {};
}

auto chunk_volume::bind_voxels(
    model_resource voxels
) -> std::expected<void, model_error> {
    if (!voxels.managed() || !voxels.valid() ||
        voxels.reference().kind != model_kind::dynamic_instance) {
        return std::unexpected(model_error::invalid_handle);
    }
    if (boundary_ != nullptr && boundary_.use_count() != 1) {
        boundary_ = std::make_shared<model_boundary>(*boundary_);
    }
    voxels_ = std::move(voxels);
    retained_voxels_.reset();
    return {};
}

auto chunk_volume::set_boundary_air(
    spatial::cube::face face
) -> void {
    const bool known = has_boundary_slice(face);
    if (boundary_ == nullptr) {
        boundary_ = std::make_shared<model_boundary>();
    }

    if (known &&
        std::ranges::all_of(boundary_->faces[face].rows, [](uint64 row) { return row == 0; }) &&
        std::ranges::all_of(boundary_->leaf_faces[face].rows, [](uint64 row) {
            return row == 0;
        })) {
        return;
    }

    boundary_->faces[face].clear();
    boundary_->leaf_faces[face].clear();
    boundary_->valid |= spatial::cube::face_mask(face);
    ++boundary_revision_;
}

auto chunk_volume::set_boundary_slice(
    spatial::cube::face face, content_read_view neighbor
) -> void {
    constexpr int32 side = face_occupancy::side;

    if (neighbor.width() != side || neighbor.height() != side || neighbor.depth() != side) {
        return;
    }

    const bool known = has_boundary_slice(face);
    if (boundary_ == nullptr) {
        boundary_ = std::make_shared<model_boundary>();
    }

    auto& plane = boundary_->faces[face];

    auto& leaves               = boundary_->leaf_faces[face];
    const auto previous_plane  = plane.rows;
    const auto previous_leaves = leaves.rows;

    switch (neighbor.scan_fill()) {
        case model_fill::solid:
            plane.rows.fill(~uint64{0});
            leaves.clear();
            break;
        case model_fill::air:
            plane.clear();
            leaves.clear();
            break;
        case model_fill::mixed:
            static_cast<void>(neighbor.extract_face(
                spatial::cube::opposite(face), plane, swaying_materials(), leaves
            ));
            break;
    }

    boundary_->valid |= spatial::cube::face_mask(face);
    if (!known || previous_plane != plane.rows || previous_leaves != leaves.rows) {
        ++boundary_revision_;
    }
}

auto chunk_volume::is_boundary_solid(
    spatial::cube::face face, int32 x, int32 y, int32 z
) const -> bool {
    const vec2i on_plane = spatial::cube::project_onto_face_plane(face, vec3i{x, y, z});
    return boundary_->faces[face].test(on_plane.x, on_plane.y);
}

auto chunk_volume::boundaries_are_solid() const -> bool {
    if (boundary_ == nullptr || boundary_->valid != spatial::cube::all_faces_mask) {
        return false;
    }

    const auto mdl = read_voxels();
    if (mdl.width() != face_occupancy::side || mdl.height() != face_occupancy::side ||
        mdl.depth() != face_occupancy::side) {
        return false;
    }

    return std::ranges::all_of(boundary_->faces, [](const face_occupancy& face) -> bool {
        return std::ranges::all_of(face.rows, [](uint64 row) -> bool { return row == ~uint64{0}; });
    });
}

}  // namespace vw::content
