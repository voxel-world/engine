module vw.core;

import std;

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
    voxel_occupancy& out
) const -> bool {
    return content_.build_occupancy(out);
}

auto model::build_rows_page_by_page(
    voxel_occupancy& out
) const -> bool {
    return content_.build_rows_page_by_page(out);
}

auto model::build_bit_rows(
    std::span<uint32> out
) const -> void {
    content_.build_bit_rows(out);
}

auto model::build_x_rows(
    voxel_occupancy& out, int32 px0, int32 px1, int32 pz0, int32 pz1
) const -> bool {
    return content_.build_x_rows(out, px0, px1, pz0, pz1);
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
    voxel_occupancy& out, const material_set& wanted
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
