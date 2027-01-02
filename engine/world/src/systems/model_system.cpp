module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {
namespace {

auto visible_revision(
    const world& w, entity ent, ::vw::content::model_revision revision
) -> ::vw::content::model_revision {
    const auto* grid = w.try_get<world_grid_component>(ent);
    if (grid && grid->volume && grid->volume->stationary_revision()) {
        return grid->volume->stationary_revision();
    }
    return revision;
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
    : world_(&w), scope_{store_.create_scope().value()} {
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
) const -> ::vw::content::model_view {
    const auto* held = world_->registry().try_get<model_component>(ent);
    return held ? held->read() : ::vw::content::model_view{};
}
auto model_system::resource(
    entity ent
) const -> ::vw::content::model {
    const auto* held = world_->registry().try_get<model_component>(ent);
    return held ? held->handle : ::vw::content::model{};
}
auto model_system::publish_static(
    ::vw::content::model_draft&& draft
) -> std::expected<::vw::content::model, ::vw::content::model_error> {
    return store_.publish_static(scope_, std::move(draft));
}

auto model_system::clear(
    entity ent
) -> std::expected<void, ::vw::content::model_error> {
    return replace_(ent, {}, {});
}

auto model_system::assign_static(
    entity ent, ::vw::content::model handle, const ::vw::content::asset_ref& source
) -> std::expected<void, ::vw::content::model_error> {
    if (const auto valid = store_.validate_static(handle); !valid) {
        return valid;
    }
    return replace_(ent, handle, source);
}

auto model_system::capture(
    entity ent
) const -> std::expected<::vw::content::model_snapshot, ::vw::content::model_error> {
    const auto* held = world_->registry().try_get<model_component>(ent);
    if (held == nullptr) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    return held->handle.snapshot();
}

auto model_system::assign_copy(
    entity ent, ::vw::content::model handle, const ::vw::content::asset_ref& source
) -> std::expected<void, ::vw::content::model_error> {
    auto snapshot = handle.snapshot();
    if (!snapshot) {
        return std::unexpected(snapshot.error());
    }
    auto owner = store_.create_dynamic(*snapshot);
    if (!owner && owner.error() == ::vw::content::model_error::wrong_store) {
        auto draft = ::vw::content::copy_draft(snapshot->read());
        if (!draft)
            return std::unexpected(draft.error());
        owner = store_.create_dynamic(std::move(*draft));
    }
    if (!owner)
        return std::unexpected(owner.error());
    return adopt(ent, std::move(*owner), source);
}

auto model_system::replace_content(
    entity ent, ::vw::content::model_draft&& draft
) -> std::expected<void, ::vw::content::model_error> {
    if (const auto allowed = validate_replacement_(ent); !allowed) {
        return allowed;
    }
    const auto* held = world_->try_get<model_component>(ent);
    if (auto* owned = owner_(ent); owned && held && held->handle == owned->owner.handle()) {
        static_cast<void>(world_->edit<model_component>(ent));
        auto updated = owned->owner.replace(std::move(draft));
        if (!updated) {
            return std::unexpected(updated.error());
        }
        return {};
    }
    auto owner = store_.create_dynamic(std::move(draft));
    if (!owner) {
        return std::unexpected(owner.error());
    }
    const auto source = held ? held->source : ::vw::content::asset_ref{};
    return adopt(ent, std::move(*owner), source);
}

auto model_system::restore(
    entity ent, const ::vw::content::model_snapshot& version
) -> std::expected<void, ::vw::content::model_error> {
    const auto* held  = world_->registry().try_get<model_component>(ent);
    const auto source = held ? held->source : ::vw::content::asset_ref{};
    return restore(ent, version, source);
}

auto model_system::restore(
    entity ent, const ::vw::content::model_snapshot& version, const ::vw::content::asset_ref& source
) -> std::expected<void, ::vw::content::model_error> {
    const auto allowed = validate_replacement_(ent);
    if (!allowed) {
        return allowed;
    }
    if (!version.valid()) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    if (auto* owned = owner_(ent)) {
        static_cast<void>(world_->edit<model_component>(ent));
        const auto restored = owned->owner.restore(version);
        if (restored) {
            world_->edit<model_component>(ent).source = source;
            return {};
        }
        if (restored.error() != ::vw::content::model_error::wrong_store) {
            return std::unexpected(restored.error());
        }
    }
    auto owner = store_.create_dynamic(version);
    if (!owner && owner.error() == ::vw::content::model_error::wrong_store) {
        auto draft = ::vw::content::copy_draft(version.read());
        if (!draft)
            return std::unexpected(draft.error());
        auto restored = replace_content(ent, std::move(*draft));
        if (restored)
            world_->edit<model_component>(ent).source = source;
        return restored;
    }
    if (!owner)
        return std::unexpected(owner.error());
    return adopt(ent, std::move(*owner), source);
}

auto model_system::validate_replacement_(
    entity ent
) const -> std::expected<void, ::vw::content::model_error> {
    if (!world_->registry().alive(ent)) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    if (const auto* owned = owner_(ent)) {
        return store_.validate_owner(owned->owner);
    }
    return {};
}

auto model_system::replace_(
    entity ent, ::vw::content::model handle, const ::vw::content::asset_ref& source
) -> std::expected<void, ::vw::content::model_error> {
    const auto allowed = validate_replacement_(ent);
    if (!allowed) {
        return allowed;
    }
    if (!world_->registry().has<model_component>(ent)) {
        world_->modify(ent).with<model_component>();
    }
    auto& held = world_->edit<model_component>(ent);
    release_owner_(ent);
    held.handle = handle;
    held.source = source;
    return {};
}

auto model_system::adopt(
    entity ent, ::vw::content::model_owner&& owner, const ::vw::content::asset_ref& source
) -> std::expected<void, ::vw::content::model_error> {
    return adopt_(ent, std::move(owner), source, true);
}

auto model_system::adopt_(
    entity ent,
    ::vw::content::model_owner&& owner,
    const ::vw::content::asset_ref& source,
    bool mark_edit
) -> std::expected<void, ::vw::content::model_error> {
    const auto transferable = store_.validate_owner(owner);
    if (!transferable) {
        return transferable;
    }
    const auto allowed = validate_replacement_(ent);
    if (!allowed) {
        return allowed;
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
    owners_.push_back({.ent = ent, .owner = std::move(owner)});
    owner_slots_[ent.index] = static_cast<uint32>(owners_.size());
    held.handle             = owners_.back().owner.handle();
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
        if (reg.has<model_component>(ent)) {
            reg.request_change<model_component>(ent);
            reg.request_change<model_bounds_component>(ent);
        }
    }
    refresh_bounds();
}

auto model_system::begin_transaction_edit(
    entity ent
) -> std::expected<::vw::content::model_edit, ::vw::content::model_error> {
    const auto* held = world_->registry().try_get<model_component>(ent);
    if (held == nullptr || !held->has_model()) {
        return std::unexpected(::vw::content::model_error::invalid_handle);
    }
    auto* owned = owner_(ent);
    if (!owned || owned->owner.handle() != held->handle) {
        return std::unexpected(::vw::content::model_error::immutable_model);
    }
    auto session = owned->owner.edit();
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
    const auto view         = held->handle.read();
    seen_.push_back({
        .ent      = ent,
        .id       = held->handle.id(),
        .revision = visible_revision(*world_, ent, view ? view->revision() : 0),
        .pivot    = view ? view->pivot() : vec3f{},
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
            if (added.handle.valid() && !store_.validate_static(added.handle) &&
                (owner_(e) == nullptr || owner_(e)->owner.handle() != added.handle)) {
                added.handle = {};
            }
            if (const auto* owned = owner_(e);
                owned != nullptr && owned->owner.handle() != added.handle) {
                release_owner_(e);
            }
            reg.add(e, model_bounds_component{});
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
        if (!held) {
            continue;
        }
        const auto* owned = owner_(was.ent);
        if (owned && owned->owner.handle().id() != held->handle.id()) {
            release_owner_(was.ent);
            owned = nullptr;
        }
        if (!owned && held->handle.valid() && !store_.validate_static(held->handle)) {
            held->handle = {};
        }
        const auto view = held->handle.read();
        if (held->handle.id() != was.id ||
            visible_revision(*world_, was.ent, view ? view->revision() : 0) != was.revision) {
            reg.request_change<model_component>(was.ent);
        }
        if (held->visible != was.visible || (view ? view->pivot() : vec3f{}) != was.pivot) {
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

template void model_system::on_add<model_component>(entity);
template void model_system::on_add<transform_component>(entity);
template void model_system::on_add<world_grid_component>(entity);
template void model_system::on_remove<model_component>(entity);
template void model_system::on_remove<transform_component>(entity);
template void model_system::on_remove<world_grid_component>(entity);

}  // namespace vw::ecs
