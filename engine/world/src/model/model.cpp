module vw.world.content;

import std;
import vw.core;

namespace vw::content {
namespace {
constexpr log::log_category lc_pool_{"page_pool"};

constexpr log::log_category lc_registry_{"model_registry"};

}  // namespace

namespace detail {

[[noreturn]] auto report_page_store_exhausted(
    uint32 requested, uint32 limit
) -> void {
    log::critical(
        lc_pool_,
        "page pool exhausted: {} pages requested, {} is the addressable limit",
        requested,
        limit
    );
    std::terminate();
}

}  // namespace detail

model_identity_pool::model_identity_pool(
    std::size_t capacity
) {
    generations_.reserve(capacity);
}

auto model_identity_pool::create() -> model_identity {
    std::scoped_lock lock(mutex_);
    if (!free_indices_.empty()) [[unlikely]] {
        const uint32 index = free_indices_.back();
        free_indices_.pop_back();
        return {.index = index, .generation = generations_[index]};
    }

    if (generations_.size() >= model_identity::invalid_index)
        std::terminate();
    const auto index = static_cast<uint32>(generations_.size());
    generations_.push_back(0);
    return {.index = index, .generation = 0};
}

auto model_identity_pool::next_generation(
    model_identity id
) -> model_identity {
    std::scoped_lock lock(mutex_);
    if (has_unlocked_(id)) [[likely]] {
        if (generations_[id.index] == std::numeric_limits<uint32>::max())
            std::terminate();
        return {.index = id.index, .generation = ++generations_[id.index]};
    }
    return invalid_model_identity;
}

auto model_identity_pool::has(
    model_identity id
) const -> bool {
    std::scoped_lock lock(mutex_);
    return has_unlocked_(id);
}

auto model_identity_pool::destroy(
    model_identity id
) -> void {
    std::scoped_lock lock(mutex_);
    if (has_unlocked_(id)) [[likely]] {
        if (generations_[id.index] == std::numeric_limits<uint32>::max())
            std::terminate();
        ++generations_[id.index];
        free_indices_.push_back(id.index);
    }
}

model::model(
    model_identity_pool& identity_pool,
    page_pool& pool,
    int32 width,
    int32 height,
    int32 depth,
    int32 world_units_per_voxel
)
    : identity_pool_(&identity_pool), content_(pool, width, height, depth, world_units_per_voxel) {
    identity_ = identity_pool_->create();
}

model::~model() {
    if (identity_pool_ != nullptr) {
        identity_pool_->destroy(identity_);
    }
}

model::model(
    model&& other
) noexcept
    : identity_pool_(std::exchange(other.identity_pool_, nullptr))
    , identity_(other.identity_)
    , content_(std::move(other.content_)) {}

auto model::operator=(
    model&& other
) noexcept -> model& {
    if (this != &other) {
        if (identity_pool_ != nullptr) {
            identity_pool_->destroy(identity_);
        }
        content_       = std::move(other.content_);
        identity_pool_ = std::exchange(other.identity_pool_, nullptr);
        identity_      = other.identity_;
    }
    return *this;
}

auto model::set_voxel(
    int32 x, int32 y, int32 z, matter value
) -> void {
    content_.set_voxel(x, y, z, value);
    increment_generation_();
}

auto model::set_state(
    int32 x, int32 y, int32 z, voxel_state state
) -> void {
    if (content_.is_empty(x, y, z)) {
        return;
    }
    content_.set_state(x, y, z, state);
    increment_generation_();
}

auto model::set_voxel_raw_(
    int32 x, int32 y, int32 z, matter value
) -> void {
    content_.set_voxel(x, y, z, value);
}

auto model::build_occupancy(
    chunk_occupancy& out
) const -> bool {
    return content_.build_occupancy(out);
}

auto model::build_rows_page_by_page(
    chunk_occupancy& out
) const -> bool {
    return content_.build_rows_page_by_page(out);
}

auto model::build_bit_rows(
    std::span<uint32> out
) const -> void {
    content_.build_bit_rows(out);
}

auto model::build_x_rows(
    chunk_occupancy& out, int32 px0, int32 px1, int32 pz0, int32 pz1
) const -> bool {
    return content_.build_x_rows(out, px0, px1, pz0, pz1);
}

namespace {

auto build_cell_links(
    const chunk_occupancy& occupancy, vec3i origin, int32 size, chunk_link_scratch& scratch
) -> cell_links {
    const int32 rows          = size * size;
    constexpr int32 face_span = chunk_pocket::face_span;
    const int32 face_block    = std::max(1, size / face_span);

    auto& masks     = scratch.masks;
    auto& row_begin = scratch.row_begin;
    auto& seen      = scratch.seen;
    auto& stack     = scratch.stack;

    masks.clear();
    row_begin.assign(rows + 1, 0);

    const uint64 span_mask = (size == 64) ? ~uint64{0} : ((uint64{1} << size) - 1);

    for (int32 y = 0; y < size; ++y) {
        for (int32 z = 0; z < size; ++z) {
            const int32 row = (y * size) + z;
            row_begin[row]  = static_cast<int32>(masks.size());

            uint64 free_bits = (~occupancy.row(origin.y + y, origin.z + z) >> origin.x) & span_mask;

            while (free_bits != 0) {
                const int32 start = std::countr_zero(free_bits);
                const uint64 tail = free_bits >> start;
                const int32 len   = std::countr_one(tail);

                const uint64 run = (len == 64) ? ~uint64{0} : (((uint64{1} << len) - 1) << start);

                masks.push_back(run);
                free_bits &= ~run;
            }
        }
    }
    row_begin[rows] = static_cast<int32>(masks.size());

    seen.assign(masks.size(), 0);
    stack.clear();

    cell_links links;

    const int32 volume_block = std::max(1, size / chunk_pocket::volume_span);

    const auto add_volume = [&](chunk_pocket& pocket, int32 y, int32 z, uint64 run) {
        uint64 bits = run;
        while (bits != 0) {
            const int32 x = std::countr_zero(bits);
            pocket.volume |= chunk_pocket::volume_bit(x, y, z, volume_block);

            const int32 next = ((x / volume_block) + 1) * volume_block;
            if (next >= 64) {
                break;
            }
            bits &= ~((uint64{1} << next) - 1);
        }
    };

    const auto add_faces = [&](chunk_pocket& pocket, int32 y, int32 z, uint64 run) {
        const auto block_bit = [face_block](int32 a, int32 b) -> uint64 {
            return uint64{1} << (((b / face_block) * face_span) + (a / face_block));
        };

        if ((run & 1U) != 0) {
            pocket.faces[spatial::cube::face::neg_x] |= block_bit(y, z);
        }
        if (((run >> (size - 1)) & 1U) != 0) {
            pocket.faces[spatial::cube::face::pos_x] |= block_bit(y, z);
        }

        const bool on_y = (y == 0) || (y == size - 1);
        const bool on_z = (z == 0) || (z == size - 1);
        if (!on_y && !on_z) {
            return;
        }

        for (int32 i = 0; i < face_span; ++i) {
            const uint64 chunk_of_run = (run >> (i * face_block)) & ((uint64{1} << face_block) - 1);
            if (chunk_of_run == 0) {
                continue;
            }
            if (y == 0) {
                pocket.faces[spatial::cube::face::neg_y] |=
                    uint64{1} << (((z / face_block) * face_span) + i);
            }
            if (y == size - 1) {
                pocket.faces[spatial::cube::face::pos_y] |=
                    uint64{1} << (((z / face_block) * face_span) + i);
            }
            if (z == 0) {
                pocket.faces[spatial::cube::face::neg_z] |=
                    uint64{1} << (((y / face_block) * face_span) + i);
            }
            if (z == size - 1) {
                pocket.faces[spatial::cube::face::pos_z] |=
                    uint64{1} << (((y / face_block) * face_span) + i);
            }
        }
    };

    for (int32 row = 0; row < rows; ++row) {
        for (int32 r = row_begin[row]; r < row_begin[row + 1]; ++r) {
            if (seen[r] != 0) {
                continue;
            }

            chunk_pocket pocket;
            seen[r] = 1;
            stack.push_back(r);
            stack.push_back(row);

            while (!stack.empty()) {
                const int32 at_row = stack.back();
                stack.pop_back();
                const int32 at = stack.back();
                stack.pop_back();

                const int32 ay   = at_row / size;
                const int32 az   = at_row % size;
                const uint64 run = masks[at];

                add_faces(pocket, ay, az, run);
                add_volume(pocket, ay, az, run);

                const auto visit = [&](int32 ny, int32 nz) {
                    if (ny < 0 || nz < 0 || ny >= size || nz >= size) {
                        return;
                    }
                    const int32 neighbour_row = (ny * size) + nz;
                    for (int32 n = row_begin[neighbour_row]; n < row_begin[neighbour_row + 1];
                         ++n) {
                        if (seen[n] != 0 || (masks[n] & run) == 0) {
                            continue;
                        }
                        seen[n] = 1;
                        stack.push_back(n);
                        stack.push_back(neighbour_row);
                    }
                };

                visit(ay - 1, az);
                visit(ay + 1, az);
                visit(ay, az - 1);
                visit(ay, az + 1);
            }

            const bool reaches_a_face = std::ranges::any_of(
                pocket.faces, [](uint64 blocks) -> bool { return blocks != 0; }
            );
            if (reaches_a_face) {
                links.pockets.push_back(pocket);
            }
        }
    }

    if (links.pockets.size() > cell_links::max_pockets) {
        links.merged = true;
        chunk_pocket merged;
        for (const auto& pocket : links.pockets) {
            merged.volume |= pocket.volume;
            for (const spatial::cube::face face : spatial::cube::faces) {
                merged.faces[face] |= pocket.faces[face];
            }
        }
        links.pockets.assign(1, merged);
    }

    return links;
}

}  // namespace

auto build_chunk_links(
    const chunk_occupancy& occupancy, chunk_link_scratch& scratch
) -> chunk_links {
    constexpr int32 size = chunk_links::cell_size;
    constexpr int32 per  = chunk_links::cells_per_side;

    chunk_links links;

    for (int32 x = 0; x < per; ++x) {
        for (int32 y = 0; y < per; ++y) {
            for (int32 z = 0; z < per; ++z) {
                links.cells[chunk_links::cell_index(x, y, z)] =
                    build_cell_links(occupancy, vec3i{x * size, y * size, z * size}, size, scratch);
            }
        }
    }

    return links;
}

auto build_chunk_links(
    const chunk_occupancy& occupancy
) -> chunk_links {
    chunk_link_scratch scratch;
    return build_chunk_links(occupancy, scratch);
}

auto model::compact_pages() -> uint32 {
    return content_.compact_pages();
}

auto model::scan_fill() const -> model_fill {
    return content_.scan_fill();
}

auto model::extract_face(
    spatial::cube::face face, face_occupancy& out
) const -> bool {
    return content_.extract_face(face, out);
}

auto model::collect_emitters(
    const material_levels& emission_of_material, std::vector<emitting_voxel>& out
) const -> void {
    content_.collect_emitters(emission_of_material, out);
}

auto model::build_rows_of(
    chunk_occupancy& out, const material_set& wanted
) const -> bool {
    return content_.build_rows_of(out, wanted);
}

auto model::extract_face(
    spatial::cube::face face,
    face_occupancy& out,
    const material_set& wanted,
    face_occupancy& wanted_out
) const -> bool {
    return content_.extract_face(face, out, wanted, wanted_out);
}

auto model::invalidate() -> void {
    content_.invalidate();
    increment_generation_();
}

auto model::fill(
    matter value
) -> void {
    content_.fill(value);
    increment_generation_();
}

auto model::fill_page_raw_(
    int32 px, int32 py, int32 pz, matter value
) -> void {
    content_.fill_page_raw_(px, py, pz, value);
}

auto model::snapshot() const -> std::unique_ptr<model> {
    auto copy = std::make_unique<model>(
        *identity_pool_, *content_.pool_ptr_, width(), height(), depth(), world_units_per_voxel()
    );
    copy->set_pivot(pivot());
    copy->clone_pages_from(*this);
    copy->content_.prepare_read();
    return copy;
}

auto model::clone_pages_from(
    const model& source
) -> void {
    content_.clone_pages_from(source.content_);
    increment_generation_();
}

auto model::mark_changed() -> void {
    increment_generation_();
}

auto model::increment_generation_() -> void {
    identity_ = identity_pool_->next_generation(identity_);
}

auto model_registry::has(
    std::string_view name
) const -> bool {
    return models_.contains(name);
}

auto model_registry::get(
    std::string_view name
) const -> std::shared_ptr<model> {
    const auto iter = models_.find(name);
    return iter != models_.end() ? iter->second : nullptr;
}

auto model_registry::create(
    std::string_view name, int32 width, int32 height, int32 depth
) -> std::shared_ptr<model> {
    auto new_model = std::make_shared<model>(identity_pool_, page_pool_, width, height, depth);

    const auto [it, inserted] = models_.try_emplace(std::string(name), new_model);
    if (!inserted) {
        log::warn(lc_registry_, "model '{}' is already registered, the entry is replaced", name);
        it->second = new_model;
    }

    return new_model;
}

auto model_registry::create(
    std::string_view name, vec3i size
) -> std::shared_ptr<model> {
    return create(name, size.x, size.y, size.z);
}

auto model_registry::create_unnamed(
    int32 width, int32 height, int32 depth
) -> std::shared_ptr<model> {
    return std::make_shared<model>(identity_pool_, page_pool_, width, height, depth);
}

auto model_registry::create_unnamed(
    vec3i size
) -> std::shared_ptr<model> {
    return create_unnamed(size.x, size.y, size.z);
}

auto model_registry::create_clone(
    std::string_view name
) -> std::shared_ptr<model> {
    const auto original = get(name);
    if (!original) {
        return nullptr;
    }

    auto cloned_model = std::make_shared<model>(
        identity_pool_, page_pool_, original->width(), original->height(), original->depth()
    );
    cloned_model->clone_pages_from(*original);

    return cloned_model;
}

auto model_registry::erase(
    std::string_view name
) -> void {
    models_.erase(std::string(name));
}

}  // namespace vw::content
