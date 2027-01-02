module vw.world.content;

import std;
import vw.core;

namespace vw::content {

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
    model_snapshot&& voxels
) -> std::expected<void, model_error> {
    if (!voxels.valid()) {
        return std::unexpected(model_error::invalid_handle);
    }
    const auto source = read_voxels();
    if (!source.valid()) {
        return std::unexpected(model_error::stale_handle);
    }
    const auto retained = voxels.read();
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
    model voxels
) -> std::expected<void, model_error> {
    if (!voxels.valid()) {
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

    if (known && !boundary_->simulated_faces[face] &&
        std::ranges::all_of(boundary_->faces[face].rows, [](uint64 row) { return row == 0; }) &&
        std::ranges::all_of(boundary_->leaf_faces[face].rows, [](uint64 row) {
            return row == 0;
        })) {
        return;
    }

    boundary_->faces[face].clear();
    boundary_->leaf_faces[face].clear();
    boundary_->simulated_faces[face].reset();
    boundary_->valid |= spatial::cube::face_mask(face);
    ++boundary_revision_;
}

auto chunk_volume::set_boundary_stone(
    spatial::cube::face face
) -> void {
    const bool known = has_boundary_slice(face);
    if (boundary_ == nullptr) {
        boundary_ = std::make_shared<model_boundary>();
    }
    auto& plane          = boundary_->faces[face];
    const auto previous  = plane.rows;
    const bool separated = boundary_->simulated_faces[face] != nullptr ||
        std::ranges::any_of(boundary_->leaf_faces[face].rows, [](uint64 row) { return row != 0; });
    plane.rows.fill(~uint64{0});
    boundary_->leaf_faces[face].clear();
    boundary_->simulated_faces[face].reset();
    boundary_->valid |= spatial::cube::face_mask(face);
    if (!known || separated || previous != plane.rows) {
        ++boundary_revision_;
    }
}

auto chunk_volume::closes_face(
    spatial::cube::face face, const material_set& swaying
) const -> bool {
    const auto voxels = read_voxels();
    if (!voxels.valid() || voxels.size() != vec3i{side}) {
        return false;
    }
    face_occupancy plane;
    face_occupancy leaves;
    return extract_face(voxels, face, plane, swaying, leaves) &&
        std::ranges::all_of(plane.rows, [](uint64 row) { return row == ~uint64{0}; });
}

auto chunk_volume::set_boundary_slice(
    spatial::cube::face face,
    model_view neighbor,
    const material_set& swaying,
    const material_set& simulated
) -> void {
    if (!neighbor.valid() || neighbor.size() != vec3i{side, side, side}) {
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

    face_occupancy grains;
    static_cast<void>(extract_face(
        neighbor, spatial::cube::opposite(face), plane, swaying, leaves, simulated, &grains
    ));
    auto& previous_grains = boundary_->simulated_faces[face];
    const bool any        = std::ranges::any_of(grains.rows, [](uint64 row) { return row != 0; });
    const bool changed    = previous_grains ? previous_grains->rows != grains.rows : any;
    if (changed) {
        previous_grains = any ? std::make_shared<face_occupancy>(grains) : nullptr;
    }

    boundary_->valid |= spatial::cube::face_mask(face);
    if (!known || changed || previous_plane != plane.rows || previous_leaves != leaves.rows) {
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
    if (!mdl.valid() || mdl.size() != vec3i{face_occupancy::side}) {
        return false;
    }

    return std::ranges::all_of(boundary_->faces, [](const face_occupancy& face) -> bool {
        return std::ranges::all_of(face.rows, [](uint64 row) -> bool { return row == ~uint64{0}; });
    });
}

}  // namespace vw::content
