module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {
namespace {

auto model_pointer_hash(
    uint64 key
) -> std::size_t {
    key = (key ^ (key >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    key = (key ^ (key >> 27U)) * 0x94D049BB133111EBULL;
    return static_cast<std::size_t>(key ^ (key >> 31U));
}

auto transformed_bounds(
    const spatial::aabb& local,
    const mat4f& matrix,
    const vec3f& pivot,
    spatial::aabb* raw = nullptr
) -> spatial::aabb {
    const vec3f center   = matrix * ((local.min + local.max) * 0.5F - pivot);
    const vec3f half     = (local.max - local.min) * 0.5F;
    const float32 margin = math::length(vec3f{matrix[0, 0], matrix[1, 0], matrix[2, 0]});
    const vec3f reach{
        std::abs(matrix[0, 0]) * half.x + std::abs(matrix[0, 1]) * half.y +
            std::abs(matrix[0, 2]) * half.z,
        std::abs(matrix[1, 0]) * half.x + std::abs(matrix[1, 1]) * half.y +
            std::abs(matrix[1, 2]) * half.z,
        std::abs(matrix[2, 0]) * half.x + std::abs(matrix[2, 1]) * half.y +
            std::abs(matrix[2, 2]) * half.z,
    };
    if (raw != nullptr) {
        *raw = {center - reach, center + reach};
    }
    const vec3f padded_reach = reach + vec3f{margin};
    return {center - padded_reach, center + padded_reach};
}

}  // namespace

model_system::model_system(
    world& w
)
    : world_(&w)
    , store_{w.resource<::vw::content::model_registry>().get_identity_pool()}
    , scope_{store_.create_scope().value()} {
    auto& reg              = w.registry();
    const uint32 bounds_id = component_id_of<model_bounds_component>();
    reg.add_change_dep(component_id_of<model_component>(), bounds_id);
    reg.add_change_dep(component_id_of<world_grid_component>(), component_id_of<model_component>());
    reg.watch<world_grid_component>();
    w.watch_edits<model_component>({
        .owner  = this,
        .invoke = +[](void* self, entity ent) { static_cast<model_system*>(self)->edited_(ent); },
    });
}

auto model_system::read(
    entity ent
) const -> ::vw::content::content_read_view {
    const auto* held = world_->registry().try_get<model_component>(ent);
    return held ? held->read() : ::vw::content::content_read_view{};
}
auto model_system::resource(
    entity ent
) const -> ::vw::content::model_resource {
    const auto* held = world_->registry().try_get<model_component>(ent);
    return held ? held->resource : ::vw::content::model_resource{};
}
auto model_system::reference(
    entity ent
) const -> ::vw::content::model_ref {
    const auto* held = world_->registry().try_get<model_component>(ent);
    return held ? held->reference() : ::vw::content::model_ref{};
}

auto model_system::publish_static(
    ::vw::content::model_builder&& builder
) -> std::expected<::vw::content::model_resource, ::vw::content::model_error> {
    const auto published = store_.publish_static(std::move(builder), scope_);
    if (!published) {
        return std::unexpected(published.error());
    }
    return ::vw::content::resource_from(store_, *published);
}

auto model_system::bind(
    entity ent, ::vw::content::model_resource resource
) -> std::expected<void, ::vw::content::model_error> {
    return replace_(ent, std::move(resource));
}

auto model_system::bind(
    entity ent, ::vw::content::model_resource resource, const ::vw::content::asset_ref& source
) -> std::expected<void, ::vw::content::model_error> {
    auto replaced = replace_(ent, std::move(resource));
    if (replaced) {
        world_->edit<model_component>(ent).source = source;
    }
    return replaced;
}

auto model_system::assign_static(
    entity ent, ::vw::content::model_resource resource, const ::vw::content::asset_ref& source
) -> std::expected<void, ::vw::content::model_error> {
    if (!resource.managed() ||
        resource.reference().kind != ::vw::content::model_kind::static_asset) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    return bind(ent, std::move(resource), source);
}

auto model_system::capture(
    entity ent
) const -> std::expected<::vw::content::model_read_lease, ::vw::content::model_error> {
    const auto* held = world_->registry().try_get<model_component>(ent);
    if (held == nullptr || !held->resource || !held->resource.managed()) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    return held->resource.store()->acquire_read(held->reference());
}

auto model_system::assign_copy(
    entity ent,
    const ::vw::content::model_resource& resource,
    const ::vw::content::asset_ref& source
) -> std::expected<void, ::vw::content::model_error> {
    if (!resource) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    const auto allowed = validate_replacement_(ent);
    if (!allowed) {
        return allowed;
    }
    auto content = ::vw::content::copy_model_content(store_, resource.read());
    if (!content) {
        return std::unexpected(content.error());
    }
    return publish_content_(ent, std::move(*content), source, false);
}

auto model_system::replace_content(
    entity ent, ::vw::content::content_read_view content
) -> std::expected<void, ::vw::content::model_error> {
    const auto allowed = validate_replacement_(ent);
    if (!allowed) {
        return allowed;
    }
    const auto* held  = world_->registry().try_get<model_component>(ent);
    const auto source = held ? held->source : ::vw::content::asset_ref{};
    auto copied       = ::vw::content::copy_model_content(store_, content);
    if (!copied) {
        return std::unexpected(copied.error());
    }
    return publish_content_(ent, std::move(*copied), source, true);
}

auto model_system::restore(
    entity ent, const ::vw::content::model_read_lease& version
) -> std::expected<void, ::vw::content::model_error> {
    const auto* held  = world_->registry().try_get<model_component>(ent);
    const auto source = held ? held->source : ::vw::content::asset_ref{};
    return restore(ent, version, source);
}

auto model_system::restore(
    entity ent,
    const ::vw::content::model_read_lease& version,
    const ::vw::content::asset_ref& source
) -> std::expected<void, ::vw::content::model_error> {
    const auto allowed = validate_replacement_(ent);
    if (!allowed) {
        return allowed;
    }
    if (!version.valid()) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    auto content = store_.fork(version);
    if (!content && content.error() == ::vw::content::model_error::wrong_store) {
        content = ::vw::content::copy_model_content(store_, version.view());
    }
    if (!content) {
        return std::unexpected(content.error());
    }
    return publish_content_(ent, std::move(*content), source, true);
}

auto model_system::publish_content_(
    entity ent,
    ::vw::content::model_builder&& content,
    const ::vw::content::asset_ref& source,
    bool preserve_owner
) -> std::expected<void, ::vw::content::model_error> {
    const auto allowed = validate_replacement_(ent);
    if (!allowed) {
        return allowed;
    }
    if (auto* owned = owner_(ent); preserve_owner && owned != nullptr && owned->store == &store_) {
        const auto* held = world_->registry().try_get<model_component>(ent);
        if (held != nullptr && held->reference() == owned->owner.reference()) {
            static_cast<void>(world_->edit<model_component>(ent));
            const auto restored = store_.restore(owned->owner, std::move(content));
            if (restored) {
                world_->edit<model_component>(ent).source = source;
                return {};
            }
            if (restored.error() != ::vw::content::model_error::invalid_extents &&
                restored.error() != ::vw::content::model_error::invalid_units) {
                return std::unexpected(restored.error());
            }
        }
    }
    auto owner = store_.create_dynamic(std::move(content));
    if (!owner) {
        return std::unexpected(owner.error());
    }
    return adopt(ent, store_, std::move(*owner), source);
}

auto model_system::validate_replacement_(
    entity ent
) const -> std::expected<void, ::vw::content::model_error> {
    if (!world_->registry().alive(ent)) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    if (const auto* owned = owner_(ent)) {
        return owned->store->validate_owner(owned->owner);
    }
    return {};
}

auto model_system::replace_(
    entity ent, ::vw::content::model_resource resource
) -> std::expected<void, ::vw::content::model_error> {
    if (resource.managed() &&
        resource.reference().kind == ::vw::content::model_kind::dynamic_instance) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    if (resource.managed() && !resource.valid()) {
        return std::unexpected(::vw::content::model_error::stale_handle);
    }
    if (resource.managed() &&
        !resource.store()->shares_identity_pool(
            world_->resource<::vw::content::model_registry>().get_identity_pool()
        )) {
        return std::unexpected(::vw::content::model_error::wrong_store);
    }
    const auto allowed = validate_replacement_(ent);
    if (!allowed) {
        return allowed;
    }
    if (!world_->registry().has<model_component>(ent)) {
        world_->modify(ent).with<model_component>();
    }
    auto& held = world_->edit<model_component>(ent);
    release_owner_(ent);
    held.resource = std::move(resource);
    return {};
}

auto model_system::adopt(
    entity ent,
    ::vw::content::model_store& store,
    ::vw::content::dynamic_model_owner&& owner,
    const ::vw::content::asset_ref& source
) -> std::expected<void, ::vw::content::model_error> {
    return adopt_(ent, store, std::move(owner), source, true);
}

auto model_system::adopt_(
    entity ent,
    ::vw::content::model_store& store,
    ::vw::content::dynamic_model_owner&& owner,
    const ::vw::content::asset_ref& source,
    bool mark_edit
) -> std::expected<void, ::vw::content::model_error> {
    const auto transferable = store.validate_owner(owner);
    if (!transferable) {
        return transferable;
    }
    if (!store.shares_identity_pool(
            world_->resource<::vw::content::model_registry>().get_identity_pool()
        )) {
        return std::unexpected(::vw::content::model_error::wrong_store);
    }
    const auto allowed = validate_replacement_(ent);
    if (!allowed) {
        return allowed;
    }
    auto borrowed = ::vw::content::resource_from(store, owner.reference());
    if (!borrowed) {
        return std::unexpected(borrowed.error());
    }
    if (ent.index >= owner_slots_.size()) {
        owner_slots_.resize(static_cast<std::size_t>(ent.index) + 1, 0);
    }
    if (!world_->registry().has<model_component>(ent)) {
        world_->modify(ent).with<model_component>();
    }
    auto& held = mark_edit ?
        world_->edit<model_component>(ent) :
        world_->registry().get<model_component>(ent);
    release_owner_(ent);
    owners_.push_back({.ent = ent, .store = &store, .owner = std::move(owner)});
    owner_slots_[ent.index] = static_cast<uint32>(owners_.size());
    held.resource           = std::move(*borrowed);
    held.source             = source;
    return {};
}

auto model_system::owner_(
    entity ent
) -> owned_model* {
    if (ent.index >= owner_slots_.size() || owner_slots_[ent.index] == 0) {
        return nullptr;
    }
    auto& owned = owners_[owner_slots_[ent.index] - 1];
    return owned.ent == ent ? &owned : nullptr;
}

auto model_system::owner_(
    entity ent
) const -> const owned_model* {
    if (ent.index >= owner_slots_.size() || owner_slots_[ent.index] == 0) {
        return nullptr;
    }
    const auto& owned = owners_[owner_slots_[ent.index] - 1];
    return owned.ent == ent ? &owned : nullptr;
}

auto model_system::release_owner_(
    entity ent
) -> void {
    if (owner_(ent) == nullptr) {
        return;
    }
    const uint32 slot = owner_slots_[ent.index] - 1;
    if (slot != owners_.size() - 1) {
        owners_[slot]                         = std::move(owners_.back());
        owner_slots_[owners_[slot].ent.index] = slot + 1;
    }
    owners_.pop_back();
    owner_slots_[ent.index] = 0;
}

auto model_system::remove(
    entity ent
) -> void {
    if (world_->registry().dormant(ent)) {
        return;
    }
    world_->modify(ent).without<model_component>();
}

auto model_system::suspend_(
    std::span<const entity> members
) -> void {
    std::vector<entity> sorted{members.begin(), members.end()};
    std::ranges::sort(sorted, [](entity left, entity right) { return left < right; });
    for (const entity ent : members) {
        unbind_user_(ent);
        if (ent.index < seen_stamps_.size()) {
            seen_stamps_[ent.index] = 0;
        }
    }
    std::erase_if(seen_, [&](const seen_model& seen) {
        return std::binary_search(sorted.begin(), sorted.end(), seen.ent);
    });
}

auto model_system::resume_(
    std::span<const entity> members
) -> void {
    auto& reg = world_->registry();
    for (const entity ent : members) {
        if (const auto* model = reg.try_get<model_component>(ent)) {
            bind_user_(ent, *model);
            reg.request_change<model_component>(ent);
            reg.request_change<model_bounds_component>(ent);
        }
    }
    refresh_bounds();
}

auto model_system::begin_edit_(
    entity ent
) -> std::expected<::vw::content::model_edit_access, ::vw::content::model_error> {
    const auto* held = world_->registry().try_get<model_component>(ent);
    if (held == nullptr || !held->has_model()) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    if (!held->resource.managed()) {
        return world_->edit<model_component>(ent).resource.edit();
    }
    if (held->reference().kind == ::vw::content::model_kind::static_asset) {
        return std::unexpected(::vw::content::model_error::immutable_model);
    }
    auto* owned = owner_(ent);
    if (owned == nullptr || owned->owner.reference() != held->reference()) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    auto access = ::vw::content::edit_model_resource(*owned->store, owned->owner);
    if (access) {
        static_cast<void>(world_->edit<model_component>(ent));
    }
    return access;
}

auto model_system::begin_transaction_edit(
    entity ent
) -> std::expected<::vw::content::model_edit_session, ::vw::content::model_error> {
    const auto* held = world_->registry().try_get<model_component>(ent);
    if (held == nullptr || !held->has_model() || !held->resource.managed()) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    if (held->reference().kind != ::vw::content::model_kind::dynamic_instance) {
        return std::unexpected(::vw::content::model_error::immutable_model);
    }
    auto* owned = owner_(ent);
    if (owned == nullptr || owned->owner.reference() != held->reference() ||
        owned->store != &store_) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    auto session = store_.begin_edit(owned->owner);
    if (session) {
        static_cast<void>(world_->edit<model_component>(ent));
    }
    return session;
}

auto model_system::edited_(
    entity ent
) -> void {
    if (ent.index >= seen_stamps_.size()) {
        seen_stamps_.resize(static_cast<std::size_t>(ent.index) + 1, 0);
    }
    if (seen_stamps_[ent.index] == stamp_) {
        return;
    }
    const auto* held = world_->registry().try_get<model_component>(ent);
    if (held == nullptr) {
        return;
    }
    seen_stamps_[ent.index] = stamp_;
    seen_.push_back({
        .ent      = ent,
        .key      = held->resource.key(),
        .identity = held->has_model() ? held->resource.identity() : ::vw::content::model_identity{},
        .pivot    = held->get_pivot(),
        .size     = held->has_model() ? held->size() : vec3i{},
        .visible  = held->visible,
    });
}

template <typename C>
    requires(
        std::same_as<C, model_component> || std::same_as<C, transform_component> ||
        std::same_as<C, world_grid_component>
    )
auto model_system::on_add(
    entity e
) -> void {
    auto& reg = world_->registry();
    if constexpr (std::same_as<C, world_grid_component>) {
        reg.request_change<world_grid_component>(e);
    } else {
        if constexpr (std::same_as<C, model_component>) {
            auto& added = reg.get<model_component>(e);
            if (added.resource.managed() &&
                added.reference().kind == ::vw::content::model_kind::dynamic_instance &&
                (owner_(e) == nullptr || owner_(e)->owner.reference() != added.reference())) {
                added.resource = {};
            }
            if (const auto* owned = owner_(e);
                owned != nullptr && owned->owner.reference() != added.reference()) {
                release_owner_(e);
            }
            reg.add(e, model_bounds_component{});
            bind_user_(e, reg.get<model_component>(e));
            reg.request_change<model_component>(e);
        }
        if (reg.has<model_bounds_component>(e)) {
            reg.request_change<model_bounds_component>(e);
        }
    }
}

template <typename C>
    requires(
        std::same_as<C, model_component> || std::same_as<C, transform_component> ||
        std::same_as<C, world_grid_component>
    )
auto model_system::on_remove(
    entity e
) -> void {
    auto& reg = world_->registry();
    if constexpr (std::same_as<C, world_grid_component>) {
        reg.request_change<world_grid_component>(e);
    } else {
        if constexpr (std::same_as<C, model_component>) {
            release_owner_(e);
            unbind_user_(e);
            if (e.index < seen_stamps_.size()) {
                seen_stamps_[e.index] = 0;
            }
            reg.remove<model_bounds_component>(e);
            reg.request_change<model_component>(e);
        } else if (auto* bounds = reg.try_get<model_bounds_component>(e)) {
            bounds->valid           = false;
            bounds->raw_tick_bounds = {};
            bounds->tick_bounds     = {};
            bounds->shown_bounds    = {};
            ++bounds->revision;
            reg.request_change<model_bounds_component>(e);
        }
        reg.notify_changed<model_bounds_component>(e);
    }
}

auto model_system::flash(
    entity e, color_id color, float32 strength
) -> void {
    const auto level = static_cast<uint8>(std::lround(math::clamp(strength, 0.0f, 1.0f) * 255.0f));
    auto* state      = world_->registry().try_get<flash_component>(e);
    if (state == nullptr) {
        if (level == 0) {
            return;
        }
        world_->modify(e).with<flash_component>();
        state = world_->registry().try_get<flash_component>(e);
    }
    if (state->level == level && (level == 0 || state->color == color)) {
        return;
    }
    state->color = color;
    state->level = level;
    world_->registry().request_change<transform_component>(e);
}

auto model_system::update(
    float32
) -> void {
    refresh_bounds();
}

auto model_system::refresh_bounds() -> void {
    settle_edits();
    auto& reg = world_->registry();
    if (std::ranges::any_of(reg.requested<transform_component>(), [&](entity ent) {
            return reg.has<model_bounds_component>(ent);
        })) {
        world_->system<transform_system>().show(0.0F);
    }
    for (const entity ent : reg.requested<world_grid_component>()) {
        reg.notify_changed<world_grid_component>(ent);
    }
    reg.clear_requested<world_grid_component>();
    auto& requested = reg.requested<model_component>();
    for (auto ent : requested) {
        if (const auto* model = reg.try_get<model_component>(ent)) {
            bind_user_(ent, *model);
        }
        reg.notify_changed<model_component>(ent);
    }
    reg.clear_requested<model_component>();
    update_bounds_();
}

auto model_system::show(
    float32
) -> void {
    refresh_bounds();
}

auto model_system::update_bounds_() -> void {
    auto& reg = world_->registry();
    for (const entity ent : reg.requested<model_bounds_component>()) {
        auto* bounds = reg.try_get<model_bounds_component>(ent);
        if (bounds == nullptr) {
            continue;
        }
        const auto* model  = reg.try_get<model_component>(ent);
        const auto* placed = reg.try_get<world_transform_component>(ent);
        bounds->valid =
            model != nullptr && model->has_model() && model->visible && placed != nullptr;
        if (bounds->valid) {
            const vec3i size     = model->size();
            bounds->local_bounds = {
                {},
                {static_cast<float32>(size.x),
                 static_cast<float32>(size.y),
                 static_cast<float32>(size.z)}
            };
            const vec3f pivot   = model->get_pivot();
            bounds->tick_bounds = transformed_bounds(
                bounds->local_bounds, placed->world, pivot, &bounds->raw_tick_bounds
            );
            const auto& shown    = shown_matrix_of(*world_, ent);
            bounds->shown_bounds = &shown == &placed->world ?
                bounds->tick_bounds :
                transformed_bounds(bounds->local_bounds, shown, pivot);
        } else {
            bounds->local_bounds    = {};
            bounds->raw_tick_bounds = {};
            bounds->tick_bounds     = {};
            bounds->shown_bounds    = {};
        }
        ++bounds->revision;
        reg.notify_changed<model_bounds_component>(ent);
    }
    reg.clear_requested<model_bounds_component>();
}

auto model_system::settle_edits() -> void {
    auto& reg = world_->registry();
    for (const seen_model& was : seen_) {
        auto* held = reg.try_get<model_component>(was.ent);
        if (held != nullptr && held->resource.managed() &&
            held->reference().kind == ::vw::content::model_kind::dynamic_instance &&
            (owner_(was.ent) == nullptr ||
             owner_(was.ent)->owner.reference() != held->reference())) {
            held->resource = {};
        }
        if (held != nullptr && held->resource.key() != was.key) {
            if (const auto* owned = owner_(was.ent);
                owned != nullptr && owned->owner.reference() != held->reference()) {
                release_owner_(was.ent);
            }
            bind_user_(was.ent, *held);
        }
    }
    for (const seen_model& was : seen_) {
        const auto* held = reg.try_get<model_component>(was.ent);
        if (held == nullptr) {
            continue;
        }
        const auto identity =
            held->has_model() ? held->resource.identity() : ::vw::content::model_identity{};
        const vec3i size = held->has_model() ? held->size() : vec3i{};
        if (!held->resource.managed() && held->resource.key() == was.key && was.key != 0 &&
            (identity != was.identity || size != was.size || held->get_pivot() != was.pivot)) {
            invalidate_users_(was.ent, was.key);
        }
        bind_user_(was.ent, *held);
        if (!held->resource.managed() && held->resource.key() != was.key && held->has_model()) {
            invalidate_users_(was.ent, held->resource.key());
        }
        if (held->resource.key() != was.key || identity != was.identity || size != was.size) {
            reg.request_change<model_component>(was.ent);
        } else if (held->visible != was.visible || held->get_pivot() != was.pivot) {
            if (held->visible && !was.visible) {
                reg.request_change<model_component>(was.ent);
            }
            reg.request_change<transform_component>(was.ent);
            reg.request_change<model_bounds_component>(was.ent);
        }
    }
    seen_.clear();
    ++stamp_;
}

auto model_system::bind_user_(
    entity ent, const model_component& model
) -> void {
    if (!model.has_model() || model.resource.managed()) {
        unbind_user_(ent);
        return;
    }
    if (ent.index >= users_.size()) {
        users_.resize(static_cast<std::size_t>(ent.index) + 1);
    }
    const auto& prior = users_[ent.index];
    if (prior.ent == ent && prior.key == model.resource.key()) {
        return;
    }
    unbind_user_(prior.ent);
    const uint32 bucket = make_bucket_(model.resource.key());
    auto& bucket_users  = model_users_[bucket].entities;
    users_[ent.index]   = {
          .ent    = ent,
          .key    = model.resource.key(),
          .bucket = bucket,
          .slot   = static_cast<uint32>(bucket_users.size())
    };
    bucket_users.push_back(ent);
}

auto model_system::unbind_user_(
    entity ent
) -> void {
    if (ent.index >= users_.size()) {
        return;
    }
    auto& user = users_[ent.index];
    if (user.ent != ent || user.bucket == ::vw::content::model_identity::invalid_index) {
        return;
    }
    const uint32 bucket_index = user.bucket;
    auto& bucket              = model_users_[bucket_index].entities;
    const entity moved        = bucket.back();
    bucket[user.slot]         = moved;
    users_[moved.index].slot  = user.slot;
    bucket.pop_back();
    user = {};
    if (bucket.empty()) {
        erase_bucket_(bucket_index);
    }
}

auto model_system::invalidate_users_(
    entity ent, uint64 key
) -> void {
    if (ent.index >= users_.size()) {
        return;
    }
    const auto& source = users_[ent.index];
    if (source.ent != ent || source.key != key ||
        source.bucket == ::vw::content::model_identity::invalid_index) {
        return;
    }
    auto& bucket = model_users_[source.bucket];
    if (bucket.invalidation_stamp == stamp_) {
        return;
    }
    bucket.invalidation_stamp = stamp_;
    shared_users_.assign(bucket.entities.begin(), bucket.entities.end());
    auto& reg = world_->registry();
    for (const entity holder : shared_users_) {
        const auto* current = reg.try_get<model_component>(holder);
        if (current == nullptr || current->resource.key() != key) {
            continue;
        }
        reg.request_change<model_component>(holder);
        reg.request_change<transform_component>(holder);
        bind_user_(holder, *current);
    }
}

auto model_system::find_bucket_(
    uint64 key
) const -> uint32 {
    if (bucket_slots_.empty()) {
        return ::vw::content::model_identity::invalid_index;
    }
    const auto mask = bucket_slots_.size() - 1;
    auto slot       = model_pointer_hash(key) & mask;
    while (bucket_slots_[slot] != ::vw::content::model_identity::invalid_index) {
        const uint32 bucket = bucket_slots_[slot];
        if (model_users_[bucket].key == key) {
            return bucket;
        }
        slot = (slot + 1) & mask;
    }
    return ::vw::content::model_identity::invalid_index;
}

auto model_system::make_bucket_(
    uint64 key
) -> uint32 {
    if (const uint32 held = find_bucket_(key);
        held != ::vw::content::model_identity::invalid_index) {
        return held;
    }
    const auto used = model_users_.size() - free_buckets_.size();
    if ((used + 1) * 2 > bucket_slots_.size()) {
        rehash_buckets_(std::max<std::size_t>(8, bucket_slots_.size() * 2));
    }
    uint32 bucket;
    if (free_buckets_.empty()) {
        bucket = static_cast<uint32>(model_users_.size());
        model_users_.emplace_back();
    } else {
        bucket = free_buckets_.back();
        free_buckets_.pop_back();
    }
    model_users_[bucket].key = key;
    const auto mask          = bucket_slots_.size() - 1;
    auto slot                = model_pointer_hash(key) & mask;
    while (bucket_slots_[slot] != ::vw::content::model_identity::invalid_index) {
        slot = (slot + 1) & mask;
    }
    bucket_slots_[slot] = bucket;
    return bucket;
}

auto model_system::erase_bucket_(
    uint32 bucket
) -> void {
    const auto mask = bucket_slots_.size() - 1;
    auto hole       = model_pointer_hash(model_users_[bucket].key) & mask;
    while (bucket_slots_[hole] != bucket) {
        hole = (hole + 1) & mask;
    }
    auto next = (hole + 1) & mask;
    while (bucket_slots_[next] != ::vw::content::model_identity::invalid_index) {
        const uint32 moving = bucket_slots_[next];
        const auto home     = model_pointer_hash(model_users_[moving].key) & mask;
        if (((next - home) & mask) >= ((next - hole) & mask)) {
            bucket_slots_[hole] = moving;
            hole                = next;
        }
        next = (next + 1) & mask;
    }
    bucket_slots_[hole]                     = ::vw::content::model_identity::invalid_index;
    model_users_[bucket].key                = 0;
    model_users_[bucket].invalidation_stamp = 0;
    free_buckets_.push_back(bucket);
}

auto model_system::rehash_buckets_(
    std::size_t capacity
) -> void {
    bucket_slots_.assign(capacity, ::vw::content::model_identity::invalid_index);
    const auto mask = capacity - 1;
    for (uint32 bucket = 0; bucket < model_users_.size(); ++bucket) {
        if (model_users_[bucket].key == 0) {
            continue;
        }
        auto slot = model_pointer_hash(model_users_[bucket].key) & mask;
        while (bucket_slots_[slot] != ::vw::content::model_identity::invalid_index) {
            slot = (slot + 1) & mask;
        }
        bucket_slots_[slot] = bucket;
    }
}

template void model_system::on_add<model_component>(entity);
template void model_system::on_add<transform_component>(entity);
template void model_system::on_add<world_grid_component>(entity);
template void model_system::on_remove<model_component>(entity);
template void model_system::on_remove<transform_component>(entity);
template void model_system::on_remove<world_grid_component>(entity);

}  // namespace vw::ecs
