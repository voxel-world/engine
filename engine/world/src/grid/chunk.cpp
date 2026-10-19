module vw.world;

import std;
import vw.core;
import vw.asset;

namespace vw::ecs {

chunk::chunk(
    world& w, vec3i coord, std::shared_ptr<asset::chunk_volume> content, int32 world_units_per_voxel
)
    : world_(&w)
    , coord_(coord)
    , world_units_per_voxel_(world_units_per_voxel)
    , ent_(invalid_entity)
    , volume_(std::move(content))
    , fill_(volume_->voxels().scan_fill()) {
    for (const face_direction face : all_face_directions) {
        if (volume_->has_boundary_slice(face)) {
            known_neighbors_ |= face_bit(face);
        }
    }

    const bool has_faces = fill_ == asset::model_fill::mixed ||
        (fill_ == asset::model_fill::solid && !volume_->boundaries_are_solid());

    if (has_faces) {
        create_entity_();
        return;
    }

    volume_->release_boundary();
}

auto chunk::create_entity_() -> void {
    auto& w = *world_;

    ent_ = w.create()
        .with<transform_component>()
        .with<model_component>()
        .with<lod_component>()
        .with<spatial_component>()
        .get_entity();

    auto world_pos = vec3f{
        static_cast<float32>(coord_.x * size * world_units_per_voxel_),
        static_cast<float32>(coord_.y * size * world_units_per_voxel_),
        static_cast<float32>(coord_.z * size * world_units_per_voxel_)
    };

    auto vs = static_cast<float32>(world_units_per_voxel_);
    w.system<transform_system>().modify(ent_)
        .set_position(world_pos)
        .set_scale({vs, vs, vs});
    w.system<model_system>().modify(ent_).set_chunk(volume_);
    w.system<spatial_system>().modify(ent_).set_layer(spatial_layer::terrain);
}

auto chunk::ensure_entity() -> bool {
    if (world_ == nullptr || ent_.is_valid()) {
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
    , fixtures_(std::move(other.fixtures_))
    , covered_(std::move(other.covered_))
    , fixture_cells_(std::move(other.fixture_cells_)) {
    other.world_ = nullptr;
    other.ent_   = invalid_entity;
}

auto chunk::operator=(
    chunk&& other
) noexcept -> chunk& {
    if (this != &other) {
        if (world_ != nullptr && ent_.is_valid()) {
            world_->destroy(ent_);
        }
        world_       = other.world_;
        coord_       = other.coord_;
        world_units_per_voxel_ = other.world_units_per_voxel_;
        ent_             = other.ent_;
        volume_          = std::move(other.volume_);
        fill_            = other.fill_;
        known_neighbors_ = other.known_neighbors_;
        fixtures_        = std::move(other.fixtures_);
        covered_         = std::move(other.covered_);
        fixture_cells_   = std::move(other.fixture_cells_);
        other.world_ = nullptr;
        other.ent_   = invalid_entity;
    }
    return *this;
}

auto chunk::get_voxel(
    int32 x, int32 y, int32 z
) const -> voxel {
    return volume_->voxels().get_voxel(x, y, z);
}

auto chunk::get_voxel(
    vec3i local
) const -> voxel {
    return volume_->voxels().get_voxel(local);
}

auto chunk::get_matter(
    vec3i local
) const -> matter {
    return volume_->voxels().get_matter(local);
}

auto chunk::set_voxel(
    int32 x, int32 y, int32 z, matter v
) -> void {
    volume_->voxels().set_voxel(x, y, z, v);
    fill_ = volume_->voxels().scan_fill();
}

auto chunk::fill_box(
    vec3i from, vec3i to, matter v, bool only_empty, std::vector<vec3i>& written
) -> void {
    written.clear();
    {
        asset::model& voxels = volume_->voxels();
        asset::model_writer writer{voxels};
        constexpr int32 page = asset::voxel_page_size;
        const auto fill_page = [&](vec3i low, vec3i high) {
            for (int32 y = low.y; y <= high.y; ++y) {
                for (int32 z = low.z; z <= high.z; ++z) {
                    for (int32 x = low.x; x <= high.x; ++x) {
                        const matter was = voxels.get_matter({x, y, z});
                        if (was == v || (only_empty && !was.is_empty())) {
                            continue;
                        }
                        writer.set(x, y, z, v);
                        written.push_back({x, y, z});
                    }
                }
            }
        };

        for (int32 py = from.y / page; py <= to.y / page; ++py) {
            for (int32 pz = from.z / page; pz <= to.z / page; ++pz) {
                for (int32 px = from.x / page; px <= to.x / page; ++px) {
                    const auto mode = voxels.get_page_mode(px, py, pz);
                    if ((mode == asset::page_mode::empty && v.is_empty()) ||
                        (mode == asset::page_mode::uniform && only_empty)) {
                        continue;
                    }
                    const vec3i base{px * page, py * page, pz * page};
                    fill_page(
                        {std::max(from.x, base.x), std::max(from.y, base.y), std::max(from.z, base.z)},
                        {
                            std::min(to.x, base.x + page - 1), std::min(to.y, base.y + page - 1),
                            std::min(to.z, base.z + page - 1)
                        }
                    );
                }
            }
        }
    }
    if (!written.empty()) {
        fill_ = volume_->voxels().scan_fill();
    }
}

auto chunk::set_voxel(
    vec3i local, matter v
) -> void {
    set_voxel(local.x, local.y, local.z, v);
}

auto chunk::is_empty(
    int32 x, int32 y, int32 z
) const -> bool {
    return volume_->voxels().is_empty(x, y, z);
}

auto chunk::get_model() const -> const std::shared_ptr<asset::model>& {
    return volume_->shared_voxels();
}

auto chunk::get_volume() const -> const std::shared_ptr<asset::chunk_volume>& {
    return volume_;
}

auto chunk::get_entity() const -> entity {
    return ent_;
}

auto chunk::is_drawn() const -> bool {
    return ent_.is_valid();
}

auto chunk::is_solid() const -> bool {
    return fill_ == asset::model_fill::solid;
}

auto chunk::known_neighbors() const -> uint8 {
    return known_neighbors_;
}

auto chunk::set_known_neighbors(uint8 mask) -> void {
    known_neighbors_ = mask;
}

auto chunk::seat_fixture(
    fixture_entry entry
) -> void {
    if (world_ == nullptr) {
        return;
    }
    auto& physics = world_->system<physics_system>();
    entry.bodies.clear();
    for (const physics::oriented_box& box : entry.boxes) {
        entry.bodies.push_back(physics.add_fixed_box(entry.owner, box, entry.layer));
    }
    fixtures_.push_back(std::move(entry));
}

auto chunk::release_bodies_(
    fixture_entry& entry
) -> void {
    if (world_ != nullptr) {
        auto& physics = world_->system<physics_system>();
        for (const physics::body_id body : entry.bodies) {
            physics.remove_fixed_box(body);
        }
    }
    entry.bodies.clear();
}

auto chunk::unseat_fixture(
    entity owner
) -> std::optional<fixture_entry> {
    const auto found = std::ranges::find(fixtures_, owner, &fixture_entry::owner);
    if (found == fixtures_.end()) {
        return std::nullopt;
    }
    fixture_entry gone = std::move(*found);
    fixtures_.erase(found);
    release_bodies_(gone);
    return gone;
}

auto chunk::get_fixtures() const -> std::span<const fixture_entry> {
    return fixtures_;
}

// см. docs/world.md#опора-мебели
auto chunk::check_support(
    const std::function<bool(vec3i)>& solid_cell, std::vector<fixture_entry>& broken
) -> void {
    const auto stands = [&](const fixture_entry& entry) {
        for (int32 z = entry.under_low.z; z <= entry.under_high.z; ++z) {
            for (int32 x = entry.under_low.x; x <= entry.under_high.x; ++x) {
                if (solid_cell({x, entry.under_low.y, z})) {
                    return true;
                }
            }
        }
        return false;
    };
    for (auto it = fixtures_.begin(); it != fixtures_.end();) {
        if (stands(*it)) {
            ++it;
            continue;
        }
        release_bodies_(*it);
        broken.push_back(std::move(*it));
        it = fixtures_.erase(it);
    }
}

auto chunk::fixture_at(
    vec3i local
) const -> entity {
    for (const auto& [at, owner] : covered_) {
        if (at == local) {
            return owner;
        }
    }
    return invalid_entity;
}

// см. docs/world.md#мебель-в-чанке
auto chunk::cover(
    vec3i local, entity owner
) -> void {
    const std::pair<vec3i, entity> one{local, owner};
    if (std::ranges::find(covered_, one) != covered_.end()) {
        return;
    }
    covered_.push_back(one);
    mark_fixture_cell_(local);
}

auto chunk::uncover(
    entity owner
) -> void {
    std::erase_if(covered_, [&](const std::pair<vec3i, entity>& one) { return one.second == owner; });
    fixture_cells_.clear();
    for (const auto& one : covered_) {
        mark_fixture_cell_(one.first);
    }
}

auto chunk::mark_fixture_cell_(
    vec3i local
) -> void {
    if (fixture_cells_.empty()) {
        fixture_cells_.assign(volume / 64, 0);
    }
    const std::size_t bit = cell_bit_(local);
    fixture_cells_[bit / 64] |= uint64{1} << (bit % 64);
}

}  // namespace vw::ecs
