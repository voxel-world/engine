module vw.world;

import std;
import vw.core;
import vw.world.content;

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
    ::vw::content::model_error error
) -> world_edit_error {
    return error == ::vw::content::model_error::busy_writer ?
        world_edit_error::busy :
        world_edit_error::model_failure;
}

auto same_pose(
    const transform& a, const transform& b
) -> bool {
    return a.get_position() == b.get_position() && a.get_rotation() == b.get_rotation() &&
        a.get_scale() == b.get_scale();
}

auto same_fixture(
    const fixture_entry& a, const fixture_entry& b
) -> bool {
    return a.cells.low == b.cells.low && a.cells.high == b.cells.high && a.layer == b.layer &&
        a.under_low == b.under_low && a.under_high == b.under_high && a.low == b.low &&
        a.high == b.high && std::ranges::equal(a.boxes, b.boxes, [](const auto& x, const auto& y) {
               return x.center == y.center && x.axes == y.axes && x.half == y.half;
           });
}

auto fixture_failure(
    placement_error error
) -> world_edit_error {
    switch (error) {
        case placement_error::invalid_footprint:
            return world_edit_error::invalid_region;
        case placement_error::unknown_column:
            return world_edit_error::unknown_column;
        case placement_error::terrain_conflict:
        case placement_error::cover_conflict:
            return world_edit_error::occupied;
        case placement_error::no_support:
            return world_edit_error::no_support;
        default:
            return world_edit_error::invalid_fixture;
    }
}

}  // namespace

struct world_edit_storage {
    struct chunk_edit {
        vec3i coord;
        chunk* target = nullptr;
        ::vw::content::model_id id;
        ::vw::content::model_snapshot before;
        ::vw::content::model_view original;
        std::optional<::vw::content::model_draft> draft;
        ::vw::content::model_owner owner;
        std::unique_ptr<chunk> prepared;
        bool materialized                              = false;
        ::vw::content::model_revision previous_surface = 0;
        bool motion_only                               = false;
        bool geometry                                  = false;
        bool state                                     = false;
        uint8 boundaries                               = 0;
        uint32 delta                                   = no_edit;
    };

    struct motion_change {
        uint64 key;
        voxel value;
        voxel_state state;
        bool arrives;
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

    struct fixture_edit {
        entity owner;
        transform source_pose;
        transform pose;
        fixture_entry source_shape;
        fixture_entry before;
        fixture_entry after;
        world_grid* host       = nullptr;
        uint64 lifetime        = 0;
        bool was_present       = false;
        bool present           = false;
        bool source_seated     = false;
        bool source_broken     = false;
        bool source_suppressed = false;
        bool broken            = false;
        bool suppressed        = false;
        bool changed           = false;
        bool pose_changed      = false;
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
        for (const auto& edit : fixture_edits_) {
            if (edit.present) {
                fixture_pending_.erase(edit.after.cells, edit.owner);
            }
            fixture_indices_[edit.owner.index] = no_edit;
        }
        for (const auto owner : carved_) {
            carved_slots_[owner.index] = invalid_entity;
        }
        fixture_edits_.clear();
        fixture_owners_.clear();
        sessions_.clear();
        committing_.clear();
        chunks_.clear();
        dirty_.clear();
        batch_ = {};
        motion_.clear();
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
    ) -> std::optional<::vw::content::model_view> {
        const uint32 index = index_of(coord);
        if (index == no_edit) {
            const auto current = context_.read(coord);
            if (!current.voxels.valid()) {
                if (current.held != nullptr)
                    static_cast<void>(fail(world_edit_error::stale));
                return std::nullopt;
            }
            return current.voxels;
        }
        const auto view =
            chunks_[index].draft ? chunks_[index].draft->read() : sessions_[index].read();
        if (!view.valid()) {
            static_cast<void>(fail(world_edit_error::stale));
            return std::nullopt;
        }
        return view;
    }

    auto ensure(
        vec3i coord
    ) -> std::expected<uint32, world_edit_error> {
        if (const auto existing = index_of(coord); existing != no_edit) {
            return existing;
        }
        if (!::vw::content::inside_world(coord)) {
            static_cast<void>(fail(world_edit_error::outside_world));
            return std::unexpected(*error_);
        }
        auto* target = grid_->get_chunk(coord);
        if (target == nullptr && grid_->chunk_kind(coord) == world_chunk_kind::stone) {
            target = grid_->bare_stone(coord);
            if (target == nullptr) {
                static_cast<void>(fail(world_edit_error::model_failure));
                return std::unexpected(*error_);
            }
            topology_  = grid_->topology_revision();
            occupancy_ = grid_->occupancy_serial();
        }
        auto& models = grid_->world_->system<model_system>();
        if (target == nullptr) {
            auto draft =
                ::vw::content::model_draft::create({chunk::size, chunk::size, chunk::size});
            if (!draft) {
                static_cast<void>(fail(model_failure(draft.error())));
                return std::unexpected(*error_);
            }
            const auto index = static_cast<uint32>(chunks_.size());
            chunks_.push_back({.coord = coord, .draft = std::move(*draft)});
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
        auto snapshot        = resource.snapshot();
        if (!snapshot) {
            static_cast<void>(fail(model_failure(snapshot.error())));
            return std::unexpected(*error_);
        }
        const auto original = snapshot->read();
        chunks_.push_back(
            {.coord    = coord,
             .target   = target,
             .id       = resource.id(),
             .before   = std::move(*snapshot),
             .original = original}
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
            const auto kind = context_.kind_of(coord);
            return kind == world_chunk_kind::data || kind == world_chunk_kind::stone;
        }
        if (!context_.chunk_known(coord)) {
            static_cast<void>(fail(world_edit_error::unknown_column));
            return std::unexpected(*error_);
        }
        if (context_.kind_of(coord) == world_chunk_kind::air) {
            return needs_terrain || index_of(coord) != no_edit;
        }
        return true;
    }

    auto fixture_index(
        entity owner
    ) const -> uint32 {
        if (owner.index >= fixture_indices_.size()) {
            return no_edit;
        }
        const auto index = fixture_indices_[owner.index];
        return index != no_edit && fixture_edits_[index].owner == owner ? index : no_edit;
    }

    auto is_carved(
        entity owner
    ) const -> bool {
        return owner.index < carved_slots_.size() && carved_slots_[owner.index] == owner;
    }

    auto remember_carved(
        entity owner
    ) -> void {
        if (is_carved(owner)) {
            return;
        }
        if (owner.index >= carved_slots_.size()) {
            carved_slots_.resize(static_cast<std::size_t>(owner.index) + 1, invalid_entity);
        }
        carved_slots_[owner.index] = owner;
        carved_.push_back(owner);
    }

    auto fixture_owner(
        vec3i cell
    ) const -> entity {
        if (!fixture_edits_.empty()) {
            if (const entity pending = fixture_pending_.at(cell); pending.is_valid()) {
                return pending;
            }
        }
        const entity owner = grid_->fixture_at(cell);
        return owner.is_valid() && (fixture_index(owner) != no_edit || is_carved(owner)) ?
            invalid_entity :
            owner;
    }

    auto occupied(
        vec3i cell
    ) const -> bool {
        return fixture_owner(cell).is_valid();
    }

    auto fixture_at(
        vec3i cell
    ) -> std::expected<entity, world_edit_error> {
        if (const auto status = read_matter(cell); !status) {
            return std::unexpected(status.error());
        }
        return fixture_owner(cell);
    }

    auto ensure_fixture(
        entity owner
    ) -> std::expected<uint32, world_edit_error> {
        if (const uint32 index = fixture_index(owner); index != no_edit) {
            return index;
        }
        auto& reg             = grid_->world_->registry();
        const auto* fixture   = reg.try_get<fixture_component>(owner);
        const auto* pose      = reg.try_get<transform_component>(owner);
        const auto* hierarchy = reg.try_get<hierarchy_component>(owner);
        if (!reg.alive(owner) || fixture == nullptr || pose == nullptr ||
            (hierarchy != nullptr && hierarchy->has_parent())) {
            static_cast<void>(fail(world_edit_error::invalid_fixture));
            return std::unexpected(*error_);
        }
        auto source_shape = grid_->prepare_fixture_(owner, std::nullopt, *pose);
        if (!source_shape) {
            static_cast<void>(fail(fixture_failure(source_shape.error())));
            return std::unexpected(*error_);
        }
        if (owner.index >= fixture_indices_.size()) {
            fixture_indices_.resize(static_cast<std::size_t>(owner.index) + 1, no_edit);
        }
        if (fixture_indices_[owner.index] != no_edit) {
            static_cast<void>(fail(world_edit_error::stale));
            return std::unexpected(*error_);
        }
        fixture_edit edit{
            .owner             = owner,
            .source_pose       = *pose,
            .pose              = *pose,
            .source_shape      = std::move(*source_shape),
            .host              = grid_->fixture_host_(owner),
            .lifetime          = fixture->lifetime_,
            .source_seated     = fixture->seated_,
            .source_broken     = fixture->broken_,
            .source_suppressed = fixture->seating_suppressed_,
            .broken            = fixture->broken_,
            .suppressed        = fixture->seating_suppressed_,
        };
        if (const auto* before = grid_->fixture_(owner)) {
            edit.before      = *before;
            edit.was_present = true;
            edit.present     = !is_carved(owner);
            edit.broken |= is_carved(owner);
            if (edit.present) {
                edit.after = *before;
                edit.after.bodies.clear();
                if (!fixture_pending_.reserve(edit.after.cells, owner)) {
                    std::terminate();
                }
            }
        }
        const auto index = static_cast<uint32>(fixture_edits_.size());
        fixture_edits_.push_back(std::move(edit));
        fixture_indices_[owner.index] = index;
        return index;
    }

    auto validate_fixture(
        const fixture_entry& entry, bool retained = false
    ) -> std::expected<void, world_edit_error> {
        for (int32 y = entry.cells.low.y >> 6; y <= (entry.cells.high.y >> 6); ++y) {
            for (int32 z = entry.cells.low.z >> 6; z <= (entry.cells.high.z >> 6); ++z) {
                for (int32 x = entry.cells.low.x >> 6; x <= (entry.cells.high.x >> 6); ++x) {
                    if (!retained && !context_.chunk_known({x, y, z})) {
                        return fail(world_edit_error::unknown_column);
                    }
                }
            }
        }
        for (int64 y = entry.cells.low.y; y <= entry.cells.high.y; ++y) {
            for (int64 z = entry.cells.low.z; z <= entry.cells.high.z; ++z) {
                for (int64 x = entry.cells.low.x; x <= entry.cells.high.x; ++x) {
                    const vec3i cell{
                        static_cast<int32>(x), static_cast<int32>(y), static_cast<int32>(z)
                    };
                    if (retained &&
                        !context_.chunk_known({cell.x >> 6, cell.y >> 6, cell.z >> 6})) {
                        continue;
                    }
                    const auto owner = fixture_owner(cell);
                    if (!matter_at(cell).is_empty() || (owner.is_valid() && owner != entry.owner)) {
                        return fail(world_edit_error::occupied);
                    }
                    const auto cover = cover_at(cell);
                    if (!cover) {
                        return std::unexpected(cover.error());
                    }
                    if (*cover != 0) {
                        return fail(world_edit_error::occupied);
                    }
                }
            }
        }
        for (int64 z = entry.under_low.z; z <= entry.under_high.z; ++z) {
            for (int64 x = entry.under_low.x; x <= entry.under_high.x; ++x) {
                if (!matter_at({static_cast<int32>(x), entry.under_low.y, static_cast<int32>(z)})
                         .is_empty()) {
                    return {};
                }
            }
        }
        return retained ?
            std::expected<void, world_edit_error>{} :
            fail(world_edit_error::no_support);
    }

    auto stage_fixture(
        entity owner, const transform* pose, const physics::cell_box& cells
    ) -> std::expected<void, world_edit_error> {
        if (const auto status = ready(); !status) {
            return status;
        }
        if (!valid_region(cells.low, cells.high)) {
            return fail(world_edit_error::invalid_region);
        }
        const auto index = ensure_fixture(owner);
        if (!index) {
            return std::unexpected(index.error());
        }
        auto& edit = fixture_edits_[*index];
        if (edit.broken) {
            return fail(world_edit_error::invalid_fixture);
        }
        const transform proposed = pose != nullptr ? *pose : edit.pose;
        auto made                = grid_->prepare_fixture_(owner, cells, proposed);
        if (!made) {
            return fail(fixture_failure(made.error()));
        }
        const bool original = edit.was_present && same_pose(proposed, edit.source_pose) &&
            same_fixture(*made, edit.before);
        if (const auto status = validate_fixture(*made, original); !status) {
            return status;
        }
        if (edit.present) {
            fixture_pending_.erase(edit.after.cells, owner);
        }
        if (!fixture_pending_.reserve(cells, owner)) {
            std::terminate();
        }
        edit.after      = std::move(*made);
        edit.pose       = proposed;
        edit.present    = true;
        edit.broken     = false;
        edit.suppressed = false;
        return {};
    }

    auto unseat_fixture(
        entity owner
    ) -> std::expected<void, world_edit_error> {
        if (const auto status = ready(); !status) {
            return status;
        }
        const auto index = ensure_fixture(owner);
        if (!index) {
            return std::unexpected(index.error());
        }
        auto& edit = fixture_edits_[*index];
        if (edit.present) {
            fixture_pending_.erase(edit.after.cells, owner);
        }
        edit.present = false;
        if (!edit.broken) {
            edit.suppressed = true;
        }
        return {};
    }

    auto carve_fixtures(
        vec3i low, vec3i high
    ) -> void {
        fixture_owners_.clear();
        grid_->collect_carved_fixtures_(low, high, fixture_owners_);
        if (fixture_edits_.empty()) {
            for (const auto owner : fixture_owners_) {
                remember_carved(owner);
            }
            return;
        }
        for (int32 y = low.y >> 6; y <= (high.y >> 6); ++y) {
            for (int32 z = low.z >> 6; z <= (high.z >> 6); ++z) {
                for (int32 x = low.x >> 6; x <= (high.x >> 6); ++x) {
                    fixture_pending_.owners_in({x, y, z}, fixture_owners_);
                }
            }
        }
        std::ranges::sort(fixture_owners_, [](entity a, entity b) { return a < b; });
        const auto unique = std::ranges::unique(fixture_owners_);
        fixture_owners_.erase(unique.begin(), unique.end());
        for (const auto owner : fixture_owners_) {
            const auto index  = fixture_index(owner);
            const auto* entry = index != no_edit ?
                (fixture_edits_[index].present ? &fixture_edits_[index].after : nullptr) :
                grid_->fixture_(owner);
            if (entry == nullptr || entry->cells.low.x > high.x || entry->cells.high.x < low.x ||
                entry->cells.low.y > high.y || entry->cells.high.y < low.y ||
                entry->cells.low.z > high.z || entry->cells.high.z < low.z) {
                continue;
            }
            if (index != no_edit) {
                auto& edit = fixture_edits_[index];
                fixture_pending_.erase(edit.after.cells, owner);
                edit.present = false;
                edit.broken  = true;
            } else {
                remember_carved(owner);
            }
        }
    }

    auto matter_at(
        vec3i cell, bool original = false
    ) -> voxel {
        const vec3i coord = chunk_of(cell);
        const auto index  = index_of(coord);
        if (original && index != no_edit) {
            const auto view = chunks_[index].original;
            return view.valid() ? view.voxel_at(local_of(cell)) : voxel{};
        }
        const auto view = source(coord);
        return view ? view->voxel_at(local_of(cell)) : grid_->absent_voxel(coord);
    }

    auto read_matter(
        vec3i cell
    ) -> std::expected<voxel, world_edit_error> {
        if (const auto status = ready(); !status) {
            return std::unexpected(status.error());
        }
        if (!context_.chunk_known({cell.x >> 6, cell.y >> 6, cell.z >> 6})) {
            static_cast<void>(fail(world_edit_error::unknown_column));
            return std::unexpected(*error_);
        }
        const auto value = matter_at(cell);
        if (error_)
            return std::unexpected(*error_);
        return value;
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
        vec3i cell, voxel value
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
        if (error_)
            return std::unexpected(*error_);
        if ((before ? before->voxel_at(local) : grid_->absent_voxel(coord)) == value) {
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
        if (error_)
            return std::unexpected(*error_);
        const voxel here     = before ? before->voxel_at(local) : grid_->absent_voxel(coord);
        const voxel_state is = before ? before->state_at(local) : voxel_state{};
        if (here.is_empty() || is == state) {
            return {};
        }
        const auto index = ensure(coord);
        if (!index) {
            return std::unexpected(index.error());
        }
        if (const auto edited = write_state(*index, local, state); !edited) {
            return fail(model_failure(edited.error()));
        }
        dirty_.push_back(cell_key(*index, local));
        return {};
    }

    auto move_chunk(
        vec3i coord, bool destination
    ) -> std::expected<uint32, world_edit_error> {
        if (const auto index = index_of(coord); index != no_edit) {
            return index;
        }
        const auto present = check(coord, destination);
        if (!present) {
            return std::unexpected(present.error());
        }
        if (!*present || context_.kind_of(coord) == world_chunk_kind::stone) {
            static_cast<void>(
                fail(destination ? world_edit_error::occupied : world_edit_error::stale)
            );
            return std::unexpected(*error_);
        }
        return ensure(coord);
    }

    auto stage_moves(
        std::span<const cell_move> moves
    ) -> std::expected<void, world_edit_error> {
        if (const auto status = ready(); !status) {
            return status;
        }
        if (skip_absent_ || !chunks_.empty() || !cover_edits_.empty() || !fixture_edits_.empty() ||
            !carved_.empty() || moves.size() > no_edit / 2) {
            return fail(world_edit_error::invalid_region);
        }
        motion_.reserve(moves.size() * 2);
        for (const auto& move : moves) {
            const auto from         = chunk_of(move.from);
            const auto to           = chunk_of(move.to);
            const auto source_index = move_chunk(from, false);
            if (!source_index) {
                return std::unexpected(source_index.error());
            }
            const auto target_index = from == to ? source_index : move_chunk(to, true);
            if (!target_index) {
                return std::unexpected(target_index.error());
            }
            const auto src       = local_of(move.from);
            const auto dst       = local_of(move.to);
            const auto& original = chunks_[*source_index].original;
            const auto& target   = chunks_[*target_index].original;
            if (move.value.is_empty() || !original.valid() ||
                original.voxel_at(src) != move.value || original.state_at(src) != move.state) {
                return fail(world_edit_error::stale);
            }
            if ((target.valid() && !target.voxel_at(dst).is_empty()) || occupied(move.to)) {
                return fail(world_edit_error::occupied);
            }
            if (const auto edited = write_voxel(*source_index, src, {}); !edited) {
                return fail(model_failure(edited.error()));
            }
            if (const auto edited = write_voxel(*target_index, dst, move.value); !edited) {
                return fail(model_failure(edited.error()));
            }
            if (move.state.bits != 0) {
                if (const auto edited = write_state(*target_index, dst, move.state); !edited) {
                    return fail(model_failure(edited.error()));
                }
            }
            motion_.push_back({cell_key(*source_index, src), move.value, move.state, false});
            motion_.push_back({cell_key(*target_index, dst), move.value, move.state, true});
        }
        return {};
    }

    auto fill(
        vec3i low, vec3i high, voxel value, bool only_empty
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
                    auto view = source(coord);
                    if (error_)
                        return std::unexpected(*error_);
                    const voxel absent = view ? voxel{} : grid_->absent_voxel(coord);
                    uint32 index       = index_of(coord);
                    for (int32 y = from.y; y <= to.y; ++y) {
                        for (int32 z = from.z; z <= to.z; ++z) {
                            for (int32 x = from.x; x <= to.x; ++x) {
                                const vec3i local{x, y, z};
                                const voxel before = view ? view->voxel_at(local) : absent;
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
                                    view  = chunks_[index].draft ?
                                         chunks_[index].draft->read() :
                                         sessions_[index].read();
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
        uint32 index, vec3i local, voxel value
    ) -> std::expected<void, ::vw::content::model_error> {
        return chunks_[index].draft ?
            chunks_[index].draft->set_voxel(local, value) :
            sessions_[index].set_voxel(local, value);
    }

    auto write_state(
        uint32 index, vec3i local, voxel_state state
    ) -> std::expected<void, ::vw::content::model_error> {
        return chunks_[index].draft ?
            chunks_[index].draft->set_state(local, state) :
            sessions_[index].set_state(local, state);
    }

    auto prepare_fixture_support() -> void {
        fixture_owners_.clear();
        for (const auto& edit : chunks_) {
            if (!edit.geometry) {
                continue;
            }
            grid_->placements_.owners_in(edit.coord, fixture_owners_);
            grid_->placements_.owners_in(edit.coord + vec3i{0, 1, 0}, fixture_owners_);
        }
        std::ranges::sort(fixture_owners_, [](entity a, entity b) { return a < b; });
        const auto unique = std::ranges::unique(fixture_owners_);
        fixture_owners_.erase(unique.begin(), unique.end());
        for (const auto owner : fixture_owners_) {
            const auto index = fixture_index(owner);
            if (is_carved(owner) && index == no_edit) {
                continue;
            }
            const auto* entry = index != no_edit ?
                (fixture_edits_[index].present ? &fixture_edits_[index].after : nullptr) :
                grid_->fixture_(owner);
            if (entry == nullptr) {
                continue;
            }
            const bool near = std::ranges::any_of(chunks_, [&](const auto& edit) {
                return edit.geometry && edit.coord.y == (entry->under_low.y >> 6) &&
                    edit.coord.x >= (entry->under_low.x >> 6) &&
                    edit.coord.x <= (entry->under_high.x >> 6) &&
                    edit.coord.z >= (entry->under_low.z >> 6) &&
                    edit.coord.z <= (entry->under_high.z >> 6);
            });
            if (!near) {
                continue;
            }
            bool supported = false;
            bool unknown   = false;
            for (int64 z = entry->under_low.z; z <= entry->under_high.z && !supported; ++z) {
                for (int64 x = entry->under_low.x; x <= entry->under_high.x; ++x) {
                    if (!context_.chunk_known(
                            {static_cast<int32>(x >> 6),
                             entry->under_low.y >> 6,
                             static_cast<int32>(z >> 6)}
                        )) {
                        unknown = true;
                        continue;
                    }
                    if (!matter_at(
                             {static_cast<int32>(x), entry->under_low.y, static_cast<int32>(z)}
                        )
                             .is_empty()) {
                        supported = true;
                        break;
                    }
                }
            }
            if (!supported && !unknown) {
                if (index != no_edit) {
                    auto& edit = fixture_edits_[index];
                    fixture_pending_.erase(edit.after.cells, owner);
                    edit.present = false;
                    edit.broken  = true;
                } else {
                    remember_carved(owner);
                }
            }
        }
    }

    auto prepare_fixtures() -> std::expected<uint32, world_edit_error> {
        auto& reg           = grid_->world_->registry();
        const auto& physics = grid_->world_->system<physics_system>().space();
        for (const auto& edit : fixture_edits_) {
            const auto* fixture   = reg.try_get<fixture_component>(edit.owner);
            const auto* pose      = reg.try_get<transform_component>(edit.owner);
            const auto* hierarchy = reg.try_get<hierarchy_component>(edit.owner);
            if (!reg.alive(edit.owner) || fixture == nullptr || pose == nullptr ||
                (hierarchy != nullptr && hierarchy->has_parent()) ||
                fixture->lifetime_ != edit.lifetime || fixture->seated_ != edit.source_seated ||
                fixture->broken_ != edit.source_broken ||
                fixture->seating_suppressed_ != edit.source_suppressed ||
                grid_->fixture_host_(edit.owner) != edit.host ||
                !same_pose(*pose, edit.source_pose)) {
                static_cast<void>(fail(world_edit_error::stale));
                return std::unexpected(*error_);
            }
            const auto source  = grid_->prepare_fixture_(edit.owner, std::nullopt, *pose);
            const auto* before = grid_->fixture_(edit.owner);
            const uint64 physical_owner =
                (static_cast<uint64>(edit.owner.generation) << 32U) | edit.owner.index;
            if (!source || !same_fixture(*source, edit.source_shape) ||
                (before != nullptr) != edit.was_present ||
                (before != nullptr &&
                 (!same_fixture(*before, edit.before) || before->bodies != edit.before.bodies ||
                  !std::ranges::all_of(before->bodies, [&](auto body) {
                      return physics.contains(body) && physics.owner_of(body) == physical_owner;
                  })))) {
                static_cast<void>(fail(world_edit_error::stale));
                return std::unexpected(*error_);
            }
            if (edit.present) {
                const bool retained = edit.was_present && same_pose(edit.pose, edit.source_pose) &&
                    same_fixture(edit.after, edit.before);
                if (const auto status = validate_fixture(edit.after, retained); !status) {
                    return std::unexpected(status.error());
                }
            }
        }
        prepare_fixture_support();
        uint32 count = 0;
        for (auto& edit : fixture_edits_) {
            edit.pose_changed = !same_pose(edit.pose, edit.source_pose);
            edit.changed      = edit.was_present != edit.present || edit.pose_changed ||
                edit.source_broken != edit.broken || edit.source_suppressed != edit.suppressed ||
                (edit.present && !same_fixture(edit.before, edit.after));
            count += edit.changed ? 1U : 0U;
        }
        for (const auto owner : carved_) {
            if (fixture_index(owner) == no_edit && grid_->fixture_(owner) != nullptr) {
                ++count;
            }
        }
        return count;
    }

    auto publish_fixtures() -> void {
        auto& w = *grid_->world_;
        for (auto& edit : fixture_edits_) {
            if (!edit.changed) {
                continue;
            }
            if (edit.was_present) {
                grid_->unseat_fixture(edit.owner);
            }
            if (edit.pose_changed) {
                auto& pose                    = w.registry().get<transform_component>(edit.owner);
                static_cast<transform&>(pose) = edit.pose;
            }
            auto& fixture               = w.registry().get<fixture_component>(edit.owner);
            fixture.broken_             = edit.broken;
            fixture.seating_suppressed_ = edit.suppressed;
            if (edit.broken && !edit.source_broken) {
                grid_->broken_fixtures_.push_back(edit.owner);
            }
        }
        for (const auto owner : carved_) {
            if (fixture_index(owner) == no_edit) {
                grid_->break_fixture_(owner);
            }
        }
        for (auto& edit : fixture_edits_) {
            if (edit.changed && edit.present) {
                grid_->publish_fixture_(std::move(edit.after));
            }
        }
    }

    auto notify_fixture_transforms() -> void {
        for (const auto& edit : fixture_edits_) {
            if (edit.changed && edit.pose_changed) {
                grid_->world_->note_edit_(component_id_of<transform_component>(), edit.owner);
            }
        }
    }

    auto prepare_cover() -> uint32 {
        const auto include = [&](vec3i cell) {
            if (grid_->cover_at(cell) != 0 ||
                (!cover_edits_.empty() && cover_indices_.contains(cell))) {
                static_cast<void>(cover_edit_at(cell));
            }
        };
        for (const auto& chunk_change : batch_.chunks) {
            if (grid_->read_cover(chunk_change.coord).empty() &&
                grid_->read_cover(chunk_change.coord - vec3i{0, 1, 0}).empty()) {
                continue;
            }
            for (const auto& change : batch_.cells_of(chunk_change)) {
                if (change.before == change.after) {
                    continue;
                }
                if (!change.after.is_empty()) {
                    include(change.cell);
                }
                if (change.cell.y < std::numeric_limits<int32>::max()) {
                    include(change.cell + vec3i{0, 1, 0});
                }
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
                batch_.cover.push_back({edit.cell, edit.before, value});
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
            const auto part   = index_of(batch.coord);
            if (part == no_edit || chunks_[part].delta == no_edit) {
                batch_.chunks.push_back({.coord = batch.coord});
            }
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
        for (const auto& edit : chunks_) {
            const auto* target = grid_->find_chunk(edit.coord);
            if (edit.target == nullptr) {
                if (target != nullptr || !edit.draft) {
                    static_cast<void>(fail(world_edit_error::stale));
                    return std::unexpected(*error_);
                }
                continue;
            }
            if (target != edit.target || !target->get_model().valid() ||
                target->get_model().id() != edit.id ||
                target->get_volume()->read_voxels().revision() != edit.original.revision()) {
                static_cast<void>(fail(world_edit_error::stale));
                return std::unexpected(*error_);
            }
        }
        if (motion_.empty()) {
            std::ranges::sort(dirty_);
            const auto unique = std::ranges::unique(dirty_);
            dirty_.erase(unique.begin(), unique.end());
        } else {
            std::ranges::sort(motion_, {}, &motion_change::key);
            if (!dirty_.empty() ||
                std::ranges::adjacent_find(motion_, {}, &motion_change::key) != motion_.end()) {
                static_cast<void>(fail(world_edit_error::invalid_region));
                return std::unexpected(*error_);
            }
            batch_.chunks.reserve(chunks_.size());
            batch_.cells.reserve(motion_.size());
        }
        world_edit_result result;
        const auto& emission = grid_->world_->catalog().materials.emission();
        auto key             = dirty_.begin();
        auto motion          = motion_.begin();
        for (uint32 index = 0; index < chunks_.size(); ++index) {
            auto& edit         = chunks_[index];
            const auto& before = edit.original;
            const auto after   = edit.draft ? edit.draft->read() : sessions_[index].read();
            if (!after.valid()) {
                static_cast<void>(fail(world_edit_error::stale));
                return std::unexpected(*error_);
            }
            const vec3i base = edit.coord * chunk::size;
            const auto append =
                [&](vec3i local,
                    voxel old,
                    voxel value,
                    voxel_state old_state,
                    voxel_state new_state) {
                    const bool geometry = old != value;
                    const bool state    = old_state != new_state;
                    if (!geometry && !state) {
                        return;
                    }
                    if (edit.delta == no_edit) {
                        edit.delta = static_cast<uint32>(batch_.chunks.size());
                        batch_.chunks.push_back(
                            {.coord = edit.coord, .first = static_cast<uint32>(batch_.cells.size())}
                        );
                    }
                    auto& delta = batch_.chunks[edit.delta];
                    ++delta.count;
                    delta.emission |= geometry &&
                        (emission[old.material.value] != 0 || emission[value.material.value] != 0);
                    batch_.cells.push_back({base + local, old, value, old_state, new_state});
                    edit.geometry |= geometry;
                    edit.state |= state;
                    if (geometry) {
                        for (const spatial::cube::face face : spatial::cube::faces) {
                            const auto axis =
                                spatial::cube::axis_index(spatial::cube::normal_axis(face));
                            if (local[axis] ==
                                spatial::cube::boundary_coordinate(face, chunk::size)) {
                                edit.boundaries |= spatial::cube::face_mask(face);
                            }
                        }
                    }
                    result.voxels += geometry ? 1U : 0U;
                    result.states += state ? 1U : 0U;
                };
            for (; motion != motion_.end() && (motion->key >> 32) == index; ++motion) {
                const auto local = local_from_key(motion->key);
                if (motion->arrives) {
                    append(local, {}, motion->value, {}, motion->state);
                } else {
                    append(local, motion->value, {}, motion->state, {});
                }
            }
            for (; key != dirty_.end() && (*key >> 32) == index; ++key) {
                const vec3i local = local_from_key(*key);
                append(
                    local,
                    before.valid() ? before.voxel_at(local) : voxel{},
                    after.voxel_at(local),
                    before.valid() ? before.state_at(local) : voxel_state{},
                    after.state_at(local)
                );
            }
        }
        const auto fixtures = prepare_fixtures();
        if (!fixtures) {
            return std::unexpected(fixtures.error());
        }
        result.fixtures = *fixtures;
        if (!cover_edits_.empty() || grid_->placements_.cover_count() != 0) {
            result.cover_cells = prepare_cover();
        }
        for (uint32 index = 0; index < chunks_.size(); ++index) {
            auto& edit = chunks_[index];
            if (edit.geometry || edit.state) {
                if (edit.target != nullptr) {
                    committing_.push_back(std::move(sessions_[index]));
                } else {
                    auto& models = grid_->world_->system<model_system>();
                    static_cast<void>(edit.draft->compact_pages());
                    auto owner = models.store().create_dynamic(std::move(*edit.draft));
                    if (!owner) {
                        static_cast<void>(fail(model_failure(owner.error())));
                        return std::unexpected(*error_);
                    }
                    edit.owner = std::move(*owner);
                    auto volume =
                        std::make_shared<::vw::content::chunk_volume>(edit.owner.handle());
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
            edit.prepared->ent_ = w.create().get_entity();
            edit.target         = edit.prepared.get();
            edit.materialized   = true;
            materialized        = true;
            if (!grid_->chunks_.insert(edit.coord, std::move(edit.prepared)).second) {
                std::terminate();
            }
            auto& levels = *grid_->column_chunks_.try_emplace({edit.coord.x, edit.coord.z}).first;
            const auto position = std::ranges::lower_bound(levels, edit.coord.y);
            if (position == levels.end() || *position != edit.coord.y) {
                levels.insert(position, edit.coord.y);
            }
            if (auto* known = grid_->known_columns_.find({edit.coord.x, edit.coord.z})) {
                known->set_data(edit.coord.y);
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
                !models.adopt_(edit.target->get_entity(), std::move(edit.owner), {}, false)) {
                std::terminate();
            }
        }
    }

    auto publish_boundaries() -> void {
        for (auto& edit : chunks_) {
            if (edit.previous_surface != 0 &&
                edit.target->get_volume()->stationary_revision() == edit.previous_surface) {
                edit.motion_only = true;
                continue;
            }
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
                        volume.set_boundary_slice(
                            face,
                            neighbor->get_volume()->stationary_voxels(),
                            grid_->world_->catalog().materials.swaying(),
                            grid_->world_->catalog().materials.simulated()
                        );
                    } else {
                        const auto kind =
                            grid_->chunk_kind(edit.coord + spatial::cube::normal_offset(face));
                        if (kind == world_chunk_kind::air) {
                            volume.set_boundary_air(face);
                        } else if (kind == world_chunk_kind::stone) {
                            volume.set_boundary_stone(face);
                        }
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
                        opposite,
                        edit.target->get_volume()->stationary_voxels(),
                        grid_->world_->catalog().materials.swaying(),
                        grid_->world_->catalog().materials.simulated()
                    );
                    neighbor->set_known_neighbors(
                        neighbor->known_neighbors() | spatial::cube::face_mask(opposite)
                    );
                }
            }
        }
    }

    auto settle_stone() -> void {
        for (const auto& edit : chunks_) {
            if (!edit.geometry && !edit.state) {
                continue;
            }
            edit.target->bared_stone_ = false;
            if (auto* known = grid_->known_columns_.find({edit.coord.x, edit.coord.z})) {
                known->set_data(edit.coord.y);
            }
            if (edit.geometry) {
                grid_->bare_stone_around(
                    edit.coord, edit.materialized ? spatial::cube::all_faces_mask : edit.boundaries
                );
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
    std::vector<::vw::content::model_edit> sessions_;
    std::vector<::vw::content::model_edit> committing_;
    std::vector<uint64> dirty_;
    world_edit_batch batch_;
    std::vector<motion_change> motion_;
    std::vector<vec3i> geometry_;
    std::vector<entity> carved_;
    std::vector<entity> carved_slots_;
    placement_index fixture_pending_;
    std::vector<fixture_edit> fixture_edits_;
    std::vector<uint32> fixture_indices_;
    std::vector<entity> fixture_owners_;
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
    , edits_(occupancy_first_serial_)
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
    vec3i cell, voxel value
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

auto world_edit_transaction::stage_moves_(
    std::span<const cell_move> moves
) -> std::expected<void, world_edit_error> {
    return grid_ != nullptr ?
        grid_->edit_storage_->stage_moves(moves) :
        std::unexpected(world_edit_error::closed);
}

auto world_edit_transaction::fill_voxels(
    vec3i low, vec3i high, voxel value, bool only_empty
) -> std::expected<uint32, world_edit_error> {
    return grid_ != nullptr ?
        grid_->edit_storage_->fill(low, high, value, only_empty) :
        std::unexpected(world_edit_error::closed);
}

auto world_edit_transaction::carve(
    vec3i low, vec3i high
) -> std::expected<uint32, world_edit_error> {
    const auto result = fill_voxels(low, high, color_ids::air, false);
    if (result && grid_ != nullptr) {
        grid_->edit_storage_->carve_fixtures(low, high);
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
) -> std::expected<voxel, world_edit_error> {
    return grid_ != nullptr ?
        grid_->edit_storage_->read_matter(cell) :
        std::unexpected(world_edit_error::closed);
}

auto world_edit_transaction::seat_fixture(
    entity owner, const physics::cell_box& footprint
) -> std::expected<void, world_edit_error> {
    return grid_ != nullptr ?
        grid_->edit_storage_->stage_fixture(owner, nullptr, footprint) :
        std::unexpected(world_edit_error::closed);
}

auto world_edit_transaction::move_fixture(
    entity owner, const transform& pose, const physics::cell_box& footprint
) -> std::expected<void, world_edit_error> {
    return grid_ != nullptr ?
        grid_->edit_storage_->stage_fixture(owner, &pose, footprint) :
        std::unexpected(world_edit_error::closed);
}

auto world_edit_transaction::unseat_fixture(
    entity owner
) -> std::expected<void, world_edit_error> {
    return grid_ != nullptr ?
        grid_->edit_storage_->unseat_fixture(owner) :
        std::unexpected(world_edit_error::closed);
}

auto world_edit_transaction::fixture_at(
    vec3i cell
) -> std::expected<entity, world_edit_error> {
    return grid_ != nullptr ?
        grid_->edit_storage_->fixture_at(cell) :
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
    for (auto& edit : storage.chunks_) {
        if (edit.geometry || edit.state) {
            edit.previous_surface = edit.target->get_volume()->stationary_revision();
        }
        if (edit.geometry) {
            edit.target->refresh_fill();
        }
    }
    storage.publish_cover();
    grid_->publishing_ = &storage.batch_;
    storage.publish_fixtures();
    grid_->publishing_ = nullptr;
    for (const auto& edit : storage.chunks_) {
        if (edit.delta == no_edit) {
            continue;
        }
        auto& delta           = storage.batch_.chunks[edit.delta];
        delta.model           = edit.target->get_model().id();
        delta.before_revision = edit.original.revision();
        delta.after_revision  = edit.target->get_volume()->read_voxels().revision();
        delta.boundaries      = edit.boundaries;
        if (!edit.geometry) {
            continue;
        }
        if (storage.cell_event_) {
            grid_->note_occupancy_change_(
                {.chunk = edit.coord, .position = *storage.cell_event_, .whole_chunk = false}
            );
        } else {
            grid_->note_occupancy_change_({.chunk = edit.coord});
        }
        delta.occupancy_serial = grid_->occupancy_serial();
    }
    grid_->publish_edits_(storage.batch_);
    storage.publish_boundaries();
    storage.notify_fixture_transforms();
    storage.notify_new_chunks();
    for (const auto& edit : storage.chunks_) {
        if (edit.motion_only) {
            continue;
        }
        const bool surface = !edit.materialized ||
            edit.target->get_fill() == ::vw::content::model_fill::mixed ||
            (edit.target->get_fill() == ::vw::content::model_fill::solid &&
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
                        neighbor->get_fill() == ::vw::content::model_fill::solid &&
                        neighbor->get_volume()->boundaries_are_solid();
                    if (!newly_closed) {
                        grid_->redraw_chunk_(neighbor_coord);
                    }
                }
            }
        }
    }
    storage.settle_stone();
    abort();
    return *result;
}

auto world_grid::set_voxel(
    vec3i world_pos, voxel value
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
    vec3i low, vec3i high, voxel value, bool only_empty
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
