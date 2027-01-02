module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import :vk;

namespace vw::gfx {

namespace {

auto key_of(
    entity ent
) -> instance_key {
    return instance_key{.id = ent.index, .generation = ent.generation};
}

auto entity_of(
    instance_key key
) -> entity {
    return entity{.index = key.id, .generation = key.generation};
}

auto sorted_erase(
    std::vector<entity>& v, entity e
) -> void {
    auto it = std::lower_bound(v.begin(), v.end(), e);
    if (it != v.end() && *it == e) {
        v.erase(it);
    }
}

template <typename Iter>
auto sorted_merge_range(
    std::vector<entity>& dst, Iter first, Iter last
) -> void {
    if (first == last)
        return;
    auto old_size = static_cast<std::ptrdiff_t>(dst.size());
    dst.insert(dst.end(), first, last);
    std::sort(dst.begin() + old_size, dst.end());
    std::inplace_merge(dst.begin(), dst.begin() + old_size, dst.end());
    dst.erase(std::unique(dst.begin(), dst.end()), dst.end());
}

auto shown_bounds(
    const ecs::world& scene, entity ent
) -> vw::spatial::aabb {
    const auto* bounded = scene.try_get<model_bounds_component>(ent);
    if (bounded == nullptr || !bounded->valid) {
        return {};
    }
    return bounded->shown_bounds;
}

}  // namespace

combined_buffer_pool::combined_buffer_pool(
    vulkan_context& context,
    deletion_queue& deletion,
    vk::DescriptorPool descriptor_pool,
    vk::DescriptorSetLayout descriptor_set_layout,
    vk::DescriptorSetLayout compute_descriptor_set_layout,
    model_occupancy_buffer& model_volumes
)
    : context_(&context)
    , model_volumes_(&model_volumes)
    , deletion_(&deletion)
    , staging_(context, 32 * 1024 * 1024)
    , descriptor_pool_(descriptor_pool)
    , descriptor_set_layout_(descriptor_set_layout)
    , compute_descriptor_set_layout_(compute_descriptor_set_layout) {}

namespace {

auto flash_of(
    const ecs::world& world, ecs::entity ent
) -> float32 {
    const auto* flash = world.try_get<ecs::flash_component>(ent);
    return flash != nullptr ? flash->packed() : 0.0f;
}

}  // namespace

auto combined_buffer_pool::release_volume_(
    entity_buffer_info& info
) -> void {
    if (!info.volume_model) {
        return;
    }
    model_volumes_->release(*info.volume_model);
    info.volume_model.reset();
}

auto pending_cell_mesh::departing(
    const ecs::world& world, entity owner
) -> bool {
    const auto* part = world.try_get<world_grid_component>(owner);
    if (!part || !part->volume) {
        return false;
    }
    if (part->volume->stationary_snapshot()) {
        return true;
    }
    const auto* grid = world.system<world_grid_system>().grid();
    if (!grid || grid->moving_cells().empty()) {
        return false;
    }
    const auto base = grid->cell_of(world.get<transform_component>(owner).get_position());
    return std::ranges::any_of(grid->moving_cells(), [&](const auto& grain) {
        const auto local = grain.origin - base;
        return local.x >= 0 && local.x < chunk::size && local.y >= 0 && local.y < chunk::size &&
            local.z >= 0 && local.z < chunk::size;
    });
}

auto pending_cell_mesh::before_upload(
    const ecs::world& world, entity owner, std::span<const pending_cell_mesh> previous
) -> std::optional<pending_cell_mesh> {
    const auto* part = world.try_get<world_grid_component>(owner);
    if (!part || !part->volume) {
        return std::nullopt;
    }
    const auto it =
        std::ranges::lower_bound(previous, owner, std::less<>{}, &pending_cell_mesh::owner);
    if (it != previous.end() && it->owner == owner) {
        return pending_cell_mesh{owner, it->simulated, true};
    }
    if (!departing(world, owner)) {
        return std::nullopt;
    }
    auto mask = std::make_shared<vw::content::voxel_occupancy>();
    if (!vw::content::build_rows_of(
            part->volume->stationary_voxels(), *mask, world.catalog().materials.simulated()
        )) {
        return std::nullopt;
    }
    return pending_cell_mesh{owner, std::move(mask), true};
}

auto combined_buffer_pool::track(
    world_type& world
) -> void {
    const auto& destroyed = world.destroyed();
    destroyed_pending_entities_.insert(
        destroyed_pending_entities_.end(), destroyed.begin(), destroyed.end()
    );

    const auto& model_changed = world.changed<model_component>();
    sorted_merge_range(mesh_pending_entities_, model_changed.begin(), model_changed.end());

    const auto& shown_changed = world.changed<shown_transform>();
    sorted_merge_range(transform_pending_entities_, shown_changed.begin(), shown_changed.end());

    const auto& bounds_changed = world.changed<model_bounds_component>();
    sorted_merge_range(transform_pending_entities_, bounds_changed.begin(), bounds_changed.end());
}

auto combined_buffer_pool::mark_mesh_ready(
    entity ent
) -> void {
    const auto it =
        std::lower_bound(mesh_pending_entities_.begin(), mesh_pending_entities_.end(), ent);
    if (it == mesh_pending_entities_.end() || *it != ent) {
        mesh_pending_entities_.insert(it, ent);
    }
}

auto combined_buffer_pool::update(
    world_type& world, const camera& camera, vk::CommandBuffer cmd, mesh_pool& pool
) -> void {
    staging_.begin_frame();

    stats_.timing.destroyed_ms = measure_ms([&] { process_destroyed_(world); });

    stats_.timing.meshes_ms =
        measure_ms([&] { update_meshes_(world, camera.get_position(), pool); });

    stats_.timing.transforms_ms = measure_ms([&] {
        update_transforms_(world);
        for (const auto& buffer : buffers_) {
            buffer->settle_motion();
        }
    });

    stats_.chunk_cull.walk_ms = measure_ms([&] {
        update_chunk_visibility_(world, camera.get_position(), !camera.is_orthographic());
    });

    stats_.timing.staging_flush_ms = measure_ms([&] { staging_.flush(cmd); });
}

const std::vector<std::unique_ptr<combined_buffer>>& combined_buffer_pool::get_buffers() const {
    return buffers_;
}

auto combined_buffer_pool::process_destroyed_(
    world_type& world
) -> void {
    for (auto ent : destroyed_pending_entities_) {
        set_hidden_(ent, false);
        if (auto* info = entity_buffer_infos_.get(ent)) {
            release_volume_(*info);
            if (const auto swapped = buffers_[info->buffer_index]->free(key_of(ent))) {
                rewrite_swapped_(world, info->buffer_index, entity_of(*swapped));
            }
            entity_buffer_infos_.remove(ent);
        }
        chunk_links_.erase(ent);
        sorted_erase(mesh_pending_entities_, ent);
        sorted_erase(transform_pending_entities_, ent);
    }
    destroyed_pending_entities_.clear();
}

auto combined_buffer_pool::get_chunk_size_for_mesh(
    uint32 quad_count
) -> buffer_chunk_size {
    uint32 chunk = 64;
    while (chunk < quad_count) {
        chunk += (chunk + 1) / 2;
    }

    return buffer_chunk_size{chunk};
}

auto combined_buffer_pool::get_index_buffer() const -> vk::Buffer {
    return index_buffer_ ? index_buffer_->get_buffer() : nullptr;
}

auto combined_buffer_pool::ensure_index_pattern_(
    uint32 quads
) -> void {
    if (index_buffer_ && quads <= index_quads_) {
        return;
    }

    constexpr uint32 first_pattern_quads = 32768;
    quads                                = std::max({quads, index_quads_ * 2, first_pattern_quads});
    index_quads_                         = quads;

    constexpr std::array<uint32, 6> corners{0, 1, 2, 2, 3, 0};
    std::vector<uint32> pattern(static_cast<std::size_t>(quads) * corners.size());
    uint32* out = pattern.data();
    for (uint32 i = 0; i < quads; ++i) {
        for (const uint32 corner : corners) {
            *out++ = (i * 4) + corner;
        }
    }

    const auto bytes = pattern.size() * sizeof(uint32);

    if (index_upload_) {
        deletion_->retire(std::move(index_upload_));
    }

    index_upload_ = std::make_unique<index_buffer>(*context_, bytes);
    index_upload_->copy_from_vector(pattern);

    auto buffer = std::make_unique<device_index_buffer>(*context_, bytes);
    staging_.copy_buffer(index_upload_->get_buffer(), 0, buffer->get_buffer(), 0, bytes);

    if (index_buffer_) {
        deletion_->retire(std::move(index_buffer_));
    }
    index_buffer_ = std::move(buffer);
}

auto combined_buffer_pool::get_or_create_buffer(
    const buffer_chunk_size& chunk_size
) -> combined_buffer* {
    ensure_index_pattern_(chunk_size.quad_count);

    if (chunk_size_to_buffer_index_.contains(chunk_size)) {
        auto buffer_index = chunk_size_to_buffer_index_[chunk_size];
        return buffers_[buffer_index].get();
    }

    auto buffer_index = buffers_.size();
    buffers_.push_back(
        std::make_unique<combined_buffer>(
            *context_,
            chunk_size,
            descriptor_pool_,
            descriptor_set_layout_,
            compute_descriptor_set_layout_,
            staging_,
            *deletion_
        )
    );
    chunk_size_to_buffer_index_[chunk_size] = buffer_index;

    return buffers_[buffer_index].get();
}

auto combined_buffer_pool::mesh_write_budget() const -> uint32 {
    constexpr uint32 estimated_avg_mesh_cost = 32 * 1024;
    constexpr uint32 min_writes              = 4;
    constexpr uint32 max_writes              = 16;
    constexpr uint32 loading_writes          = 128;

    return std::clamp(
        static_cast<uint32>(staging_.frame_capacity() / estimated_avg_mesh_cost),
        min_writes,
        loading_ ? loading_writes : max_writes
    );
}

auto combined_buffer_pool::update_meshes_(
    world_type& world, const vec3f& camera_pos, mesh_pool& pool
) -> void {
    sort_keys_.clear();
    sort_keys_.reserve(mesh_pending_entities_.size());
    settled_entities_.clear();
    const auto forget = [&](entity ent) {
        set_hidden_(ent, false);
        if (auto* info = entity_buffer_infos_.get(ent)) {
            release_volume_(*info);
            if (const auto swapped = buffers_[info->buffer_index]->free(key_of(ent))) {
                rewrite_swapped_(world, info->buffer_index, entity_of(*swapped));
            }
            entity_buffer_infos_.remove(ent);
        }
        chunk_links_.erase(ent);
        settled_entities_.push_back(ent);
    };
    for (entity ent : mesh_pending_entities_) {
        const auto* model = world.try_get<model_component>(ent);
        if (model == nullptr || !model->has_model() || !model->visible ||
            !world.has<transform_component>(ent)) {
            forget(ent);
            continue;
        }
        float32 dist_sq    = 0.0f;
        const auto* bounds = world.try_get<model_bounds_component>(ent);
        if (bounds != nullptr && bounds->valid) {
            const auto diff = bounds->shown_bounds.center() - camera_pos;
            dist_sq         = (diff.x * diff.x) + (diff.y * diff.y) + (diff.z * diff.z);
        }
        sort_keys_.push_back(
            {.held = entity_buffer_infos_.has(ent), .dist_sq = dist_sq, .ent = ent}
        );
    }

    constexpr float32 write_ms         = 0.15F;
    constexpr std::size_t write_window = 64;

    const uint32 max_mesh_writes = mesh_write_budget();
    uint32 mesh_writes           = 0;
    budget_slice slice{world.resource<frame_budget>(), write_ms};
    stats_.meshes_placed    = 0;
    stats_.meshes_rewritten = 0;

    uploaded_models_.clear();

    std::size_t ordered = 0;
    for (std::size_t i = 0; i < sort_keys_.size(); ++i) {
        if (mesh_writes >= max_mesh_writes || slice.exhausted()) {
            break;
        }
        if (i == ordered) {
            ordered = i == 0 ? std::min(sort_keys_.size(), write_window) : sort_keys_.size();
            std::partial_sort(
                sort_keys_.begin() + static_cast<std::ptrdiff_t>(i),
                sort_keys_.begin() + static_cast<std::ptrdiff_t>(ordered),
                sort_keys_.end()
            );
        }
        const entity ent = sort_keys_[i].ent;

        const auto& model_comp = world.get<model_component>(ent);

        const auto view = model_comp.read();
        if (!view.valid())
            continue;
        const int32 step   = entity_lod_step(world, ent, view);
        const auto version = mesh_version::of(world, ent, model_comp.handle);
        auto mesh_ptr      = pool.get(version, step);
        if (!mesh_ptr) {
            continue;
        }

        chunk_links_[ent] = mesh_ptr->links;

        const auto quad_count = static_cast<uint32>(mesh_ptr->quads.size());

        if (quad_count == 0) {
            set_hidden_(ent, false);
            if (auto* buffer_info = entity_buffer_infos_.get(ent)) {
                release_volume_(*buffer_info);
                if (const auto swapped = buffers_[buffer_info->buffer_index]->free(key_of(ent))) {
                    rewrite_swapped_(world, buffer_info->buffer_index, entity_of(*swapped));
                }
                entity_buffer_infos_.remove(ent);
            }
            settled_entities_.push_back(ent);
            continue;
        }

        buffer_chunk_size required_chunk_size = get_chunk_size_for_mesh(quad_count);

        const vk::DeviceSize mesh_staging_cost = (quad_count * sizeof(quad)) + sizeof(uint32) +
            sizeof(draw_command) + (sizeof(mat4f) * 3) + sizeof(std::array<vec4f, 2>);

        const mat4f transform_matrix =
            model_matrix(shown_matrix_of(world, ent), world.get<model_component>(ent));
        const vw::spatial::aabb ent_bounds = shown_bounds(world, ent);
        const auto* world_grid             = world.try_get<world_grid_component>(ent);
        const bool on_world_grid           = world_grid != nullptr && world_grid->volume != nullptr;

        const bool replacing = sort_keys_[i].held;
        if (auto* existing = entity_buffer_infos_.get(ent)) {
            auto& buffer_info = *existing;
            auto& buffer      = buffers_[buffer_info.buffer_index];

            if (buffer_info.chunk_size == required_chunk_size) {
                const auto& ent_alloc = buffer->get_allocation(key_of(ent));
                if (ent_alloc.key == mesh_key_of(version.id, mesh_ptr->lod_step)) {
                    if (staging_.available() < mesh_staging_cost) {
                        continue;
                    }
                    buffer->write_mesh(version, *mesh_ptr);
                    buffer_info.simulated = mesh_ptr->simulated;
                    auto fresh            = buffer_info.corners;
                    if (on_world_grid) {
                        release_volume_(buffer_info);
                        fresh = instance_corners::on_world_grid();
                    } else if (buffer_info.corners == instance_corners::on_world_grid()) {
                        fresh = model_volumes_->acquire(model_comp.handle);
                        buffer_info.volume_model =
                            fresh.has_volume() ? std::optional{version.id} : std::nullopt;
                    } else if (buffer_info.volume_model) {
                        fresh = model_volumes_->refresh(model_comp.handle);
                    }
                    if (fresh != buffer_info.corners || buffer_info.separate_cells) {
                        buffer_info.separate_cells = false;
                        buffer_info.corners        = fresh;
                        buffer->write_transform(
                            key_of(ent),
                            transform_matrix,
                            ent_bounds,
                            instance_shading{.corners = fresh, .flash = flash_of(world, ent)}
                        );
                    }
                    uploaded_models_.emplace_back(version, step);
                    buffer_info.bounds = ent_bounds;
                    ++mesh_writes;
                    ++stats_.meshes_rewritten;
                    settled_entities_.push_back(ent);
                    slice.done_one();
                    continue;
                }
            }

            if (staging_.available() < mesh_staging_cost) {
                continue;
            }

            release_volume_(buffer_info);

            if (const auto swapped = buffer->free(key_of(ent))) {
                rewrite_swapped_(world, buffer_info.buffer_index, entity_of(*swapped));
            }
        } else if (staging_.available() < mesh_staging_cost) {
            continue;
        }

        auto* buffer            = get_or_create_buffer(required_chunk_size);
        const auto buffer_index = chunk_size_to_buffer_index_[required_chunk_size];

        const auto corners = on_world_grid ?
            instance_corners::on_world_grid() :
            model_volumes_->acquire(model_comp.handle);

        buffer->allocate(key_of(ent), version, *mesh_ptr, transform_matrix, ent_bounds, corners);
        uploaded_models_.emplace_back(version, step);

        entity_buffer_infos_.emplace(
            ent,
            entity_buffer_info{
                .chunk_size   = required_chunk_size,
                .buffer_index = buffer_index,
                .bounds       = ent_bounds,
                .corners      = corners,
                .volume_model = corners.has_volume() ? std::optional{version.id} : std::nullopt,
                .simulated    = mesh_ptr->simulated,
            }
        );
        ++mesh_writes;
        ++(replacing ? stats_.meshes_rewritten : stats_.meshes_placed);
        settled_entities_.push_back(ent);
        slice.done_one();
    }

    std::sort(settled_entities_.begin(), settled_entities_.end());
    std::erase_if(mesh_pending_entities_, [this](entity ent) {
        return std::binary_search(settled_entities_.begin(), settled_entities_.end(), ent);
    });
    stats_.mesh_pending = static_cast<uint32>(mesh_pending_entities_.size());
    separating_.clear();
    for (const auto ent : mesh_pending_entities_) {
        const auto* info = entity_buffer_infos_.get(ent);
        if (!info || !info->simulated || info->separate_cells) {
            continue;
        }
        if (pending_cell_mesh::departing(world, ent)) {
            separating_.push_back(ent);
        }
    }
    sorted_merge_range(transform_pending_entities_, separating_.begin(), separating_.end());

    evict_uploaded_(world, pool);
}

auto combined_buffer_pool::evict_uploaded_(
    world_type& world, mesh_pool& pool
) -> void {
    if (uploaded_models_.empty()) {
        return;
    }

    upload_awaited_.assign(uploaded_models_.size(), 0);
    for (entity ent : mesh_pending_entities_) {
        if (!world.has<model_component>(ent)) {
            continue;
        }
        const auto& model_comp = world.get<model_component>(ent);
        if (!model_comp.has_model()) {
            continue;
        }
        const auto identity = mesh_version::of(world, ent, model_comp.handle);
        for (std::size_t i = 0; i < uploaded_models_.size(); ++i) {
            if (uploaded_models_[i].first == identity) {
                upload_awaited_[i] = 1;
            }
        }
    }

    for (std::size_t i = 0; i < uploaded_models_.size(); ++i) {
        if (upload_awaited_[i] == 0) {
            pool.evict(uploaded_models_[i].first, uploaded_models_[i].second);
        }
    }
}

auto combined_buffer_pool::set_hidden_(
    entity ent, bool hidden
) -> void {
    if (ent.index >= hidden_slot_.size()) {
        if (!hidden) {
            return;
        }
        hidden_slot_.resize(static_cast<std::size_t>(ent.index) + 1, no_hidden_slot);
    }
    uint32& slot = hidden_slot_[ent.index];
    if (hidden == (slot != no_hidden_slot && hidden_entities_[slot] == ent)) {
        return;
    }
    if (hidden) {
        if (slot != no_hidden_slot) {
            hidden_entities_[slot] = ent;
        } else {
            slot = static_cast<uint32>(hidden_entities_.size());
            hidden_entities_.push_back(ent);
        }
    } else {
        const entity last        = hidden_entities_.back();
        hidden_entities_[slot]   = last;
        hidden_slot_[last.index] = slot;
        hidden_entities_.pop_back();
        slot = no_hidden_slot;
    }
    hidden_changed_ = true;
}

auto combined_buffer_pool::flags_current_() const -> bool {
    if (hidden_changed_ || flags_culled_ || written_layouts_.size() != buffers_.size()) {
        return false;
    }
    for (std::size_t i = 0; i < buffers_.size(); ++i) {
        if (written_layouts_[i] != buffers_[i]->layout_revision()) {
            return false;
        }
    }
    return true;
}

auto combined_buffer_pool::hide_marked_() -> void {
    for (const auto ent : hidden_entities_) {
        const auto* info = entity_buffer_infos_.get(ent);
        if (info == nullptr) {
            continue;
        }

        const auto buffer = info->buffer_index;
        const auto slot   = buffers_[buffer]->get_allocation(key_of(ent)).instance_index;
        visibility_flags_[buffer][slot] = 0U;
    }
}

auto combined_buffer_pool::update_chunk_visibility_(
    world_type& world, const vec3f& camera_pos, bool sight_starts_at_a_point
) -> void {
    stats_.chunk_cull = chunk_cull_stats{};

    auto* grid         = world.system<ecs::world_grid_system>().grid();
    const bool culling = chunk_cull_enabled_ && grid != nullptr && sight_starts_at_a_point;
    if (!culling && flags_current_()) {
        return;
    }

    visibility_flags_.resize(buffers_.size());
    for (std::size_t i = 0; i < buffers_.size(); ++i) {
        visibility_flags_[i].assign(buffers_[i]->get_stats().instance_capacity, 1U);
    }

    hide_marked_();
    hidden_changed_ = false;
    flags_culled_   = culling;
    written_layouts_.resize(buffers_.size());
    for (std::size_t i = 0; i < buffers_.size(); ++i) {
        written_layouts_[i] = buffers_[i]->layout_revision();
    }

    if (!culling) {
        for (std::size_t i = 0; i < buffers_.size(); ++i) {
            buffers_[i]->write_visibility(visibility_flags_[i]);
        }
        return;
    }

    const auto slot_of = [&](entity ent) -> std::optional<std::pair<std::size_t, uint32>> {
        if (!ent.is_valid()) {
            return std::nullopt;
        }
        const auto* info = entity_buffer_infos_.get(ent);
        if (info == nullptr) {
            return std::nullopt;
        }
        const auto index = buffers_[info->buffer_index]->get_allocation(key_of(ent)).instance_index;
        return std::pair{info->buffer_index, index};
    };

    vec3i lo{
        std::numeric_limits<int32>::max(),
        std::numeric_limits<int32>::max(),
        std::numeric_limits<int32>::max()
    };
    vec3i hi{
        std::numeric_limits<int32>::lowest(),
        std::numeric_limits<int32>::lowest(),
        std::numeric_limits<int32>::lowest()
    };

    grid->for_each_chunk([&](vec3i coord, const ecs::chunk& c) {
        const auto ent = c.get_entity();

        lo = vec3i{std::min(lo.x, coord.x), std::min(lo.y, coord.y), std::min(lo.z, coord.z)};
        hi = vec3i{std::max(hi.x, coord.x), std::max(hi.y, coord.y), std::max(hi.z, coord.z)};

        if (const auto it = chunk_links_.find(ent); it != chunk_links_.end()) {
            ++stats_.chunk_cull.known_links;
            if (it->second.is_sealed()) {
                ++stats_.chunk_cull.sealed;
            }
            for (const auto& cell : it->second.cells) {
                if (cell.merged) {
                    ++stats_.chunk_cull.merged;
                }
                stats_.chunk_cull.max_pockets = std::max(
                    stats_.chunk_cull.max_pockets, static_cast<uint32>(cell.pockets.size())
                );
            }
        }

        if (const auto slot = slot_of(ent)) {
            ++stats_.chunk_cull.chunks;
            visibility_flags_[slot->first][slot->second] = 0U;
        }
    });

    if (stats_.chunk_cull.chunks == 0) {
        for (std::size_t i = 0; i < buffers_.size(); ++i) {
            buffers_[i]->write_visibility(visibility_flags_[i]);
        }
        return;
    }

    const vec3i camera_voxel{
        static_cast<int32>(std::floor(camera_pos.x)),
        static_cast<int32>(std::floor(camera_pos.y)),
        static_cast<int32>(std::floor(camera_pos.z)),
    };
    const vec3i camera_chunk = grid->world_to_chunk_coord(camera_voxel);

    lo.y = std::min(lo.y, camera_chunk.y);
    hi.y = std::max(hi.y + 1, camera_chunk.y);

    constexpr int32 per_side    = vw::content::chunk_links::cells_per_side;
    constexpr int32 cell_voxels = vw::content::chunk_links::cell_size * 1;

    const auto to_chunk = [](int32 cell) -> int32 {
        return cell >= 0 ? cell / per_side : (cell - per_side + 1) / per_side;
    };
    const auto to_sub = [&to_chunk](int32 cell) -> int32 {
        return cell - (to_chunk(cell) * per_side);
    };

    const vec3i cell_lo{lo.x * per_side, lo.y * per_side, lo.z * per_side};
    const vec3i cell_hi{
        ((hi.x + 1) * per_side) - 1, ((hi.y + 1) * per_side) - 1, ((hi.z + 1) * per_side) - 1
    };

    const int32 scaled_cell = cell_voxels * grid->world_units_per_voxel();
    const auto cell_of      = [scaled_cell](int32 world) -> int32 {
        return world >= 0 ? world / scaled_cell : (world - scaled_cell + 1) / scaled_cell;
    };
    const vec3i origin{cell_of(camera_voxel.x), cell_of(camera_voxel.y), cell_of(camera_voxel.z)};

    const bool origin_in_frame = origin.x >= cell_lo.x && origin.y >= cell_lo.y &&
        origin.z >= cell_lo.z && origin.x <= cell_hi.x && origin.y <= cell_hi.y &&
        origin.z <= cell_hi.z;
    if (!origin_in_frame) {
        stats_.chunk_cull.visible = stats_.chunk_cull.chunks;
        for (std::size_t i = 0; i < buffers_.size(); ++i) {
            std::ranges::fill(visibility_flags_[i], 1U);
            buffers_[i]->write_visibility(visibility_flags_[i]);
        }
        return;
    }

    ecs::walk_visible_chunks(
        chunk_walk_scratch_,
        origin,
        cell_lo,
        cell_hi,
        [&](vec3i cell) -> vw::ecs::cell_lookup {
            static const vw::content::cell_links sealed{};

            auto* c = grid->get_chunk(vec3i{to_chunk(cell.x), to_chunk(cell.y), to_chunk(cell.z)});
            if (c == nullptr) {
                const vec3i chunk{to_chunk(cell.x), to_chunk(cell.y), to_chunk(cell.z)};
                if (grid->chunk_kind(chunk) == ecs::world_chunk_kind::stone) {
                    return &sealed;
                }
                return vw::ecs::cell_lookup::nothing_placed();
            }
            if (c->is_solid()) {
                return &sealed;
            }
            const auto it = chunk_links_.find(c->get_entity());
            if (it == chunk_links_.end()) {
                return vw::ecs::cell_lookup::placed_without_links();
            }
            return &it->second.cells[vw::content::chunk_links::cell_index(
                to_sub(cell.x), to_sub(cell.y), to_sub(cell.z)
            )];
        },
        [&, world_top = cell_hi.y](vec3i cell) -> bool {
            const vec3i chunk{to_chunk(cell.x), to_chunk(cell.y), to_chunk(cell.z)};
            switch (grid->chunk_kind(chunk)) {
                case ecs::world_chunk_kind::air:
                    return true;
                case ecs::world_chunk_kind::stone:
                case ecs::world_chunk_kind::data:
                    return false;
                case ecs::world_chunk_kind::unknown:
                    break;
            }
            return cell.y >= world_top;
        },
        [&](const vw::content::chunk_pocket& pocket) -> bool {
            const int32 voxels = grid->world_units_per_voxel();
            const auto local   = [&](int32 world, int32 cell) -> int32 {
                return (world / voxels) - (cell * vw::content::chunk_links::cell_size);
            };
            return pocket.holds(
                local(camera_voxel.x, origin.x),
                local(camera_voxel.y, origin.y),
                local(camera_voxel.z, origin.z),
                vw::content::chunk_links::cell_size / vw::content::chunk_pocket::volume_span
            );
        },
        [&](vec3i cell) {
            ++stats_.chunk_cull.visited;

            auto* c = grid->get_chunk(vec3i{to_chunk(cell.x), to_chunk(cell.y), to_chunk(cell.z)});
            if (c == nullptr) {
                ++stats_.chunk_cull.visited_empty;
                return;
            }
            if (const auto slot = slot_of(c->get_entity())) {
                if (visibility_flags_[slot->first][slot->second] == 0U) {
                    ++stats_.chunk_cull.visible;
                    visibility_flags_[slot->first][slot->second] = 1U;
                }
            }
        }
    );

    for (std::size_t i = 0; i < buffers_.size(); ++i) {
        buffers_[i]->write_visibility(visibility_flags_[i]);
    }
}

auto combined_buffer_pool::update_transforms_(
    world_type& world
) -> void {
    entities_to_process_.assign(
        transform_pending_entities_.begin(), transform_pending_entities_.end()
    );

    merge_buffer_.clear();
    merge_buffer_.reserve(entities_to_process_.size());

    for (std::size_t i = 0; i < entities_to_process_.size(); ++i) {
        entity ent = entities_to_process_[i];

        const auto* shown  = world.try_get<model_component>(ent);
        const auto* bounds = world.try_get<model_bounds_component>(ent);
        const bool visible = shown != nullptr && bounds != nullptr && bounds->valid;
        set_hidden_(ent, !visible);

        auto* stored_info = entity_buffer_infos_.get(ent);
        if (stored_info == nullptr) {
            continue;
        }

        if (!visible) {
            continue;
        }

        if (staging_.available() < sizeof(mat4f) * 3) {
            merge_buffer_.insert(
                merge_buffer_.end(),
                entities_to_process_.begin() + static_cast<std::ptrdiff_t>(i),
                entities_to_process_.end()
            );
            break;
        }

        auto& info = *stored_info;
        if (std::binary_search(separating_.begin(), separating_.end(), ent)) {
            info.separate_cells = true;
        }
        const vw::spatial::aabb tr_bounds = shown_bounds(world, ent);
        buffers_[info.buffer_index]->write_transform(
            key_of(ent),
            model_matrix(shown_matrix_of(world, ent), *shown),
            tr_bounds,
            instance_shading{
                .corners        = info.corners,
                .flash          = flash_of(world, ent),
                .separate_cells = info.separate_cells
            }
        );
        info.bounds = tr_bounds;
    }

    std::sort(merge_buffer_.begin(), merge_buffer_.end());
    transform_pending_entities_.swap(merge_buffer_);
    stats_.transform_pending = static_cast<uint32>(transform_pending_entities_.size());
    cell_meshes_.swap(previous_cell_meshes_);
    for (const auto ent : mesh_pending_entities_) {
        const auto* info = entity_buffer_infos_.get(ent);
        if (info && info->simulated) {
            cell_meshes_.push_back({ent, info->simulated, info->separate_cells});
        } else if (!info) {
            if (auto initial =
                    pending_cell_mesh::before_upload(world, ent, previous_cell_meshes_)) {
                cell_meshes_.push_back(std::move(*initial));
            }
        }
    }
    previous_cell_meshes_.clear();
}

auto combined_buffer_pool::rewrite_swapped_(
    world_type& world, std::size_t buffer_index, entity swapped
) -> void {
    const auto* model   = world.try_get<model_component>(swapped);
    const auto* bounded = world.try_get<model_bounds_component>(swapped);
    if (model == nullptr || !model->has_model() || bounded == nullptr || !bounded->valid ||
        !world.has<transform_component>(swapped)) {
        return;
    }

    const vw::spatial::aabb bounds = shown_bounds(world, swapped);

    instance_shading shading{.flash = flash_of(world, swapped)};
    if (const auto* info = entity_buffer_infos_.get(swapped)) {
        shading.corners        = info->corners;
        shading.separate_cells = info->separate_cells;
    }

    buffers_[buffer_index]->write_transform(
        key_of(swapped), model_matrix(shown_matrix_of(world, swapped), *model), bounds, shading
    );
}

auto combined_buffer_pool::collect_model_volumes(
    const world_type& world, std::vector<model_volume_instance>& out
) const -> void {
    out.clear();
    const auto& holders = entity_buffer_infos_.entities();
    const auto* infos   = entity_buffer_infos_.data();
    for (std::size_t i = 0; i < holders.size(); ++i) {
        const entity_buffer_info& info = infos[i];
        if (!info.corners.has_volume()) {
            continue;
        }
        const entity ent   = holders[i];
        const auto* shown  = world.try_get<model_component>(ent);
        const auto* bounds = world.try_get<model_bounds_component>(ent);
        if (shown == nullptr || bounds == nullptr || !bounds->valid) {
            continue;
        }
        out.push_back(
            model_volume_instance{
                .transform = model_matrix(shown_matrix_of(world, ent), *shown),
                .corners   = info.corners,
                .tag       = ent.index + 1,
            }
        );
    }
}

auto combined_buffer_pool::get_stats() const -> const combined_buffer_pool_stats& {
    stats_.quad_load_min     = 0.0f;
    stats_.quad_load_max     = 0.0f;
    stats_.quad_load_avg     = 0.0f;
    stats_.mesh_capacity     = 0;
    stats_.mesh_count        = 0;
    stats_.instance_capacity = 0;
    stats_.instance_count    = 0;
    stats_.buffers.clear();

    if (buffers_.empty()) {
        return stats_;
    }

    float32 load_avg_sum = 0.0f;

    for (const auto& buffer : buffers_) {
        const auto& buffer_stats = buffer->get_stats();

        stats_.buffers.push_back(buffer_stats);

        if (buffer_stats.quad_load_min < stats_.quad_load_min || stats_.quad_load_min == 0.0f) {
            stats_.quad_load_min = buffer_stats.quad_load_min;
        }
        if (buffer_stats.quad_load_max > stats_.quad_load_max) {
            stats_.quad_load_max = buffer_stats.quad_load_max;
        }

        load_avg_sum += buffer_stats.quad_load_avg;

        stats_.mesh_capacity += buffer_stats.mesh_capacity;
        stats_.mesh_count += buffer_stats.mesh_count;
        stats_.instance_capacity += buffer_stats.instance_capacity;
        stats_.instance_count += buffer_stats.instance_count;
    }

    stats_.quad_load_avg = load_avg_sum / buffers_.size();

    return stats_;
}

}  // namespace vw::gfx
