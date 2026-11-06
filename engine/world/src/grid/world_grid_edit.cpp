module vw.world;

import std;
import vw.core;
import vw.asset;

namespace vw::ecs {

namespace {

constexpr uint32 no_edit    = std::numeric_limits<uint32>::max();
constexpr int32 chunk_shift = 6;
constexpr int32 chunk_mask  = chunk::size - 1;

auto fresh_occupancy_serial() -> uint64 {
    static std::atomic<uint64> grids_made{1};
    return grids_made.fetch_add(1) << 32;
}

auto chunk_of(
    vec3i cell
) -> vec3i {
    return {cell.x >> chunk_shift, cell.y >> chunk_shift, cell.z >> chunk_shift};
}

auto local_of(
    vec3i cell
) -> vec3i {
    return {cell.x & chunk_mask, cell.y & chunk_mask, cell.z & chunk_mask};
}

auto cell_key(
    uint32 edit, vec3i local
) -> uint64 {
    return (uint64{edit} << 32) | static_cast<uint32>(local.x + (local.z << 6) + (local.y << 12));
}

auto local_from_key(
    uint64 key
) -> vec3i {
    return {
        static_cast<int32>(key & 63U),
        static_cast<int32>((key >> 12) & 63U),
        static_cast<int32>((key >> 6) & 63U)
    };
}

auto cell_from_world(
    vec3i position, int32 units
) -> vec3i {
    const auto axis = [units](int32 value) {
        return value / units - (value < 0 && value % units != 0 ? 1 : 0);
    };
    return {axis(position.x), axis(position.y), axis(position.z)};
}

auto valid_region(
    vec3i low, vec3i high
) -> bool {
    if (low.x > high.x || low.y > high.y || low.z > high.z) {
        return false;
    }
    uint64 volume = 1;
    for (const auto width :
         {int64{high.x} - low.x + 1, int64{high.y} - low.y + 1, int64{high.z} - low.z + 1}) {
        if (static_cast<uint64>(width) > std::numeric_limits<uint32>::max() / volume) {
            return false;
        }
        volume *= static_cast<uint64>(width);
    }
    return true;
}

auto model_failure(
    asset::model_error error
) -> world_edit_error {
    return error == asset::model_error::busy_writer ?
        world_edit_error::busy :
        world_edit_error::model_failure;
}

}  // namespace

struct world_edit_storage {
    struct chunk_edit {
        vec3i coord;
        chunk* target = nullptr;
        asset::model_ref reference;
        asset::model_identity identity;
        asset::content_read_view before;
        asset::model_builder builder;
        asset::dynamic_model_owner owner;
        std::unique_ptr<chunk> prepared;
        bool materialized = false;
        bool geometry     = false;
        bool state        = false;
        uint8 boundaries  = 0;
    };

    struct cell_edit {
        vec3i cell;
        bool filled = false;
    };

    struct cover_edit {
        vec3i cell;
        uint8 before        = 0;
        uint8 value         = 0;
        bool explicit_value = false;
        bool support_later  = false;
    };

    struct cover_change {
        vec3i chunk;
        uint32 key;
        uint8 value;
    };

    struct cover_batch {
        vec3i coord;
        uint32 first = 0;
        uint32 count = 0;
        std::vector<cover_entry> entries;
    };

    explicit world_edit_storage(
        world_grid& grid
    )
        : grid_(&grid), context_(grid) {}

    auto reset() -> void {
        for (const auto& edit : chunks_) {
            indices_.erase(edit.coord);
        }
        for (const auto& edit : cover_edits_) {
            cover_indices_.erase(edit.cell);
        }
        sessions_.clear();
        committing_.clear();
        chunks_.clear();
        dirty_.clear();
        actual_.clear();
        geometry_.clear();
        carved_.clear();
        cover_edits_.clear();
        cover_changes_.clear();
        cover_look_dirty_.clear();
        for (uint32 index = 0; index < cover_batch_count_; ++index) {
            cover_batches_[index].entries.clear();
        }
        cover_batch_count_ = 0;
        cover_merge_.clear();
        cover_revision_.reset();
        error_.reset();
        cell_event_.reset();
        cached_ = no_edit;
        handle_ = nullptr;
        busy_   = false;
    }

    auto ready() -> std::expected<void, world_edit_error> {
        if (error_) {
            return std::unexpected(*error_);
        }
        if (grid_->topology_revision() != topology_ || grid_->occupancy_serial() != occupancy_) {
            return fail(world_edit_error::stale);
        }
        if (cover_revision_ && grid_->placements_.cover_revision() != *cover_revision_) {
            return fail(world_edit_error::stale);
        }
        return {};
    }

    auto fail(
        world_edit_error error
    ) -> std::expected<void, world_edit_error> {
        if (!error_) {
            error_ = error;
        }
        return std::unexpected(*error_);
    }

    auto index_of(
        vec3i coord
    ) -> uint32 {
        if (cached_ != no_edit && chunks_[cached_].coord == coord) {
            return cached_;
        }
        if (const auto* found = indices_.find(coord)) {
            cached_ = *found;
            return cached_;
        }
        return no_edit;
    }

    auto source(
        vec3i coord
    ) -> asset::content_read_view {
        const uint32 index = index_of(coord);
        if (index == no_edit) {
            return context_.read(coord).voxels;
        }
        return chunks_[index].builder.valid() ?
            chunks_[index].builder.read() :
            sessions_[index].read();
    }

    auto ensure(
        vec3i coord
    ) -> std::expected<uint32, world_edit_error> {
        if (const auto existing = index_of(coord); existing != no_edit) {
            return existing;
        }
        auto* target = grid_->get_chunk(coord);
        auto& models = grid_->world_->system<model_system>();
        if (target == nullptr) {
            auto builder =
                models.store().create_builder({chunk::size, chunk::size, chunk::size}, 1);
            if (!builder) {
                static_cast<void>(fail(model_failure(builder.error())));
                return std::unexpected(*error_);
            }
            const auto index = static_cast<uint32>(chunks_.size());
            chunks_.push_back({.coord = coord, .builder = std::move(*builder)});
            sessions_.emplace_back();
            *indices_.try_emplace(coord).first = index;
            cached_                            = index;
            return index;
        }
        auto session = models.begin_transaction_edit(target->get_entity());
        if (!session) {
            static_cast<void>(fail(model_failure(session.error())));
            return std::unexpected(*error_);
        }
        const auto index     = static_cast<uint32>(chunks_.size());
        const auto& resource = target->get_model();
        chunks_.push_back(
            {.coord     = coord,
             .target    = target,
             .reference = resource.reference(),
             .identity  = resource.identity(),
             .before    = resource.read()}
        );
        sessions_.push_back(std::move(*session));
        *indices_.try_emplace(coord).first = index;
        cached_                            = index;
        return index;
    }

    auto check(
        vec3i coord, bool needs_terrain
    ) -> std::expected<bool, world_edit_error> {
        if (skip_absent_) {
            return context_.find_chunk(coord) != nullptr;
        }
        if (!context_.has_column({coord.x, coord.z})) {
            static_cast<void>(fail(world_edit_error::unknown_column));
            return std::unexpected(*error_);
        }
        if (context_.find_chunk(coord) == nullptr) {
            return needs_terrain || index_of(coord) != no_edit;
        }
        return true;
    }

    auto occupied(
        vec3i cell
    ) const -> bool {
        const entity owner = grid_->fixture_at(cell);
        return owner.is_valid() && !std::ranges::contains(carved_, owner);
    }

    auto matter_at(
        vec3i cell, bool original = false
    ) -> matter {
        const vec3i coord = chunk_of(cell);
        const auto index  = index_of(coord);
        const auto view   = original && index != no_edit ? chunks_[index].before : source(coord);
        return view.valid() ? view.get_matter(local_of(cell)) : matter{};
    }

    auto read_matter(
        vec3i cell
    ) -> std::expected<matter, world_edit_error> {
        if (const auto status = ready(); !status) {
            return std::unexpected(status.error());
        }
        if (!context_.has_column({cell.x >> 6, cell.z >> 6})) {
            static_cast<void>(fail(world_edit_error::unknown_column));
            return std::unexpected(*error_);
        }
        return matter_at(cell);
    }

    auto cover_edit_at(
        vec3i cell
    ) -> cover_edit& {
        if (const auto* index = cover_indices_.find(cell)) {
            return cover_edits_[*index];
        }
        const uint8 before = grid_->cover_at(cell);
        const auto index   = static_cast<uint32>(cover_edits_.size());
        cover_edits_.push_back({.cell = cell, .before = before, .value = before});
        *cover_indices_.try_emplace(cell).first = index;
        return cover_edits_.back();
    }

    auto cover_value(
        const cover_edit& edit
    ) -> uint8 {
        if (edit.value == 0 || edit.cell.y == std::numeric_limits<int32>::min()) {
            return 0;
        }
        const vec3i support = edit.cell - vec3i{0, 1, 0};
        if (!matter_at(edit.cell).is_empty() || matter_at(support).is_empty() ||
            occupied(edit.cell)) {
            return 0;
        }
        const bool support_changed = matter_at(support) != matter_at(support, true);
        if (support_changed && (!edit.explicit_value || edit.support_later)) {
            return 0;
        }
        return edit.value;
    }

    auto cover_at(
        vec3i cell
    ) -> std::expected<uint8, world_edit_error> {
        if (const auto status = read_matter(cell); !status) {
            return std::unexpected(status.error());
        }
        if (!cover_revision_) {
            cover_revision_ = grid_->placements_.cover_revision();
        }
        if (const auto* index = cover_indices_.find(cell)) {
            return cover_value(cover_edits_[*index]);
        }
        return cover_value({.cell = cell, .value = grid_->cover_at(cell)});
    }

    auto set_cover(
        vec3i cell, uint8 form
    ) -> std::expected<void, world_edit_error> {
        if (const auto status = ready(); !status) {
            return status;
        }
        if (form > cover_form_count) {
            return fail(world_edit_error::invalid_cover);
        }
        const auto terrain = read_matter(cell);
        if (!terrain) {
            return std::unexpected(terrain.error());
        }
        if (form != 0) {
            if (!terrain->is_empty() || occupied(cell)) {
                return fail(world_edit_error::occupied);
            }
            if (cell.y == std::numeric_limits<int32>::min() ||
                matter_at(cell - vec3i{0, 1, 0}).is_empty()) {
                return fail(world_edit_error::no_support);
            }
        }
        if (!cover_revision_) {
            cover_revision_ = grid_->placements_.cover_revision();
        }
        auto& edit          = cover_edit_at(cell);
        edit.value          = form;
        edit.explicit_value = true;
        edit.support_later  = false;
        return {};
    }

    auto note_cover_terrain(
        vec3i cell
    ) -> void {
        if (cover_edits_.empty()) {
            return;
        }
        if (cell.y < std::numeric_limits<int32>::max()) {
            if (const auto* index = cover_indices_.find(cell + vec3i{0, 1, 0})) {
                cover_edits_[*index].support_later = true;
            }
        }
    }

    auto set(
        vec3i cell, matter value
    ) -> std::expected<void, world_edit_error> {
        if (const auto status = ready(); !status) {
            return status;
        }
        if (value.is_empty()) {
            value = {};
        }
        const vec3i coord  = chunk_of(cell);
        const auto present = check(coord, !value.is_empty());
        if (!present) {
            return std::unexpected(present.error());
        }
        if (!value.is_empty() && occupied(cell)) {
            return fail(world_edit_error::occupied);
        }
        if (!*present) {
            return {};
        }
        const vec3i local = local_of(cell);
        const auto before = source(coord);
        if ((before.valid() ? before.get_matter(local) : matter{}) == value) {
            return {};
        }
        const auto index = ensure(coord);
        if (!index) {
            return std::unexpected(index.error());
        }
        if (const auto edited = write_voxel(*index, local, value); !edited) {
            return fail(model_failure(edited.error()));
        }
        dirty_.push_back(cell_key(*index, local));
        note_cover_terrain(cell);
        return {};
    }

    auto set_state(
        vec3i cell, voxel_state state
    ) -> std::expected<void, world_edit_error> {
        if (const auto status = ready(); !status) {
            return status;
        }
        const vec3i coord  = chunk_of(cell);
        const auto present = check(coord, state != voxel_state{});
        if (!present) {
            return std::unexpected(present.error());
        }
        if (!*present) {
            return {};
        }
        const vec3i local = local_of(cell);
        const auto before = source(coord);
        if (!before.valid() || before.is_empty(local) || before.get_state(local) == state) {
            return {};
        }
        const auto index = ensure(coord);
        if (!index) {
            return std::unexpected(index.error());
        }
        if (const auto edited =
                (chunks_[*index].builder.valid() ?
                     chunks_[*index].builder.set_state(local, state) :
                     sessions_[*index].set_state(local, state));
            !edited) {
            return fail(model_failure(edited.error()));
        }
        dirty_.push_back(cell_key(*index, local));
        return {};
    }

    auto fill(
        vec3i low, vec3i high, matter value, bool only_empty
    ) -> std::expected<uint32, world_edit_error> {
        if (const auto status = ready(); !status) {
            return std::unexpected(status.error());
        }
        if (value.is_empty()) {
            value = {};
        }
        if (!valid_region(low, high)) {
            static_cast<void>(fail(world_edit_error::invalid_region));
            return std::unexpected(*error_);
        }
        const vec3i first = chunk_of(low);
        const vec3i last  = chunk_of(high);
        uint32 written    = 0;
        for (int64 cy = first.y; cy <= last.y; ++cy) {
            for (int64 cz = first.z; cz <= last.z; ++cz) {
                for (int64 cx = first.x; cx <= last.x; ++cx) {
                    const vec3i coord{
                        static_cast<int32>(cx), static_cast<int32>(cy), static_cast<int32>(cz)
                    };
                    const auto present = check(coord, !value.is_empty());
                    if (!present) {
                        return std::unexpected(present.error());
                    }
                    if (!*present) {
                        continue;
                    }
                    const vec3i base = coord * chunk::size;
                    const vec3i from{
                        static_cast<int32>(std::max(int64{low.x} - base.x, int64{0})),
                        static_cast<int32>(std::max(int64{low.y} - base.y, int64{0})),
                        static_cast<int32>(std::max(int64{low.z} - base.z, int64{0}))
                    };
                    const vec3i to{
                        static_cast<int32>(std::min(int64{high.x} - base.x, int64{chunk_mask})),
                        static_cast<int32>(std::min(int64{high.y} - base.y, int64{chunk_mask})),
                        static_cast<int32>(std::min(int64{high.z} - base.z, int64{chunk_mask}))
                    };
                    auto view    = source(coord);
                    uint32 index = index_of(coord);
                    for (int32 y = from.y; y <= to.y; ++y) {
                        for (int32 z = from.z; z <= to.z; ++z) {
                            for (int32 x = from.x; x <= to.x; ++x) {
                                const vec3i local{x, y, z};
                                const matter before =
                                    view.valid() ? view.get_matter(local) : matter{};
                                const vec3i cell   = base + local;
                                const bool fixture = !value.is_empty() && occupied(cell);
                                if (fixture && !only_empty) {
                                    static_cast<void>(fail(world_edit_error::occupied));
                                    return std::unexpected(*error_);
                                }
                                if (before == value ||
                                    (only_empty && (!before.is_empty() || fixture))) {
                                    continue;
                                }
                                if (index == no_edit) {
                                    const auto acquired = ensure(coord);
                                    if (!acquired) {
                                        return std::unexpected(acquired.error());
                                    }
                                    index = *acquired;
                                    view  = source(coord);
                                }
                                if (const auto edited = write_voxel(index, local, value); !edited) {
                                    static_cast<void>(fail(model_failure(edited.error())));
                                    return std::unexpected(*error_);
                                }
                                dirty_.push_back(cell_key(index, local));
                                note_cover_terrain(cell);
                                ++written;
                            }
                        }
                    }
                }
            }
        }
        return written;
    }

    auto write_voxel(
        uint32 index, vec3i local, matter value
    ) -> std::expected<void, asset::model_error> {
        return chunks_[index].builder.valid() ?
            chunks_[index].builder.set_voxel(local, value) :
            sessions_[index].set_voxel(local, value);
    }

    auto prepare_cover() -> uint32 {
        const auto include = [&](vec3i cell) {
            if (grid_->cover_at(cell) != 0 ||
                (!cover_edits_.empty() && cover_indices_.contains(cell))) {
                static_cast<void>(cover_edit_at(cell));
            }
        };
        for (const auto& change : actual_) {
            if (change.filled) {
                include(change.cell);
            }
            if (change.cell.y < std::numeric_limits<int32>::max()) {
                include(change.cell + vec3i{0, 1, 0});
            }
        }
        const auto key_of = [](vec3i support) -> uint32 {
            return (static_cast<uint32>(support.x & 63) << 8) |
                (static_cast<uint32>(support.y & 63) << 16) |
                (static_cast<uint32>(support.z & 63) << 24);
        };
        for (const auto& edit : cover_edits_) {
            const uint8 value = cover_value(edit);
            if (value != edit.before) {
                const vec3i support = edit.cell - vec3i{0, 1, 0};
                cover_changes_.push_back(
                    {.chunk = chunk_of(support), .key = key_of(support), .value = value}
                );
            } else if (value != 0) {
                const vec3i support = edit.cell - vec3i{0, 1, 0};
                if (matter_at(support) != matter_at(support, true)) {
                    cover_look_dirty_.push_back(chunk_of(support));
                }
            }
        }
        std::ranges::sort(cover_look_dirty_, [](vec3i a, vec3i b) {
            return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z);
        });
        const auto duplicate_looks = std::ranges::unique(cover_look_dirty_);
        cover_look_dirty_.erase(duplicate_looks.begin(), duplicate_looks.end());
        std::ranges::sort(cover_changes_, [](const cover_change& a, const cover_change& b) {
            return std::tie(a.chunk.x, a.chunk.y, a.chunk.z, a.key) <
                std::tie(b.chunk.x, b.chunk.y, b.chunk.z, b.key);
        });
        std::size_t first = 0;
        while (first < cover_changes_.size()) {
            const vec3i coord = cover_changes_[first].chunk;
            std::size_t last  = first + 1;
            while (last < cover_changes_.size() && cover_changes_[last].chunk == coord) {
                ++last;
            }
            if (cover_batch_count_ == cover_batches_.size()) {
                cover_batches_.emplace_back();
            }
            auto& batch = cover_batches_[cover_batch_count_++];
            batch.coord = coord;
            batch.first = static_cast<uint32>(first);
            batch.count = static_cast<uint32>(last - first);
            if (batch.count == 1) {
                first = last;
                continue;
            }
            cover_merge_.clear();
            const auto current = grid_->read_cover(coord);
            cover_merge_.reserve(current.size());
            current.for_each([&](const cover_entry& entry) { cover_merge_.push_back(entry); });
            batch.entries.reserve(current.size() + last - first);
            std::size_t old = 0;
            for (std::size_t index = first; index < last; ++index) {
                const auto& change = cover_changes_[index];
                while (old < cover_merge_.size() &&
                       key_of(cover_merge_[old].support) < change.key) {
                    batch.entries.push_back(cover_merge_[old++]);
                }
                if (old < cover_merge_.size() && key_of(cover_merge_[old].support) == change.key) {
                    ++old;
                }
                if (change.value != 0) {
                    batch.entries.push_back(
                        {.support =
                             {static_cast<int32>((change.key >> 8) & 255U),
                              static_cast<int32>((change.key >> 16) & 255U),
                              static_cast<int32>((change.key >> 24) & 255U)},
                         .form = change.value}
                    );
                }
            }
            batch.entries.insert(
                batch.entries.end(), cover_merge_.begin() + old, cover_merge_.end()
            );
            first = last;
        }
        return static_cast<uint32>(cover_changes_.size());
    }

    auto publish_cover() -> void {
        for (uint32 index = 0; index < cover_batch_count_; ++index) {
            const auto& batch = cover_batches_[index];
            if (batch.count == 1) {
                const auto& change  = cover_changes_[batch.first];
                const vec3i support = batch.coord * chunk::size +
                    vec3i{
                        static_cast<int32>((change.key >> 8) & 255U),
                        static_cast<int32>((change.key >> 16) & 255U),
                        static_cast<int32>((change.key >> 24) & 255U)
                    };
                if (!grid_->placements_.set_cover(support + vec3i{0, 1, 0}, change.value)) {
                    std::terminate();
                }
                continue;
            }
            if (!grid_->placements_.replace_cover(batch.coord, batch.entries)) {
                std::terminate();
            }
        }
        for (const vec3i coord : cover_look_dirty_) {
            grid_->placements_.touch_cover_look(coord);
        }
    }

    auto prepare() -> std::expected<world_edit_result, world_edit_error> {
        if (const auto status = ready(); !status) {
            return std::unexpected(status.error());
        }
        for (uint32 index = 0; index < chunks_.size(); ++index) {
            const auto& edit   = chunks_[index];
            const auto* target = grid_->find_chunk(edit.coord);
            if (edit.target == nullptr) {
                if (target != nullptr || !edit.builder.valid()) {
                    static_cast<void>(fail(world_edit_error::stale));
                    return std::unexpected(*error_);
                }
                continue;
            }
            if (target != edit.target || !target->get_model().valid() ||
                target->get_model().reference() != edit.reference ||
                target->get_model().identity() != edit.identity ||
                !sessions_[index].read().valid()) {
                static_cast<void>(fail(world_edit_error::stale));
                return std::unexpected(*error_);
            }
        }
        std::ranges::sort(dirty_);
        const auto unique = std::ranges::unique(dirty_);
        dirty_.erase(unique.begin(), unique.end());
        world_edit_result result;
        for (const uint64 key : dirty_) {
            const auto index   = static_cast<uint32>(key >> 32);
            auto& edit         = chunks_[index];
            const vec3i local  = local_from_key(key);
            const auto after   = source(edit.coord);
            const matter value = after.get_matter(local);
            const bool geometry =
                (edit.before.valid() ? edit.before.get_matter(local) : matter{}) != value;
            const bool state =
                (edit.before.valid() ? edit.before.get_state(local) : voxel_state{}) !=
                after.get_state(local);
            if (!geometry && !state) {
                continue;
            }
            if (geometry) {
                actual_.push_back(
                    {.cell = edit.coord * chunk::size + local, .filled = !value.is_empty()}
                );
            }
            edit.geometry |= geometry;
            edit.state |= state;
            if (geometry) {
                for (const spatial::cube::face face : spatial::cube::faces) {
                    const auto axis = spatial::cube::axis_index(spatial::cube::normal_axis(face));
                    if (local[axis] == spatial::cube::boundary_coordinate(face, chunk::size)) {
                        edit.boundaries |= spatial::cube::face_mask(face);
                    }
                }
            }
            result.voxels += geometry ? 1U : 0U;
            result.states += state ? 1U : 0U;
        }
        result.cover_cells = prepare_cover();
        for (uint32 index = 0; index < chunks_.size(); ++index) {
            auto& edit = chunks_[index];
            if (edit.geometry || edit.state) {
                if (edit.target != nullptr) {
                    committing_.push_back(std::move(sessions_[index]));
                } else {
                    auto& models = grid_->world_->system<model_system>();
                    static_cast<void>(edit.builder.compact_pages());
                    auto owner = models.store().create_dynamic(std::move(edit.builder));
                    if (!owner) {
                        static_cast<void>(fail(model_failure(owner.error())));
                        return std::unexpected(*error_);
                    }
                    edit.owner    = std::move(*owner);
                    auto resource = asset::resource_from(models.store(), edit.owner.reference());
                    if (!resource) {
                        static_cast<void>(fail(model_failure(resource.error())));
                        return std::unexpected(*error_);
                    }
                    auto volume   = std::make_shared<asset::chunk_volume>(std::move(*resource));
                    edit.prepared = std::unique_ptr<chunk>(new chunk(
                        *grid_->world_,
                        edit.coord,
                        std::move(volume),
                        grid_->world_units_per_voxel_,
                        nullptr
                    ));
                }
                ++result.chunks;
            } else {
                sessions_[index].abort();
            }
            if (edit.geometry) {
                geometry_.push_back(edit.coord);
            }
        }
        grid_->occupancy_log_.reserve(grid_->occupancy_log_.size() + geometry_.size());
        return result;
    }

    auto publish_new_chunks() -> void {
        auto& w           = *grid_->world_;
        auto& models      = w.system<model_system>();
        bool materialized = false;
        for (auto& edit : chunks_) {
            if (!edit.prepared) {
                continue;
            }
            edit.prepared->ent_                           = w.create().get_entity();
            edit.target                                   = edit.prepared.get();
            edit.materialized                             = true;
            materialized                                  = true;
            *grid_->chunks_.try_emplace(edit.coord).first = std::move(edit.prepared);
            auto* levels        = grid_->column_chunks_.find({edit.coord.x, edit.coord.z});
            const auto position = std::ranges::lower_bound(*levels, edit.coord.y);
            if (position == levels->end() || *position != edit.coord.y) {
                levels->insert(position, edit.coord.y);
            }
        }
        if (materialized) {
            ++grid_->topology_revision_;
        }
        for (const auto& edit : chunks_) {
            if (!edit.materialized) {
                continue;
            }
            const entity ent = edit.target->get_entity();
            transform_component transform;
            const auto units = static_cast<float32>(grid_->world_units_per_voxel_);
            transform.set_position(
                {static_cast<float32>(edit.coord.x) * chunk::size * units,
                 static_cast<float32>(edit.coord.y) * chunk::size * units,
                 static_cast<float32>(edit.coord.z) * chunk::size * units}
            );
            transform.set_scale({units, units, units});
            model_component model;
            model.visible = false;
            w.stage_component_(ent, std::move(transform));
            w.stage_component_(ent, std::move(model));
            w.stage_component_(ent, world_grid_component{edit.target->get_volume()});
        }
        for (auto& edit : chunks_) {
            if (edit.materialized &&
                !models.adopt_(
                    edit.target->get_entity(), models.store(), std::move(edit.owner), {}, false
                )) {
                std::terminate();
            }
        }
        for (const auto& edit : chunks_) {
            if (!edit.geometry) {
                continue;
            }
            for (const auto face : spatial::cube::faces) {
                if (!edit.materialized && (edit.boundaries & spatial::cube::face_mask(face)) == 0) {
                    continue;
                }
                auto* neighbor = grid_->get_chunk(edit.coord + spatial::cube::normal_offset(face));
                if (edit.materialized) {
                    auto& volume = *edit.target->get_volume();
                    if (neighbor != nullptr) {
                        volume.set_boundary_slice(face, neighbor->get_model().read());
                    } else if (grid_->has_column(
                                   {edit.coord.x + spatial::cube::normal_offset(face).x,
                                    edit.coord.z + spatial::cube::normal_offset(face).z}
                               )) {
                        volume.set_boundary_air(face);
                    }
                    if (volume.has_boundary_slice(face)) {
                        edit.target->set_known_neighbors(
                            edit.target->known_neighbors() | spatial::cube::face_mask(face)
                        );
                    }
                }
                if (neighbor != nullptr) {
                    const auto opposite = spatial::cube::opposite(face);
                    neighbor->get_volume()->set_boundary_slice(
                        opposite, edit.target->get_model().read()
                    );
                    neighbor->set_known_neighbors(
                        neighbor->known_neighbors() | spatial::cube::face_mask(opposite)
                    );
                }
            }
        }
    }

    auto notify_new_chunks() -> void {
        auto& w = *grid_->world_;
        for (const auto& edit : chunks_) {
            if (edit.materialized) {
                const auto ent = edit.target->get_entity();
                w.notify_component_added_<transform_component>(ent);
                w.notify_component_added_<model_component>(ent);
                w.notify_component_added_<world_grid_component>(ent);
            }
        }
    }

    world_grid* grid_;
    world_read_context context_;
    world_edit_transaction* handle_ = nullptr;
    bool busy_                      = false;
    bool skip_absent_               = false;
    uint64 topology_                = 0;
    uint64 occupancy_               = 0;
    std::optional<world_edit_error> error_;
    std::optional<vec3i> cell_event_;
    uint32 cached_ = no_edit;
    coord_map<vec3i, uint32> indices_;
    std::vector<chunk_edit> chunks_;
    std::vector<asset::model_edit_session> sessions_;
    std::vector<asset::model_edit_session> committing_;
    std::vector<uint64> dirty_;
    std::vector<cell_edit> actual_;
    std::vector<vec3i> geometry_;
    std::vector<entity> carved_;
    std::optional<uint64> cover_revision_;
    coord_map<vec3i, uint32> cover_indices_;
    std::vector<cover_edit> cover_edits_;
    std::vector<cover_change> cover_changes_;
    std::vector<vec3i> cover_look_dirty_;
    std::vector<cover_batch> cover_batches_;
    uint32 cover_batch_count_ = 0;
    std::vector<cover_entry> cover_merge_;
};

world_grid::world_grid(
    world& w, int32 world_units_per_voxel
)
    : world_(&w)
    , world_units_per_voxel_(world_units_per_voxel)
    , occupancy_first_serial_(fresh_occupancy_serial())
    , edit_storage_(std::make_unique<world_edit_storage>(*this)) {}

world_grid::~world_grid() {
    if (edit_storage_->handle_ != nullptr) {
        edit_storage_->handle_->grid_ = nullptr;
    }
    edit_storage_->reset();
    clear_fixtures_();
}

auto world_grid::begin_edit() -> std::expected<world_edit_transaction, world_edit_error> {
    return begin_edit_(false);
}

auto world_grid::begin_edit_(
    bool skip_absent
) -> std::expected<world_edit_transaction, world_edit_error> {
    auto& storage = *edit_storage_;
    if (storage.busy_) {
        return std::unexpected(world_edit_error::busy);
    }
    storage.reset();
    storage.busy_        = true;
    storage.skip_absent_ = skip_absent;
    storage.topology_    = topology_revision();
    storage.occupancy_   = occupancy_serial();
    return world_edit_transaction{*this};
}

world_edit_transaction::world_edit_transaction(
    world_grid& grid
)
    : grid_(&grid) {
    grid_->edit_storage_->handle_ = this;
}

world_edit_transaction::~world_edit_transaction() {
    abort();
}

world_edit_transaction::world_edit_transaction(
    world_edit_transaction&& other
) noexcept
    : grid_(std::exchange(other.grid_, nullptr)) {
    if (grid_ != nullptr) {
        grid_->edit_storage_->handle_ = this;
    }
}

auto world_edit_transaction::operator=(
    world_edit_transaction&& other
) noexcept -> world_edit_transaction& {
    if (this != &other) {
        abort();
        grid_ = std::exchange(other.grid_, nullptr);
        if (grid_ != nullptr) {
            grid_->edit_storage_->handle_ = this;
        }
    }
    return *this;
}

auto world_edit_transaction::set_voxel(
    vec3i cell, matter value
) -> std::expected<void, world_edit_error> {
    return grid_ != nullptr ?
        grid_->edit_storage_->set(cell, value) :
        std::unexpected(world_edit_error::closed);
}

auto world_edit_transaction::set_state(
    vec3i cell, voxel_state state
) -> std::expected<void, world_edit_error> {
    return grid_ != nullptr ?
        grid_->edit_storage_->set_state(cell, state) :
        std::unexpected(world_edit_error::closed);
}

auto world_edit_transaction::fill_voxels(
    vec3i low, vec3i high, matter value, bool only_empty
) -> std::expected<uint32, world_edit_error> {
    return grid_ != nullptr ?
        grid_->edit_storage_->fill(low, high, value, only_empty) :
        std::unexpected(world_edit_error::closed);
}

auto world_edit_transaction::carve(
    vec3i low, vec3i high
) -> std::expected<uint32, world_edit_error> {
    const auto result = fill_voxels(low, high, voxels::air, false);
    if (result && grid_ != nullptr) {
        grid_->collect_carved_fixtures_(low, high, grid_->edit_storage_->carved_);
    }
    return result;
}

auto world_edit_transaction::set_cover(
    vec3i occupied_cell, uint8 form
) -> std::expected<void, world_edit_error> {
    return grid_ != nullptr ?
        grid_->edit_storage_->set_cover(occupied_cell, form) :
        std::unexpected(world_edit_error::closed);
}

auto world_edit_transaction::cover_at(
    vec3i occupied_cell
) -> std::expected<uint8, world_edit_error> {
    return grid_ != nullptr ?
        grid_->edit_storage_->cover_at(occupied_cell) :
        std::unexpected(world_edit_error::closed);
}

auto world_edit_transaction::read_matter(
    vec3i cell
) -> std::expected<matter, world_edit_error> {
    return grid_ != nullptr ?
        grid_->edit_storage_->read_matter(cell) :
        std::unexpected(world_edit_error::closed);
}

auto world_edit_transaction::abort() -> void {
    if (grid_ != nullptr) {
        grid_->edit_storage_->reset();
        grid_ = nullptr;
    }
}

auto world_edit_transaction::commit() -> std::expected<world_edit_result, world_edit_error> {
    if (grid_ == nullptr) {
        return std::unexpected(world_edit_error::closed);
    }
    auto& storage     = *grid_->edit_storage_;
    const auto result = storage.prepare();
    if (!result) {
        const auto error = result.error();
        abort();
        return std::unexpected(error);
    }
    auto& models         = grid_->world_->system<model_system>();
    const auto committed = models.store().commit(storage.committing_);
    if (!committed) {
        const auto error = model_failure(committed.error());
        abort();
        return std::unexpected(error);
    }
    storage.publish_new_chunks();
    for (const auto& edit : storage.chunks_) {
        if (edit.geometry) {
            edit.target->refresh_fill();
        }
    }
    storage.publish_cover();
    std::ranges::sort(storage.carved_, [](entity first, entity second) { return first < second; });
    const auto unique = std::ranges::unique(storage.carved_);
    storage.carved_.erase(unique.begin(), unique.end());
    for (const auto owner : storage.carved_) {
        grid_->break_fixture_(owner);
    }
    grid_->check_support_near_(storage.geometry_);
    for (const auto& edit : storage.chunks_) {
        if (!edit.geometry) {
            continue;
        }
        if (storage.cell_event_) {
            grid_->note_occupancy_change_(
                {.chunk = edit.coord, .voxel = *storage.cell_event_, .whole_chunk = false}
            );
        } else {
            grid_->note_occupancy_change_({.chunk = edit.coord});
        }
    }
    storage.notify_new_chunks();
    for (const auto& edit : storage.chunks_) {
        const bool surface = !edit.materialized ||
            edit.target->get_fill() == asset::model_fill::mixed ||
            (edit.target->get_fill() == asset::model_fill::solid &&
             !edit.target->get_volume()->boundaries_are_solid());
        if ((edit.geometry || edit.state) && surface) {
            grid_->redraw_chunk_(edit.coord);
        }
        if (edit.geometry) {
            for (const spatial::cube::face face : spatial::cube::faces) {
                if (edit.materialized || (edit.boundaries & spatial::cube::face_mask(face)) != 0) {
                    const vec3i neighbor_coord = edit.coord + spatial::cube::normal_offset(face);
                    const auto index           = storage.index_of(neighbor_coord);
                    const auto* neighbor       = grid_->find_chunk(neighbor_coord);
                    const bool newly_closed    = index != no_edit &&
                        storage.chunks_[index].materialized && neighbor != nullptr &&
                        neighbor->get_fill() == asset::model_fill::solid &&
                        neighbor->get_volume()->boundaries_are_solid();
                    if (!newly_closed) {
                        grid_->redraw_chunk_(neighbor_coord);
                    }
                }
            }
        }
    }
    abort();
    return *result;
}

auto world_grid::set_voxel(
    vec3i world_pos, matter value
) -> void {
    auto edit        = begin_edit_(true);
    const vec3i cell = cell_from_world(world_pos, world_units_per_voxel_);
    if (!edit || !edit->set_voxel(cell, value)) {
        return;
    }
    edit_storage_->cell_event_ = cell;
    static_cast<void>(edit->commit());
}

auto world_grid::set_state(
    vec3i world_pos, voxel_state state
) -> void {
    auto edit = begin_edit_(true);
    if (!edit || !edit->set_state(cell_from_world(world_pos, world_units_per_voxel_), state)) {
        return;
    }
    static_cast<void>(edit->commit());
}

auto world_grid::fill_voxels(
    vec3i low, vec3i high, matter value, bool only_empty
) -> uint32 {
    auto edit = begin_edit_(true);
    if (!edit || !edit->fill_voxels(low, high, value, only_empty)) {
        return 0;
    }
    const auto result = edit->commit();
    return result ? result->voxels : 0;
}

auto world_grid::carve(
    vec3i low, vec3i high
) -> uint32 {
    auto edit = begin_edit_(true);
    if (!edit || !edit->carve(low, high)) {
        return 0;
    }
    const auto result = edit->commit();
    return result ? result->voxels : 0;
}

}  // namespace vw::ecs
