module vw.core;

import std;
import :model;
import :model.access;

namespace vw::content {
namespace {
constexpr log::log_category lc_pool_{"page_pool"};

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

}  // namespace vw::content

namespace vw::content {

namespace {

struct model_store_directory {
    struct entry {
        model_store* facade;
        uint64 identity;
    };
    std::vector<entry> stores;
    std::vector<uint32> free;

    auto add(
        model_store& store, uint64 identity
    ) -> uint32 {
        const entry value{&store, identity};
        if (free.empty()) {
            if (stores.size() == std::numeric_limits<uint32>::max())
                std::terminate();
            stores.push_back(value);
            return static_cast<uint32>(stores.size() - 1);
        }
        const auto index = free.back();
        free.pop_back();
        stores[index] = value;
        return index;
    }

    auto remove(
        uint32 index
    ) -> void {
        stores[index] = {};
        free.push_back(index);
    }
};

auto check_model_controller() -> void {
    static const auto controller = std::this_thread::get_id();
    if (std::this_thread::get_id() != controller)
        std::terminate();
}

auto store_directory() -> model_store_directory& {
    check_model_controller();
    static model_store_directory stores;
    return stores;
}

auto next_model_identity() -> uint64 {
    static uint64 next = 1;
    if (next == std::numeric_limits<uint64>::max()) {
        std::terminate();
    }
    return next++;
}

}  // namespace

struct model_version_root {
    std::unique_ptr<voxel_content> content;
    model_revision revision    = 1;
    uint64 references          = 1;
    std::size_t registry_index = 0;
};

struct model_edit_state {
    model_store_state* store = nullptr;
    model_id ref;
    std::unique_ptr<voxel_content> content;
    bool canceled              = false;
    std::size_t registry_index = 0;
};

enum class model_kind : uint8 { static_asset, dynamic_instance };

struct model_store_slot {
    uint64 generation        = 1;
    model_kind kind          = model_kind::static_asset;
    model_version_root* root = nullptr;
    model_edit_state* writer = nullptr;
};

struct prepared_model_edit {
    model_store_slot* slot       = nullptr;
    model_version_root* next     = nullptr;
    model_version_root* previous = nullptr;
    std::array<uint64, 3> copied{};
};

struct model_store_state {
    page_pool pool;
    model_store* facade        = nullptr;
    uint64 identity            = 0;
    std::thread::id controller = std::this_thread::get_id();
    uint32 directory_slot      = 0;
    bool closing               = false;
    bool detached              = false;
    std::vector<model_store_slot> slots;
    std::vector<uint32> free_slots;
    std::vector<model_version_root*> roots;
    std::vector<model_edit_state*> sessions;
    std::vector<prepared_model_edit> prepared;
    model_store_metrics counts;

    auto destroy_if_detached() -> void {
        if (detached && counts.active_leases == 0 && counts.active_handles == 0 &&
            counts.active_sessions == 0)
            delete this;
    }

    auto check_thread() const -> void {
        if (std::this_thread::get_id() != controller) {
            std::terminate();
        }
    }

    [[nodiscard]] auto lookup(
        model_id ref
    ) -> std::expected<model_store_slot*, model_error> {
        if (ref.store_ != identity) {
            return std::unexpected(
                ref.store_ == 0 ? model_error::invalid_handle : model_error::wrong_store
            );
        }
        if (ref.generation_ == 0 || ref.slot_ == std::numeric_limits<uint32>::max()) {
            return std::unexpected(model_error::invalid_handle);
        }
        if (ref.slot_ >= slots.size()) {
            return std::unexpected(model_error::stale_handle);
        }
        auto& slot = slots[ref.slot_];
        if (!slot.root || slot.generation != ref.generation_) {
            return std::unexpected(model_error::stale_handle);
        }
        return &slot;
    }

    auto retain(
        model_version_root* root
    ) -> void {
        check_thread();
        if (root->references == std::numeric_limits<uint64>::max()) {
            std::terminate();
        }
        ++root->references;
    }

    auto release(
        model_version_root* root
    ) -> void {
        check_thread();
        if (--root->references != 0) {
            return;
        }
        const auto index             = root->registry_index;
        roots[index]                 = roots.back();
        roots[index]->registry_index = index;
        roots.pop_back();
        counts.live_roots = roots.size();
        delete root;
    }

    auto make_root(
        std::unique_ptr<voxel_content> content, model_revision revision
    ) -> model_version_root* {
        content->prepare_read();
        auto root            = std::make_unique<model_version_root>();
        root->content        = std::move(content);
        root->revision       = revision;
        root->registry_index = roots.size();
        roots.push_back(root.get());
        counts.live_roots      = roots.size();
        counts.peak_live_roots = std::max(counts.peak_live_roots, counts.live_roots);
        return root.release();
    }

    auto install(
        std::unique_ptr<voxel_content> content, model_kind kind
    ) -> model_id {
        uint32 index = 0;
        if (free_slots.empty()) {
            if (slots.size() >= std::numeric_limits<uint32>::max()) {
                std::terminate();
            }
            index = static_cast<uint32>(slots.size());
            slots.emplace_back();
        } else {
            index = free_slots.back();
            free_slots.pop_back();
        }
        auto& slot = slots[index];
        slot.kind  = kind;
        slot.root  = make_root(std::move(content), 1);
        ++counts.published_models;
        model_id result;
        result.store_      = identity;
        result.slot_       = index;
        result.generation_ = slot.generation;
        result.store_slot_ = directory_slot;
        return result;
    }

    auto remove(
        model_id ref
    ) -> void {
        auto found = lookup(ref);
        if (!found) {
            return;
        }
        auto& slot = **found;
        if (slot.writer) {
            slot.writer->canceled = true;
            slot.writer           = nullptr;
        }
        auto* root = std::exchange(slot.root, nullptr);
        --counts.published_models;
        if (slot.generation != std::numeric_limits<uint64>::max()) {
            ++slot.generation;
            free_slots.push_back(ref.slot_);
        }
        release(root);
    }
};

namespace {

auto inside(
    const voxel_content& content, vec3i position
) -> bool {
    const auto size = content.size();
    return position.x >= 0 && position.y >= 0 && position.z >= 0 && position.x < size.x &&
        position.y < size.y && position.z < size.z;
}

auto finite(
    vec3f value
) -> bool {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

auto edit_error(
    const model_edit_state* state
) -> std::optional<model_error> {
    if (!state) {
        return model_error::closed_session;
    }
    state->store->check_thread();
    if (state->store->closing) {
        return model_error::closing;
    }
    if (state->canceled) {
        return model_error::canceled;
    }
    return std::nullopt;
}

}  // namespace

model_store::model_store() : state_{std::make_unique<model_store_state>()} {
    check_model_controller();
    state_->facade         = this;
    state_->identity       = next_model_identity();
    state_->directory_slot = store_directory().add(*this, state_->identity);
}
model_store::~model_store() {
    state_->check_thread();
    request_shutdown();
    store_directory().remove(state_->directory_slot);

    auto* state     = state_.release();
    state->facade   = nullptr;
    state->detached = true;
    state->destroy_if_detached();
}

auto model::store_() const -> model_store* {
    if (id_.store_ == 0)
        return nullptr;
    const auto& entry = store_directory().stores[id_.store_slot_];
    return entry.identity == id_.store_ ? entry.facade : nullptr;
}

auto model::valid() const -> bool {
    return read().has_value();
}

auto model::read() const -> std::expected<model_view, model_error> {
    auto* store = store_();
    if (!store)
        return std::unexpected(
            id_.store_ ? model_error::stale_handle : model_error::invalid_handle
        );
    const auto slot = store->state_->lookup(id_);
    if (!slot)
        return std::unexpected(slot.error());
    const auto* root = (*slot)->root;
    return model_view{*root->content, root->revision};
}

auto model::snapshot() const -> std::expected<model_snapshot, model_error> {
    auto* store = store_();
    if (!store)
        return std::unexpected(
            id_.store_ ? model_error::stale_handle : model_error::invalid_handle
        );
    const auto slot = store->state_->lookup(id_);
    if (!slot)
        return std::unexpected(slot.error());
    return model_snapshot{store->state_.get(), (*slot)->root};
}
auto model_store::validate_static(
    model handle
) const -> std::expected<void, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    const auto slot = state_->lookup(handle.id_);
    if (!slot)
        return std::unexpected(slot.error());
    if ((*slot)->kind != model_kind::static_asset)
        return std::unexpected(model_error::immutable_model);
    return {};
}

auto model_store::import_(
    model_draft&& draft
) -> std::expected<std::unique_ptr<voxel_content>, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    if (!draft.valid())
        return std::unexpected(model_error::invalid_handle);
    const auto source = draft.read();
    const auto size   = source.size();
    auto content      = std::make_unique<voxel_content>(
        state_->pool, size.x, size.y, size.z, source.world_units_per_voxel()
    );
    std::move(draft).import_into_(*content);
    return content;
}

auto model_store::fork_(
    const model_snapshot& version
) -> std::expected<std::unique_ptr<voxel_content>, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    if (!version.valid())
        return std::unexpected(model_error::invalid_handle);
    if (version.store_ != state_.get())
        return std::unexpected(model_error::wrong_store);
    ++state_->counts.forks;
    return std::make_unique<voxel_content>(version.root_->content->fork_shared());
}

auto model_store::publish_static(
    model_scope& scope, model_draft&& draft
) -> std::expected<model, model_error> {
    state_->check_thread();
    if (!scope.store_)
        return std::unexpected(model_error::invalid_handle);
    if (scope.store_ != state_.get())
        return std::unexpected(model_error::wrong_store);
    auto content = import_(std::move(draft));
    if (!content)
        return std::unexpected(content.error());
    const auto ref = state_->install(std::move(*content), model_kind::static_asset);
    scope.models_.push_back(ref);
    return model{ref};
}

auto model_store::adopt_(
    std::unique_ptr<voxel_content> content
) -> model_owner {
    const auto ref = state_->install(std::move(content), model_kind::dynamic_instance);
    return model_owner{state_.get(), ref};
}

auto model_store::create_dynamic(
    model_draft&& draft
) -> std::expected<model_owner, model_error> {
    auto content = import_(std::move(draft));
    if (!content)
        return std::unexpected(content.error());
    return adopt_(std::move(*content));
}

auto model_store::create_dynamic(
    const model_snapshot& version
) -> std::expected<model_owner, model_error> {
    auto content = fork_(version);
    if (!content)
        return std::unexpected(content.error());
    return adopt_(std::move(*content));
}
auto model_store::create_scope() -> std::expected<model_scope, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    return model_scope{state_.get()};
}

auto model_store::validate_owner(
    const model_owner& owner
) const -> std::expected<void, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    if (!owner.store_)
        return std::unexpected(model_error::invalid_handle);
    if (owner.store_ != state_.get())
        return std::unexpected(model_error::wrong_store);
    auto found = state_->lookup(owner.id_);
    if (!found)
        return std::unexpected(found.error());
    if ((*found)->writer)
        return std::unexpected(model_error::busy_writer);
    return {};
}

auto model_store::begin_edit(
    model_owner& owner
) -> std::expected<model_edit, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    if (!owner.store_)
        return std::unexpected(model_error::invalid_handle);
    if (owner.store_ != state_.get())
        return std::unexpected(model_error::wrong_store);
    auto found = state_->lookup(owner.id_);
    if (!found)
        return std::unexpected(found.error());
    if ((*found)->writer)
        return std::unexpected(model_error::busy_writer);
    auto edit            = std::make_unique<model_edit_state>();
    edit->store          = state_.get();
    edit->ref            = owner.id_;
    edit->content        = std::make_unique<voxel_content>((*found)->root->content->fork_shared());
    (*found)->writer     = edit.get();
    edit->registry_index = state_->sessions.size();
    state_->sessions.push_back(edit.get());
    ++state_->counts.active_sessions;
    ++state_->counts.forks;
    return model_edit{std::move(edit)};
}

auto model_store::commit(
    std::span<model_edit> edits
) -> std::expected<void, model_error> {
    state_->check_thread();
    const auto reject = [&](model_error error) -> std::expected<void, model_error> {
        for (auto& edit : edits) {
            edit.abort();
        }
        return std::unexpected(error);
    };
    for (const auto& edit : edits) {
        if (auto error = edit_error(edit.state_.get())) {
            return reject(*error);
        }
        if (edit.state_->store != state_.get()) {
            return reject(model_error::wrong_store);
        }
        const auto found = state_->lookup(edit.state_->ref);
        if (!found || (*found)->writer != edit.state_.get()) {
            return reject(model_error::canceled);
        }
        if ((*found)->root->revision == std::numeric_limits<uint64>::max()) {
            std::terminate();
        }
    }
    if (edits.empty()) {
        return {};
    }
    if (edits.size() == 1) {
        const auto result = edits.front().commit();
        return result ? std::expected<void, model_error>{} : std::unexpected(result.error());
    }
    auto& prepared = state_->prepared;
    prepared.clear();
    prepared.reserve(edits.size());
    for (auto& edit : edits) {
        auto& slot        = **state_->lookup(edit.state_->ref);
        const auto copied = model_diagnostics::copied_pages(edit);
        auto* next = state_->make_root(std::move(edit.state_->content), slot.root->revision + 1);
        prepared.push_back({.slot = &slot, .next = next, .previous = slot.root, .copied = copied});
    }
    for (const auto& ready : prepared) {
        auto& slot = *ready.slot;
        slot.root  = ready.next;
    }
    for (const auto& ready : prepared) {
        state_->release(ready.previous);
        for (std::size_t channel = 0; channel < ready.copied.size(); ++channel) {
            state_->counts.copied_pages[channel] += ready.copied[channel];
        }
        ++state_->counts.commits;
    }
    for (auto& edit : edits) {
        edit.abort();
    }
    prepared.clear();
    return {};
}

auto model_store::replace_(
    model_owner& owner, std::unique_ptr<voxel_content> content
) -> std::expected<model_revision, model_error> {
    auto& slot = **state_->lookup(owner.id_);
    if (slot.root->revision == std::numeric_limits<uint64>::max())
        std::terminate();
    const auto revision = slot.root->revision + 1;
    auto* next          = state_->make_root(std::move(content), revision);
    auto* previous      = std::exchange(slot.root, next);
    state_->release(previous);
    ++state_->counts.commits;
    return revision;
}

auto model_store::request_shutdown() -> void {
    state_->check_thread();
    if (std::exchange(state_->closing, true))
        return;
    for (uint32 i = 0; i < state_->slots.size(); ++i) {
        const auto& slot = state_->slots[i];
        model_id ref;
        ref.store_      = state_->identity;
        ref.slot_       = i;
        ref.generation_ = slot.generation;
        ref.store_slot_ = state_->directory_slot;
        state_->remove(ref);
    }
}

model_scope::model_scope(
    model_store_state* store
)
    : store_{store} {
    ++store_->counts.active_handles;
}
model_scope::~model_scope() {
    reset();
}
model_scope::model_scope(
    model_scope&& other
) noexcept
    : store_{std::exchange(other.store_, nullptr)}, models_{std::move(other.models_)} {
    if (store_)
        store_->check_thread();
}
auto model_scope::operator=(
    model_scope&& other
) noexcept -> model_scope& {
    if (this != &other) {
        reset();
        if (other.store_)
            other.store_->check_thread();
        store_  = std::exchange(other.store_, nullptr);
        models_ = std::move(other.models_);
    }
    return *this;
}
auto model_scope::reset() -> void {
    if (!store_)
        return;
    store_->check_thread();
    for (const auto id : models_)
        store_->remove(id);
    models_.clear();
    --store_->counts.active_handles;
    store_->destroy_if_detached();
    store_ = nullptr;
}

model_owner::model_owner(
    model_store_state* store, model_id id
)
    : store_{store}, id_{id} {
    ++store_->counts.active_handles;
}
model_owner::~model_owner() {
    reset();
}
model_owner::model_owner(
    model_owner&& other
) noexcept
    : store_{std::exchange(other.store_, nullptr)}, id_{std::exchange(other.id_, {})} {
    if (store_)
        store_->check_thread();
}
auto model_owner::operator=(
    model_owner&& other
) noexcept -> model_owner& {
    if (this != &other) {
        reset();
        if (other.store_)
            other.store_->check_thread();
        store_ = std::exchange(other.store_, nullptr);
        id_    = std::exchange(other.id_, {});
    }
    return *this;
}
auto model_owner::handle() const -> model {
    if (!store_)
        return {};
    store_->check_thread();
    return store_->detached ? model{} : model{id_};
}

auto model_owner::edit() -> std::expected<model_edit, model_error> {
    if (!store_)
        return std::unexpected(model_error::invalid_handle);
    if (store_->closing)
        return std::unexpected(model_error::closing);
    return store_->facade->begin_edit(*this);
}

auto model_owner::replace(
    model_draft&& draft
) -> std::expected<model_revision, model_error> {
    if (!store_)
        return std::unexpected(model_error::invalid_handle);
    if (store_->closing)
        return std::unexpected(model_error::closing);
    auto& facade       = *store_->facade;
    const auto allowed = facade.validate_owner(*this);
    if (!allowed)
        return std::unexpected(allowed.error());
    auto builder = facade.import_(std::move(draft));
    if (!builder)
        return std::unexpected(builder.error());
    return facade.replace_(*this, std::move(*builder));
}

auto model_owner::restore(
    const model_snapshot& version
) -> std::expected<model_revision, model_error> {
    if (!store_)
        return std::unexpected(model_error::invalid_handle);
    if (store_->closing)
        return std::unexpected(model_error::closing);
    auto& facade       = *store_->facade;
    const auto allowed = facade.validate_owner(*this);
    if (!allowed)
        return std::unexpected(allowed.error());
    auto builder = facade.fork_(version);
    if (!builder)
        return std::unexpected(builder.error());
    return facade.replace_(*this, std::move(*builder));
}

auto model_owner::reset() -> void {
    if (!store_)
        return;
    store_->check_thread();
    store_->remove(id_);
    --store_->counts.active_handles;
    store_->destroy_if_detached();
    store_ = nullptr;
    id_    = {};
}

model_snapshot::model_snapshot(
    model_store_state* store, model_version_root* root
)
    : store_{store}, root_{root} {
    store_->retain(root_);
    ++store_->counts.active_leases;
}
model_snapshot::~model_snapshot() {
    reset();
}
model_snapshot::model_snapshot(
    model_snapshot&& other
) noexcept
    : store_{std::exchange(other.store_, nullptr)}, root_{std::exchange(other.root_, nullptr)} {
    if (store_)
        store_->check_thread();
}
auto model_snapshot::operator=(
    model_snapshot&& other
) noexcept -> model_snapshot& {
    if (this != &other) {
        reset();
        if (other.store_)
            other.store_->check_thread();
        store_ = std::exchange(other.store_, nullptr);
        root_  = std::exchange(other.root_, nullptr);
    }
    return *this;
}
auto model_snapshot::read() const -> model_view {
    if (!store_)
        return {};
    store_->check_thread();
    return model_view{*root_->content, root_->revision};
}
auto model_snapshot::retain() const -> std::expected<model_snapshot, model_error> {
    if (!valid())
        return std::unexpected(model_error::invalid_handle);
    store_->check_thread();
    if (store_->closing)
        return std::unexpected(model_error::closing);
    return model_snapshot{store_, root_};
}
auto model_snapshot::reset() -> void {
    if (!store_)
        return;
    auto* store = std::exchange(store_, nullptr);
    store->check_thread();
    store->release(std::exchange(root_, nullptr));
    --store->counts.active_leases;
    store->destroy_if_detached();
}

model_edit::model_edit() = default;

model_edit::model_edit(
    std::unique_ptr<model_edit_state> state
)
    : state_{std::move(state)} {}
model_edit::~model_edit() {
    abort();
}
model_edit::model_edit(
    model_edit&& other
) noexcept
    : state_{std::move(other.state_)} {
    if (state_)
        state_->store->check_thread();
}
auto model_edit::operator=(
    model_edit&& other
) noexcept -> model_edit& {
    if (this != &other) {
        abort();
        if (other.state_)
            other.state_->store->check_thread();
        state_ = std::move(other.state_);
    }
    return *this;
}
auto model_edit::set_voxel(
    vec3i position, voxel value
) -> std::expected<void, model_error> {
    if (auto error = edit_error(state_.get()))
        return std::unexpected(*error);
    if (!inside(*state_->content, position)) {
        state_->canceled = true;
        return std::unexpected(model_error::invalid_position);
    }
    state_->content->set_voxel(position, value);
    return {};
}
auto model_edit::fill_page(
    vec3i page, voxel value
) -> std::expected<void, model_error> {
    if (auto error = edit_error(state_.get()))
        return std::unexpected(*error);
    if (page.x < 0 || page.y < 0 || page.z < 0 || page.x >= state_->content->pages_x() ||
        page.y >= state_->content->pages_y() || page.z >= state_->content->pages_z()) {
        state_->canceled = true;
        return std::unexpected(model_error::invalid_position);
    }
    state_->content->fill_page_raw_(page.x, page.y, page.z, value);
    return {};
}

auto model_edit::set_state(
    vec3i position, voxel_state value
) -> std::expected<void, model_error> {
    if (auto error = edit_error(state_.get()))
        return std::unexpected(*error);
    if (!inside(*state_->content, position)) {
        state_->canceled = true;
        return std::unexpected(model_error::invalid_position);
    }
    state_->content->set_state(position, value);
    return {};
}
auto model_edit::set_pivot(
    vec3f pivot
) -> std::expected<void, model_error> {
    if (auto error = edit_error(state_.get()))
        return std::unexpected(*error);
    if (!finite(pivot)) {
        state_->canceled = true;
        return std::unexpected(model_error::invalid_pivot);
    }
    state_->content->set_pivot(pivot);
    return {};
}
auto model_edit::fill(
    voxel value
) -> std::expected<void, model_error> {
    if (auto error = edit_error(state_.get()))
        return std::unexpected(*error);
    state_->content->fill(value);
    return {};
}
auto model_edit::read() const -> model_view {
    if (edit_error(state_.get()))
        return {};
    return model_view{*state_->content, 0};
}
auto model_diagnostics::copied_pages(
    const model_edit& edit
) -> std::array<uint64, 3> {
    const auto& state_ = edit.state_;
    if (!state_)
        return {};
    state_->store->check_thread();
    const auto copies = state_->content->copy_counts();
    return {copies.color, copies.material_id, copies.state};
}
auto model_edit::commit() -> std::expected<model_revision, model_error> {
    if (auto error = edit_error(state_.get()))
        return std::unexpected(*error);
    auto& store = *state_->store;
    auto found  = store.lookup(state_->ref);
    if (!found)
        return std::unexpected(model_error::canceled);
    auto& slot = **found;
    if (slot.writer != state_.get())
        return std::unexpected(model_error::canceled);
    if (slot.root->revision == std::numeric_limits<uint64>::max())
        std::terminate();
    const auto revision = slot.root->revision + 1;
    const auto copied   = model_diagnostics::copied_pages(*this);
    for (std::size_t i = 0; i < copied.size(); ++i)
        store.counts.copied_pages[i] += copied[i];
    auto* next     = store.make_root(std::move(state_->content), revision);
    auto* previous = std::exchange(slot.root, next);
    store.release(previous);
    ++store.counts.commits;
    abort();
    return revision;
}
auto model_edit::abort() -> void {
    if (!state_)
        return;
    auto& store = *state_->store;
    store.check_thread();
    if (state_->content) {
        const auto copied = model_diagnostics::copied_pages(*this);
        for (std::size_t i = 0; i < copied.size(); ++i)
            store.counts.copied_pages[i] += copied[i];
    }
    auto found = store.lookup(state_->ref);
    if (found && (*found)->writer == state_.get())
        (*found)->writer = nullptr;
    const auto index                      = state_->registry_index;
    store.sessions[index]                 = store.sessions.back();
    store.sessions[index]->registry_index = index;
    store.sessions.pop_back();
    --store.counts.active_sessions;
    state_.reset();
    store.destroy_if_detached();
}

auto model_diagnostics::pages(
    const model_store& store
) -> model_page_metrics {
    const auto& state_ = store.state_;
    state_->check_thread();
    const auto& pages = state_->pool;
    return {
        pages.dense_count(),
        pages.free_count(),
        page_pool::dense_store::capacity,
        pages.bytes_reserved(),
        pages.allocated_bytes()
    };
}

auto model_diagnostics::inspect(
    model handle
) -> std::expected<voxel_content_memory, model_error> {
    const auto view = handle.read();
    if (!view)
        return std::unexpected(view.error());
    return detail::model_view_access::published(*view)->memory();
}

auto model_diagnostics::inspect(
    const model_store& store
) -> model_store_metrics {
    const auto& state_ = store.state_;
    state_->check_thread();
    auto result                       = state_->counts;
    result.color_pool_allocated_bytes = state_->pool.allocated_bytes();
    result.color_pool_metadata_bytes  = state_->pool.metadata_bytes();
    result.slot_metadata_bytes        = sizeof(model_store_state) - sizeof(page_pool) +
        state_->slots.capacity() * sizeof(model_store_slot) +
        state_->free_slots.capacity() * sizeof(uint32) +
        state_->roots.capacity() * sizeof(model_version_root*) +
        state_->sessions.capacity() * sizeof(model_edit_state*) +
        state_->prepared.capacity() * sizeof(prepared_model_edit) +
        state_->roots.size() * sizeof(model_version_root) +
        state_->sessions.size() * sizeof(model_edit_state);
    std::array<std::unordered_set<const void*>, 3> dense;
    std::unordered_set<const void*> material_backings;
    std::unordered_set<const void*> state_backings;
    const auto collect = [&](const voxel_content& content) -> void {
        const auto memory = content.memory();
        result.root_directory_bytes += sizeof(voxel_content) +
            memory.color_directory_capacity_bytes + memory.color_ownership_capacity_bytes +
            memory.material_capacity_bytes - memory.material_backing_capacity_bytes +
            memory.state_capacity_bytes - memory.state_backing_capacity_bytes;
        if (memory.material_backing_identity &&
            material_backings.insert(memory.material_backing_identity).second) {
            result.material_backing_bytes += memory.material_backing_capacity_bytes;
        }
        if (memory.state_backing_identity &&
            state_backings.insert(memory.state_backing_identity).second) {
            result.state_backing_bytes += memory.state_backing_capacity_bytes;
        }
        for (int32 z = 0; z < content.pages_z(); ++z)
            for (int32 y = 0; y < content.pages_y(); ++y)
                for (int32 x = 0; x < content.pages_x(); ++x) {
                    const auto color       = content.read_color_page(x, y, z);
                    const auto material_id = content.read_material_page(x, y, z);
                    const auto state       = content.read_state_page(x, y, z);
                    const auto identity    = [](const auto& channel) -> const void* {
                        if (channel.coded != nullptr)
                            return channel.coded;
                        return channel.dense.empty() ? nullptr : channel.dense.data();
                    };
                    if (const void* held = identity(color))
                        dense[0].insert(held);
                    if (const void* held = identity(material_id))
                        dense[1].insert(held);
                    if (const void* held = identity(state))
                        dense[2].insert(held);
                }
    };
    for (const auto* root : state_->roots)
        collect(*root->content);
    for (const auto* session : state_->sessions)
        collect(*session->content);
    for (std::size_t i = 0; i < dense.size(); ++i)
        result.unique_dense_pages[i] = dense[i].size();
    return result;
}

}  // namespace vw::content
