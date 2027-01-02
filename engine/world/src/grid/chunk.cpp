module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

chunk::chunk(
    world& w,
    vec3i coord,
    std::shared_ptr<::vw::content::chunk_volume> content,
    int32 world_units_per_voxel,
    ::vw::content::model_owner owner
)
    : world_(&w)
    , coord_(coord)
    , world_units_per_voxel_(world_units_per_voxel)
    , ent_(invalid_entity)
    , volume_(
          content ? std::make_shared<::vw::content::chunk_volume>(content->clone_terrain()) :
                    nullptr
      ) {
    const auto voxels = volume_ ? volume_->read_voxels() : ::vw::content::model_view{};
    if (!voxels.valid() || voxels.size() != vec3i{size}) {
        throw std::logic_error{"terrain requires a complete chunk volume"};
    }
    volume_->adopt_light(content->take_light());
    create_owner_(std::move(owner));
    fill_           = ::vw::content::scan_fill(volume_->read_voxels());
    loaded_terrain_ = fill_ != ::vw::content::model_fill::air;
    for (const spatial::cube::face face : spatial::cube::faces) {
        if (volume_->has_boundary_slice(face)) {
            known_neighbors_ |= spatial::cube::face_mask(face);
        }
    }

    const bool has_faces = fill_ == ::vw::content::model_fill::mixed ||
        (fill_ == ::vw::content::model_fill::solid && !volume_->boundaries_are_solid());

    if (has_faces) {
        try {
            create_entity_();
        } catch (...) {
            world_->destroy(ent_);
            ent_ = invalid_entity;
            throw;
        }
        return;
    }

    volume_->release_boundary();
}

chunk::chunk(
    world& w,
    vec3i coord,
    std::shared_ptr<::vw::content::chunk_volume> content,
    int32 world_units_per_voxel,
    std::nullptr_t
)
    : world_(&w)
    , coord_(coord)
    , world_units_per_voxel_(world_units_per_voxel)
    , ent_(invalid_entity)
    , volume_(std::move(content))
    , fill_(::vw::content::scan_fill(volume_->read_voxels())) {}

auto chunk::create_owner_(
    ::vw::content::model_owner owner
) -> void {
    auto& w = *world_;

    ent_ =
        w.create()
            .with<transform_component>()
            .with<model_component>()
            .with(world_grid_component{volume_})
            .get_entity();

    try {
        w.edit<model_component>(ent_).visible = false;
        auto& models                          = w.system<model_system>();
        std::expected<void, ::vw::content::model_error> attached;
        if (owner.valid()) {
            if (owner.handle() != volume_->voxel_resource()) {
                throw std::logic_error{"terrain volume and owner describe different models"};
            }
            attached = models.adopt(ent_, std::move(owner));
        } else if (volume_->retained_voxels().valid()) {
            attached = models.restore(ent_, volume_->retained_voxels());
        } else {
            attached = models.assign_copy(ent_, volume_->voxel_resource());
        }
        if (!attached) {
            throw std::logic_error{"terrain model ownership could not be published"};
        }
        const auto bound = volume_->bind_voxels(models.resource(ent_));
        if (!bound) {
            throw std::logic_error{"terrain volume could not borrow its owner binding"};
        }
        const auto world_pos = vec3f{
            static_cast<float32>(coord_.x * size * world_units_per_voxel_),
            static_cast<float32>(coord_.y * size * world_units_per_voxel_),
            static_cast<float32>(coord_.z * size * world_units_per_voxel_)
        };

        const auto vs = static_cast<float32>(world_units_per_voxel_);
        w.edit<ecs::transform_component>(ent_).set_position(world_pos);
        w.edit<ecs::transform_component>(ent_).set_scale({vs, vs, vs});
    } catch (...) {
        w.destroy(ent_);
        ent_ = invalid_entity;
        throw;
    }
}

auto chunk::create_entity_() -> void {
    auto& w = *world_;
    w.modify(ent_).with<lod_component>().with<spatial_component>();
    w.edit<ecs::spatial_component>(ent_).layer = spatial_layer::terrain;
    w.edit<model_component>(ent_).visible      = true;
    drawn_                                     = true;
}

auto chunk::ensure_entity() -> bool {
    if (world_ == nullptr || drawn_) {
        return false;
    }

    create_entity_();
    return true;
}

chunk::~chunk() {
    if (world_ != nullptr && ent_.is_valid()) {
        world_->destroy(ent_);
    }
}

chunk::chunk(
    chunk&& other
) noexcept
    : world_(other.world_)
    , coord_(other.coord_)
    , world_units_per_voxel_(other.world_units_per_voxel_)
    , ent_(other.ent_)
    , volume_(std::move(other.volume_))
    , fill_(other.fill_)
    , known_neighbors_(other.known_neighbors_)
    , drawn_(other.drawn_)
    , loaded_terrain_(other.loaded_terrain_)
    , bared_stone_(other.bared_stone_)
    , metadata_(std::move(other.metadata_))
    , activity_revision_(other.activity_revision_) {
    other.world_ = nullptr;
    other.ent_   = invalid_entity;
    other.drawn_ = false;
}

auto chunk::operator=(
    chunk&& other
) noexcept -> chunk& {
    if (this != &other) {
        if (world_ != nullptr && ent_.is_valid()) {
            world_->destroy(ent_);
        }
        world_                 = other.world_;
        coord_                 = other.coord_;
        world_units_per_voxel_ = other.world_units_per_voxel_;
        ent_                   = other.ent_;
        volume_                = std::move(other.volume_);
        fill_                  = other.fill_;
        known_neighbors_       = other.known_neighbors_;
        drawn_                 = other.drawn_;
        loaded_terrain_        = other.loaded_terrain_;
        bared_stone_           = other.bared_stone_;
        metadata_              = std::move(other.metadata_);
        activity_revision_     = other.activity_revision_;
        other.world_           = nullptr;
        other.ent_             = invalid_entity;
        other.drawn_           = false;
    }
    return *this;
}

auto chunk::get_voxel(
    vec3i local
) const -> voxel {
    return volume_->read_voxels().voxel_at(local);
}

auto chunk::refresh_fill() -> void {
    fill_ = ::vw::content::scan_fill(volume_->read_voxels());
    if (fill_ == ::vw::content::model_fill::air) {
        loaded_terrain_ = false;
    }
}

auto chunk::set_voxel(
    int32 x, int32 y, int32 z, voxel v
) -> void {
    const auto edited = world_->system<model_system>().edit(
        ent_, [&](::vw::content::model_edit& writer) { return writer.set_voxel({x, y, z}, v); }
    );
    if (!edited) {
        std::terminate();
    }
    fill_ = ::vw::content::scan_fill(volume_->read_voxels());
}

auto chunk::fill_box(
    vec3i from, vec3i to, voxel v, bool only_empty, std::vector<vec3i>& written
) -> void {
    written.clear();
    {
        const auto voxels = volume_->read_voxels();
        const auto edited =
            world_->system<model_system>().edit(ent_, [&](::vw::content::model_edit& writer) {
                constexpr int32 page = ::vw::content::voxel_page_size;
                const auto fill_page = [&](vec3i low, vec3i high) {
                    for (int32 y = low.y; y <= high.y; ++y) {
                        for (int32 z = low.z; z <= high.z; ++z) {
                            for (int32 x = low.x; x <= high.x; ++x) {
                                const voxel was = voxels.voxel_at({x, y, z});
                                if (was == v || (only_empty && !was.is_empty())) {
                                    continue;
                                }
                                if (!writer.set_voxel({x, y, z}, v))
                                    std::terminate();
                                written.push_back({x, y, z});
                            }
                        }
                    }
                };

                for (int32 py = from.y / page; py <= to.y / page; ++py) {
                    for (int32 pz = from.z / page; pz <= to.z / page; ++pz) {
                        for (int32 px = from.x / page; px <= to.x / page; ++px) {
                            const auto colors = voxels.page_at({px, py, pz}).colors;
                            if (colors.is_uniform() &&
                                (colors.uniform.is_empty() ? v.is_empty() : only_empty)) {
                                continue;
                            }
                            const vec3i base{px * page, py * page, pz * page};
                            fill_page(
                                {std::max(from.x, base.x),
                                 std::max(from.y, base.y),
                                 std::max(from.z, base.z)},
                                {std::min(to.x, base.x + page - 1),
                                 std::min(to.y, base.y + page - 1),
                                 std::min(to.z, base.z + page - 1)}
                            );
                        }
                    }
                }
            });
        if (!edited) {
            std::terminate();
        }
    }
    if (!written.empty()) {
        fill_ = ::vw::content::scan_fill(volume_->read_voxels());
    }
}

auto chunk::set_voxel(
    vec3i local, voxel v
) -> void {
    set_voxel(local.x, local.y, local.z, v);
}

auto chunk::set_state(
    vec3i local, voxel_state state
) -> void {
    const auto edited = world_->system<model_system>().edit(
        ent_, [&](::vw::content::model_edit& writer) { return writer.set_state(local, state); }
    );
    if (!edited) {
        std::terminate();
    }
}

auto chunk::get_volume() const -> const std::shared_ptr<::vw::content::chunk_volume>& {
    return volume_;
}

auto chunk::get_entity() const -> entity {
    return ent_;
}

auto chunk::is_drawn() const -> bool {
    return drawn_;
}

auto chunk::is_solid() const -> bool {
    return fill_ == ::vw::content::model_fill::solid;
}

auto chunk::known_neighbors() const -> uint8 {
    return known_neighbors_;
}

auto chunk::set_known_neighbors(
    uint8 mask
) -> void {
    known_neighbors_ = mask;
}

auto chunk::set_activity(
    const cell_activity& value
) -> void {
    if (metadata_.activity != value) {
        metadata_.set_activity(value);
        ++activity_revision_;
    }
}

auto chunk::set_active_cells(
    std::size_t page, const cell_activity& cells
) -> bool {
    if (!metadata_.set_active_cells(page, cells)) {
        return false;
    }
    ++activity_revision_;
    return true;
}

}  // namespace vw::ecs
