module vw.world;

import std;
import vw.core;
import vw.asset;

namespace vw::ecs {
namespace {

auto model_pointer_hash(
    const asset::model* model
) -> std::size_t {
    uint64 key = static_cast<uint64>(std::hash<const asset::model*>{}(model));
    key        = (key ^ (key >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    key        = (key ^ (key >> 27U)) * 0x94D049BB133111EBULL;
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
    : world_(&w) {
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

// см. docs/architecture/assets-animation.md#модели-и-анимация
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
        .model    = held->model.get(),
        .identity = held->model ? held->model->get_identity() : asset::model_identity{},
        .pivot    = held->get_pivot(),
        .size     = held->model ? held->size() : vec3i{},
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
    entity e, voxel color, float32 strength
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
        const auto* held = reg.try_get<model_component>(was.ent);
        if (held != nullptr && held->model.get() != was.model) {
            bind_user_(was.ent, *held);
        }
    }
    for (const seen_model& was : seen_) {
        const auto* held = reg.try_get<model_component>(was.ent);
        if (held == nullptr) {
            continue;
        }
        const auto identity = held->model ? held->model->get_identity() : asset::model_identity{};
        const vec3i size    = held->model ? held->size() : vec3i{};
        if (held->model.get() == was.model && was.model != nullptr &&
            (identity != was.identity || size != was.size || held->get_pivot() != was.pivot)) {
            invalidate_users_(was.ent, was.model);
        }
        bind_user_(was.ent, *held);
        if (held->model.get() != was.model && held->has_model()) {
            invalidate_users_(was.ent, held->model.get());
        }
        if (held->model.get() != was.model || identity != was.identity || size != was.size) {
            reg.request_change<model_component>(was.ent);
        } else if (held->visible != was.visible || held->get_pivot() != was.pivot) {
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
    if (ent.index >= users_.size()) {
        users_.resize(static_cast<std::size_t>(ent.index) + 1);
    }
    const auto& prior = users_[ent.index];
    if (prior.ent == ent && prior.model == model.model.get()) {
        return;
    }
    unbind_user_(prior.ent);
    if (!model.has_model()) {
        return;
    }
    const uint32 bucket = make_bucket_(model.model.get());
    auto& bucket_users  = model_users_[bucket].entities;
    users_[ent.index]   = {
          .ent    = ent,
          .model  = model.model.get(),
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
    if (user.ent != ent || user.bucket == asset::model_identity::invalid_index) {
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
    entity ent, const asset::model* model
) -> void {
    if (ent.index >= users_.size()) {
        return;
    }
    const auto& source = users_[ent.index];
    if (source.ent != ent || source.model != model ||
        source.bucket == asset::model_identity::invalid_index) {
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
        if (current == nullptr || current->model.get() != model) {
            continue;
        }
        reg.request_change<model_component>(holder);
        reg.request_change<transform_component>(holder);
        bind_user_(holder, *current);
    }
}

auto model_system::find_bucket_(
    const asset::model* model
) const -> uint32 {
    if (bucket_slots_.empty()) {
        return asset::model_identity::invalid_index;
    }
    const auto mask = bucket_slots_.size() - 1;
    auto slot       = model_pointer_hash(model) & mask;
    while (bucket_slots_[slot] != asset::model_identity::invalid_index) {
        const uint32 bucket = bucket_slots_[slot];
        if (model_users_[bucket].model == model) {
            return bucket;
        }
        slot = (slot + 1) & mask;
    }
    return asset::model_identity::invalid_index;
}

auto model_system::make_bucket_(
    const asset::model* model
) -> uint32 {
    if (const uint32 held = find_bucket_(model); held != asset::model_identity::invalid_index) {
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
    model_users_[bucket].model = model;
    const auto mask            = bucket_slots_.size() - 1;
    auto slot                  = model_pointer_hash(model) & mask;
    while (bucket_slots_[slot] != asset::model_identity::invalid_index) {
        slot = (slot + 1) & mask;
    }
    bucket_slots_[slot] = bucket;
    return bucket;
}

auto model_system::erase_bucket_(
    uint32 bucket
) -> void {
    const auto mask = bucket_slots_.size() - 1;
    auto hole       = model_pointer_hash(model_users_[bucket].model) & mask;
    while (bucket_slots_[hole] != bucket) {
        hole = (hole + 1) & mask;
    }
    auto next = (hole + 1) & mask;
    while (bucket_slots_[next] != asset::model_identity::invalid_index) {
        const uint32 moving = bucket_slots_[next];
        const auto home     = model_pointer_hash(model_users_[moving].model) & mask;
        if (((next - home) & mask) >= ((next - hole) & mask)) {
            bucket_slots_[hole] = moving;
            hole                = next;
        }
        next = (next + 1) & mask;
    }
    bucket_slots_[hole]                     = asset::model_identity::invalid_index;
    model_users_[bucket].model              = nullptr;
    model_users_[bucket].invalidation_stamp = 0;
    free_buckets_.push_back(bucket);
}

auto model_system::rehash_buckets_(
    std::size_t capacity
) -> void {
    bucket_slots_.assign(capacity, asset::model_identity::invalid_index);
    const auto mask = capacity - 1;
    for (uint32 bucket = 0; bucket < model_users_.size(); ++bucket) {
        if (model_users_[bucket].model == nullptr) {
            continue;
        }
        auto slot = model_pointer_hash(model_users_[bucket].model) & mask;
        while (bucket_slots_[slot] != asset::model_identity::invalid_index) {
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
