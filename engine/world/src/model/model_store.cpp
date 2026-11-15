module vw.world.content;

import std;
import vw.core;
import :model.store;

namespace vw::content {

struct model_version_root {
    std::unique_ptr<voxel_content> content;
    content_revision revision  = 1;
    uint64 references          = 1;
    std::size_t registry_index = 0;
};

struct model_edit_state {
    model_store_state* store = nullptr;
    model_ref ref;
    std::unique_ptr<voxel_content> content;
    bool canceled              = false;
    std::size_t registry_index = 0;
};

struct model_store_slot {
    uint64 generation        = 1;
    model_kind kind          = model_kind::static_asset;
    model_version_root* root = nullptr;
    model_edit_state* writer = nullptr;
    model_identity compatibility;
    uint64 resource_key            = 0;
    model_publication* publication = nullptr;
};

struct prepared_model_edit {
    model_store_slot* slot       = nullptr;
    model_version_root* next     = nullptr;
    model_version_root* previous = nullptr;
    std::array<uint64, 3> copied{};
};

struct model_store_state {
    std::shared_ptr<page_pool> pool = std::make_shared<page_pool>();
    model_store_lifetime* lifetime  = nullptr;
    model_identity_pool owned_identities;
    model_identity_pool* identities = &owned_identities;
    uint64 identity                 = 0;
    std::thread::id controller      = std::this_thread::get_id();
    bool closing                    = false;
    std::vector<model_store_slot> slots;
    std::vector<uint32> free_slots;
    std::vector<model_version_root*> roots;
    std::vector<model_edit_state*> sessions;
    std::vector<prepared_model_edit> prepared;
    model_store_metrics counts;

    auto check_thread() const -> void {
        if (std::this_thread::get_id() != controller) {
            std::terminate();
        }
    }

    [[nodiscard]] auto lookup(
        model_ref ref
    ) -> std::expected<model_store_slot*, model_error> {
        check_thread();
        if (ref.store_identity != identity) {
            return std::unexpected(
                ref.store_identity == 0 ? model_error::invalid_handle : model_error::wrong_store
            );
        }
        if (ref.generation == 0 || ref.slot == std::numeric_limits<uint32>::max()) {
            return std::unexpected(model_error::invalid_handle);
        }
        if (ref.slot >= slots.size()) {
            return std::unexpected(model_error::stale_handle);
        }
        auto& slot = slots[ref.slot];
        if (!slot.root || slot.generation != ref.generation || slot.kind != ref.kind) {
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
        std::unique_ptr<voxel_content> content, content_revision revision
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
    ) -> model_ref {
        uint32 index = 0;
        if (free_slots.empty()) {
            if (slots.size() >= std::numeric_limits<uint32>::max()) {
                std::terminate();
            }
            index = static_cast<uint32>(slots.size());
            slots.emplace_back();
            lifetime->publications.emplace_back();
            slots.back().publication = &lifetime->publications.back();
        } else {
            index = free_slots.back();
            free_slots.pop_back();
        }
        auto& slot         = slots[index];
        slot.kind          = kind;
        slot.compatibility = identities->create();
        static std::atomic<uint64> next_resource_key{1};
        const auto key = next_resource_key.fetch_add(1, std::memory_order_relaxed);
        if (key >= (uint64{1} << 63))
            std::terminate();
        slot.resource_key      = (uint64{1} << 63) | key;
        slot.root              = make_root(std::move(content), 1);
        slot.publication->view = content_read_view{slot.root->content.get(), slot.root->revision};
        slot.publication->identity   = slot.compatibility;
        slot.publication->key        = slot.resource_key;
        slot.publication->generation = slot.generation;
        ++counts.published_models;
        model_ref result;
        result.store_identity = identity;
        result.slot           = index;
        result.generation     = slot.generation;
        result.kind           = kind;
        return result;
    }

    auto remove(
        model_ref ref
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
        slot.publication->view     = {};
        slot.publication->identity = {};
        slot.publication->key      = 0;
        identities->destroy(slot.compatibility);
        slot.compatibility = {};
        auto* root         = std::exchange(slot.root, nullptr);
        --counts.published_models;
        if (slot.generation != std::numeric_limits<uint64>::max()) {
            ++slot.generation;
            free_slots.push_back(ref.slot);
        }
        release(root);
    }
};

namespace {

std::atomic<uint64> next_store_identity{1};

auto valid_extents(
    vec3i size
) -> bool {
    return size.x > 0 && size.y > 0 && size.z > 0 && size.x <= 64 && size.y <= 64 && size.z <= 64;
}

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

model_store::model_store()
    : state_{std::make_unique<model_store_state>()}
    , lifetime_{std::make_shared<model_store_lifetime>()} {
    lifetime_->store = this;
    state_->lifetime = lifetime_.get();
    auto current     = next_store_identity.load(std::memory_order_relaxed);
    for (;;) {
        if (current == std::numeric_limits<uint64>::max()) {
            std::terminate();
        }
        if (next_store_identity.compare_exchange_weak(
                current, current + 1, std::memory_order_relaxed
            )) {
            state_->identity = current;
            break;
        }
    }
}

model_store::model_store(
    model_identity_pool& identities
)
    : model_store{} {
    state_->identities = &identities;
}

model_store::~model_store() {
    state_->check_thread();
    request_shutdown();
    if (!shutdown_ready()) {
        std::terminate();
    }
    lifetime_->store = nullptr;
}

auto model_store::identity() const -> uint64 {
    return state_->identity;
}

auto model_store::create_builder(
    vec3i extents, int32 units
) -> std::expected<model_builder, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    if (!valid_extents(extents))
        return std::unexpected(model_error::invalid_extents);
    if (units <= 0)
        return std::unexpected(model_error::invalid_units);
    return model_builder{
        state_.get(),
        std::make_unique<voxel_content>(*state_->pool, extents.x, extents.y, extents.z, units)
    };
}

auto model_store::create_scope() -> std::expected<resource_scope, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    return resource_scope{state_.get()};
}

auto model_store::publish_static(
    model_builder&& builder, resource_scope& scope
) -> std::expected<static_model_id, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    if (!builder.store_ || !scope.store_)
        return std::unexpected(model_error::invalid_handle);
    if (builder.store_ != state_.get() || scope.store_ != state_.get())
        return std::unexpected(model_error::wrong_store);
    const auto ref = state_->install(std::move(builder.content_), model_kind::static_asset);
    builder.reset_();
    const static_model_id id{ref.store_identity, ref.slot, ref.generation};
    scope.models_.push_back(id);
    return id;
}

auto model_store::create_dynamic(
    model_builder&& builder
) -> std::expected<dynamic_model_owner, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    if (!builder.store_)
        return std::unexpected(model_error::invalid_handle);
    if (builder.store_ != state_.get())
        return std::unexpected(model_error::wrong_store);
    const auto ref = state_->install(std::move(builder.content_), model_kind::dynamic_instance);
    builder.reset_();
    return dynamic_model_owner{state_.get(), {ref.store_identity, ref.slot, ref.generation}};
}

auto model_store::acquire_read(
    model_ref ref
) -> std::expected<model_read_lease, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    auto slot = state_->lookup(ref);
    if (!slot)
        return std::unexpected(slot.error());
    return model_read_lease{state_.get(), (*slot)->root};
}

auto model_store::validate_owner(
    const dynamic_model_owner& owner
) const -> std::expected<void, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    if (!owner.store_)
        return std::unexpected(model_error::invalid_handle);
    if (owner.store_ != state_.get())
        return std::unexpected(model_error::wrong_store);
    auto found = state_->lookup(owner.reference());
    if (!found)
        return std::unexpected(found.error());
    if ((*found)->writer)
        return std::unexpected(model_error::busy_writer);
    return {};
}

auto model_store::read(
    model_ref ref
) const -> std::expected<content_read_view, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    auto found = state_->lookup(ref);
    if (!found)
        return std::unexpected(found.error());
    return content_read_view{(*found)->root->content.get(), (*found)->root->revision};
}

auto model_store::shares_identity_pool(
    const model_identity_pool& identities
) const -> bool {
    state_->check_thread();
    return state_->identities == &identities;
}

auto model_store::compatibility_identity(
    model_ref ref
) const -> model_identity {
    auto found = state_->lookup(ref);
    return found ? (*found)->compatibility : model_identity{};
}

auto model_store::resource_key(
    model_ref ref
) const -> uint64 {
    auto found = state_->lookup(ref);
    return found ? (*found)->resource_key : 0;
}

auto model_store::publication(
    model_ref reference
) const -> model_publication* {
    auto found = state_->lookup(reference);
    return found ? (*found)->publication : nullptr;
}

auto model_store::snapshot_pages() const -> std::shared_ptr<page_pool> {
    state_->check_thread();
    return state_->pool;
}

auto model_store::lifetime() const -> std::shared_ptr<model_store_lifetime> {
    state_->check_thread();
    return lifetime_;
}

auto model_store::begin_edit(
    dynamic_model_owner& owner
) -> std::expected<model_edit_session, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    if (!owner.store_)
        return std::unexpected(model_error::invalid_handle);
    if (owner.store_ != state_.get())
        return std::unexpected(model_error::wrong_store);
    auto found = state_->lookup(owner.reference());
    if (!found)
        return std::unexpected(found.error());
    if ((*found)->writer)
        return std::unexpected(model_error::busy_writer);
    auto edit            = std::make_unique<model_edit_state>();
    edit->store          = state_.get();
    edit->ref            = owner.reference();
    edit->content        = std::make_unique<voxel_content>((*found)->root->content->fork_shared());
    (*found)->writer     = edit.get();
    edit->registry_index = state_->sessions.size();
    state_->sessions.push_back(edit.get());
    ++state_->counts.active_sessions;
    ++state_->counts.forks;
    return model_edit_session{std::move(edit)};
}

auto model_store::commit(
    std::span<model_edit_session> edits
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
        if ((*found)->root->revision == std::numeric_limits<uint64>::max() ||
            (*found)->compatibility.generation == std::numeric_limits<uint32>::max()) {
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
        const auto copied = edit.cow_copied_pages();
        auto* next = state_->make_root(std::move(edit.state_->content), slot.root->revision + 1);
        prepared.push_back({.slot = &slot, .next = next, .previous = slot.root, .copied = copied});
    }
    for (const auto& ready : prepared) {
        auto& slot             = *ready.slot;
        slot.compatibility     = state_->identities->next_generation(slot.compatibility);
        slot.publication->view = content_read_view{ready.next->content.get(), ready.next->revision};
        slot.publication->identity = slot.compatibility;
        slot.root                  = ready.next;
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

auto model_store::fork(
    const model_read_lease& version
) -> std::expected<model_builder, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    if (!version.valid())
        return std::unexpected(model_error::invalid_handle);
    if (version.store_ != state_.get())
        return std::unexpected(model_error::wrong_store);
    ++state_->counts.forks;
    return model_builder{
        state_.get(), std::make_unique<voxel_content>(version.root_->content->fork_shared())
    };
}

auto model_store::restore(
    dynamic_model_owner& owner, const model_read_lease& version
) -> std::expected<content_revision, model_error> {
    const auto allowed = validate_owner(owner);
    if (!allowed)
        return std::unexpected(allowed.error());
    auto content = fork(version);
    if (!content)
        return std::unexpected(content.error());
    return restore(owner, std::move(*content));
}

auto model_store::restore(
    dynamic_model_owner& owner, model_builder&& content
) -> std::expected<content_revision, model_error> {
    const auto allowed = validate_owner(owner);
    if (!allowed)
        return std::unexpected(allowed.error());
    if (!content.valid())
        return std::unexpected(model_error::invalid_handle);
    if (content.store_ != state_.get())
        return std::unexpected(model_error::wrong_store);
    auto& slot = **state_->lookup(owner.reference());
    if (content.content_->size() != slot.root->content->size())
        return std::unexpected(model_error::invalid_extents);
    if (content.content_->world_units_per_voxel() != slot.root->content->world_units_per_voxel())
        return std::unexpected(model_error::invalid_units);
    if (slot.root->revision == std::numeric_limits<uint64>::max() ||
        slot.compatibility.generation == std::numeric_limits<uint32>::max())
        std::terminate();
    const auto revision = slot.root->revision + 1;
    auto* next          = state_->make_root(std::move(content.content_), revision);
    content.reset_();
    slot.compatibility         = state_->identities->next_generation(slot.compatibility);
    slot.publication->view     = content_read_view{next->content.get(), revision};
    slot.publication->identity = slot.compatibility;
    auto* previous             = std::exchange(slot.root, next);
    state_->release(previous);
    ++state_->counts.commits;
    return revision;
}

auto model_store::clone(
    model_ref ref
) -> std::expected<model_builder, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    auto found = state_->lookup(ref);
    if (!found)
        return std::unexpected(found.error());
    const auto& source = *(*found)->root->content;
    auto result        = create_builder(source.size(), source.world_units_per_voxel());
    result->content_->clone_pages_from(source);
    result->content_->set_pivot(source.pivot());
    ++state_->counts.deep_clones;
    return result;
}

auto model_store::resize_copy(
    model_ref ref, vec3i extents, vec3i offset
) -> std::expected<model_builder, model_error> {
    state_->check_thread();
    if (state_->closing)
        return std::unexpected(model_error::closing);
    if (!valid_extents(extents))
        return std::unexpected(model_error::invalid_extents);
    auto found = state_->lookup(ref);
    if (!found)
        return std::unexpected(found.error());
    const auto& source = *(*found)->root->content;
    const auto size    = source.size();
    for (int32 z = 0; z < size.z; ++z)
        for (int32 y = 0; y < size.y; ++y)
            for (int32 x = 0; x < size.x; ++x) {
                const int64 dx = static_cast<int64>(x) + offset.x;
                const int64 dy = static_cast<int64>(y) + offset.y;
                const int64 dz = static_cast<int64>(z) + offset.z;
                if (dx < 0 || dy < 0 || dz < 0 || dx >= extents.x || dy >= extents.y ||
                    dz >= extents.z) {
                    if (source.get_matter(x, y, z) != matter{} ||
                        source.get_state(x, y, z) != voxel_state{}) {
                        return std::unexpected(model_error::data_loss);
                    }
                }
            }
    auto result      = create_builder(extents, source.world_units_per_voxel());
    const auto pivot = source.pivot() +
        vec3f{
            static_cast<float32>(offset.x),
            static_cast<float32>(offset.y),
            static_cast<float32>(offset.z)
        };
    if (!finite(pivot))
        return std::unexpected(model_error::invalid_pivot);
    result->content_->set_pivot(pivot);
    for (int32 z = 0; z < size.z; ++z)
        for (int32 y = 0; y < size.y; ++y)
            for (int32 x = 0; x < size.x; ++x) {
                const int64 dx = static_cast<int64>(x) + offset.x;
                const int64 dy = static_cast<int64>(y) + offset.y;
                const int64 dz = static_cast<int64>(z) + offset.z;
                if (dx >= 0 && dy >= 0 && dz >= 0 && dx < extents.x && dy < extents.y &&
                    dz < extents.z) {
                    const vec3i to{
                        static_cast<int32>(dx), static_cast<int32>(dy), static_cast<int32>(dz)
                    };
                    result->content_->set_voxel(to, source.get_matter(x, y, z));
                    result->content_->set_state(to, source.get_state(x, y, z));
                }
            }
    return result;
}

auto model_store::request_shutdown() -> void {
    state_->check_thread();
    if (std::exchange(state_->closing, true))
        return;
    for (uint32 i = 0; i < state_->slots.size(); ++i) {
        const auto& slot = state_->slots[i];
        model_ref ref;
        ref.store_identity = state_->identity;
        ref.slot           = i;
        ref.generation     = slot.generation;
        ref.kind           = slot.kind;
        state_->remove(ref);
    }
}

auto model_store::shutdown_ready() const -> bool {
    state_->check_thread();
    const auto& c = state_->counts;
    return state_->closing && c.active_leases == 0 && c.active_sessions == 0 &&
        c.active_builders == 0 && c.active_handles == 0;
}

model_builder::model_builder(
    model_store_state* store, std::unique_ptr<voxel_content> content
)
    : store_{store}, content_{std::move(content)} {
    ++store_->counts.active_builders;
}
model_builder::~model_builder() {
    reset_();
}
model_builder::model_builder(
    model_builder&& other
) noexcept
    : store_{std::exchange(other.store_, nullptr)}, content_{std::move(other.content_)} {
    if (store_)
        store_->check_thread();
}
auto model_builder::operator=(
    model_builder&& other
) noexcept -> model_builder& {
    if (this != &other) {
        reset_();
        if (other.store_)
            other.store_->check_thread();
        store_   = std::exchange(other.store_, nullptr);
        content_ = std::move(other.content_);
    }
    return *this;
}
auto model_builder::reset_() -> void {
    if (store_) {
        store_->check_thread();
        content_.reset();
        --store_->counts.active_builders;
        store_ = nullptr;
    }
}
auto model_builder::set_voxel(
    vec3i position, matter value
) -> std::expected<void, model_error> {
    if (!content_)
        return std::unexpected(model_error::invalid_handle);
    if (!inside(*content_, position))
        return std::unexpected(model_error::invalid_position);
    content_->set_voxel(position, value);
    return {};
}
auto model_builder::set_state(
    vec3i position, voxel_state value
) -> std::expected<void, model_error> {
    if (!content_)
        return std::unexpected(model_error::invalid_handle);
    if (!inside(*content_, position))
        return std::unexpected(model_error::invalid_position);
    content_->set_state(position, value);
    return {};
}
auto model_builder::set_pivot(
    vec3f pivot
) -> std::expected<void, model_error> {
    if (!content_)
        return std::unexpected(model_error::invalid_handle);
    if (!finite(pivot))
        return std::unexpected(model_error::invalid_pivot);
    content_->set_pivot(pivot);
    return {};
}
auto model_builder::fill(
    matter value
) -> std::expected<void, model_error> {
    if (!content_)
        return std::unexpected(model_error::invalid_handle);
    content_->fill(value);
    return {};
}

resource_scope::resource_scope(
    model_store_state* store
)
    : store_{store} {
    ++store_->counts.active_handles;
}
resource_scope::~resource_scope() {
    reset();
}
resource_scope::resource_scope(
    resource_scope&& other
) noexcept
    : store_{std::exchange(other.store_, nullptr)}, models_{std::move(other.models_)} {
    if (store_)
        store_->check_thread();
}
auto resource_scope::operator=(
    resource_scope&& other
) noexcept -> resource_scope& {
    if (this != &other) {
        reset();
        if (other.store_)
            other.store_->check_thread();
        store_  = std::exchange(other.store_, nullptr);
        models_ = std::move(other.models_);
    }
    return *this;
}
auto resource_scope::reset() -> void {
    if (!store_)
        return;
    store_->check_thread();
    for (const auto id : models_)
        store_->remove(model_ref{id});
    models_.clear();
    --store_->counts.active_handles;
    store_ = nullptr;
}

dynamic_model_owner::dynamic_model_owner(
    model_store_state* store, dynamic_model_id id
)
    : store_{store}, id_{id} {
    ++store_->counts.active_handles;
}
dynamic_model_owner::~dynamic_model_owner() {
    reset();
}
dynamic_model_owner::dynamic_model_owner(
    dynamic_model_owner&& other
) noexcept
    : store_{std::exchange(other.store_, nullptr)}, id_{std::exchange(other.id_, {})} {
    if (store_)
        store_->check_thread();
}
auto dynamic_model_owner::operator=(
    dynamic_model_owner&& other
) noexcept -> dynamic_model_owner& {
    if (this != &other) {
        reset();
        if (other.store_)
            other.store_->check_thread();
        store_ = std::exchange(other.store_, nullptr);
        id_    = std::exchange(other.id_, {});
    }
    return *this;
}
auto dynamic_model_owner::reset() -> void {
    if (!store_)
        return;
    store_->check_thread();
    store_->remove(reference());
    --store_->counts.active_handles;
    store_ = nullptr;
    id_    = {};
}

model_read_lease::model_read_lease(
    model_store_state* store, model_version_root* root
)
    : store_{store}, root_{root} {
    store_->retain(root_);
    ++store_->counts.active_leases;
}
model_read_lease::~model_read_lease() {
    reset();
}
model_read_lease::model_read_lease(
    model_read_lease&& other
) noexcept
    : store_{std::exchange(other.store_, nullptr)}, root_{std::exchange(other.root_, nullptr)} {
    if (store_)
        store_->check_thread();
}
auto model_read_lease::operator=(
    model_read_lease&& other
) noexcept -> model_read_lease& {
    if (this != &other) {
        reset();
        if (other.store_)
            other.store_->check_thread();
        store_ = std::exchange(other.store_, nullptr);
        root_  = std::exchange(other.root_, nullptr);
    }
    return *this;
}
auto model_read_lease::view() const -> content_read_view {
    if (!store_)
        std::terminate();
    store_->check_thread();
    return content_read_view{root_->content.get(), root_->revision};
}
auto model_read_lease::retain() const -> std::expected<model_read_lease, model_error> {
    if (!valid())
        return std::unexpected(model_error::invalid_handle);
    store_->check_thread();
    if (store_->closing)
        return std::unexpected(model_error::closing);
    return model_read_lease{store_, root_};
}
auto model_read_lease::reset() -> void {
    if (!store_)
        return;
    store_->check_thread();
    store_->release(root_);
    --store_->counts.active_leases;
    store_ = nullptr;
    root_  = nullptr;
}

model_edit_session::model_edit_session() = default;

model_edit_session::model_edit_session(
    std::unique_ptr<model_edit_state> state
)
    : state_{std::move(state)} {}
model_edit_session::~model_edit_session() {
    abort();
}
model_edit_session::model_edit_session(
    model_edit_session&& other
) noexcept
    : state_{std::move(other.state_)} {
    if (state_)
        state_->store->check_thread();
}
auto model_edit_session::operator=(
    model_edit_session&& other
) noexcept -> model_edit_session& {
    if (this != &other) {
        abort();
        if (other.state_)
            other.state_->store->check_thread();
        state_ = std::move(other.state_);
    }
    return *this;
}
auto model_edit_session::set_voxel(
    vec3i position, matter value
) -> std::expected<void, model_error> {
    if (auto error = edit_error(state_.get()))
        return std::unexpected(*error);
    if (!inside(*state_->content, position))
        return std::unexpected(model_error::invalid_position);
    state_->content->set_voxel(position, value);
    return {};
}
auto model_edit_session::fill_page(
    vec3i page, matter value
) -> std::expected<void, model_error> {
    if (auto error = edit_error(state_.get()))
        return std::unexpected(*error);
    if (page.x < 0 || page.y < 0 || page.z < 0 || page.x >= state_->content->pages_x() ||
        page.y >= state_->content->pages_y() || page.z >= state_->content->pages_z())
        return std::unexpected(model_error::invalid_position);
    state_->content->fill_page_raw_(page.x, page.y, page.z, value);
    return {};
}

auto model_edit_session::set_state(
    vec3i position, voxel_state value
) -> std::expected<void, model_error> {
    if (auto error = edit_error(state_.get()))
        return std::unexpected(*error);
    if (!inside(*state_->content, position))
        return std::unexpected(model_error::invalid_position);
    state_->content->set_state(position, value);
    return {};
}
auto model_edit_session::set_pivot(
    vec3f pivot
) -> std::expected<void, model_error> {
    if (auto error = edit_error(state_.get()))
        return std::unexpected(*error);
    if (!finite(pivot))
        return std::unexpected(model_error::invalid_pivot);
    state_->content->set_pivot(pivot);
    return {};
}
auto model_edit_session::fill(
    matter value
) -> std::expected<void, model_error> {
    if (auto error = edit_error(state_.get()))
        return std::unexpected(*error);
    state_->content->fill(value);
    return {};
}
auto model_edit_session::read() const -> content_read_view {
    if (edit_error(state_.get())) {
        return {};
    }
    return {state_->content.get(), 0};
}
auto model_edit_session::cow_copied_pages() const -> std::array<uint64, 3> {
    if (!state_)
        return {};
    state_->store->check_thread();
    const auto copies = state_->content->copy_counts();
    return {copies.color, copies.material, copies.state};
}
auto model_edit_session::commit() -> std::expected<content_revision, model_error> {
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
    if (slot.compatibility.generation == std::numeric_limits<uint32>::max())
        std::terminate();
    const auto revision = slot.root->revision + 1;
    const auto copied   = cow_copied_pages();
    for (std::size_t i = 0; i < copied.size(); ++i)
        store.counts.copied_pages[i] += copied[i];
    auto* next                 = store.make_root(std::move(state_->content), revision);
    slot.compatibility         = store.identities->next_generation(slot.compatibility);
    slot.publication->view     = content_read_view{next->content.get(), next->revision};
    slot.publication->identity = slot.compatibility;
    auto* previous             = std::exchange(slot.root, next);
    store.release(previous);
    ++store.counts.commits;
    abort();
    return revision;
}
auto model_edit_session::abort() -> void {
    if (!state_)
        return;
    auto& store = *state_->store;
    store.check_thread();
    if (state_->content) {
        const auto copied = cow_copied_pages();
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
}

auto model_store::metrics() const -> model_store_metrics {
    state_->check_thread();
    auto result                       = state_->counts;
    result.color_pool_allocated_bytes = state_->pool->allocated_bytes();
    result.color_pool_metadata_bytes  = state_->pool->metadata_bytes();
    result.slot_metadata_bytes = sizeof(model_store_state) - sizeof(std::shared_ptr<page_pool>) +
        sizeof(model_store_lifetime) + lifetime_->publications.size() * sizeof(model_publication) +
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
                    const auto color    = content.read_color_page(x, y, z);
                    const auto material = content.read_material_page(x, y, z);
                    const auto state    = content.read_state_page(x, y, z);
                    if (!color.dense.empty())
                        dense[0].insert(color.dense.data());
                    if (!material.dense.empty())
                        dense[1].insert(material.dense.data());
                    if (!state.dense.empty())
                        dense[2].insert(state.dense.data());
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
