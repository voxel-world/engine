module vw.world;

import std;
import vw.core;
import vw.asset;

namespace vw::ecs {

model_system::model_system(
    world& w
)
    : world_(&w) {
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
        .chunk    = held->chunk.get(),
        .identity = held->model ? held->model->get_identity() : asset::model_identity{},
        .pivot    = held->get_pivot(),
        .visible  = held->visible,
    });
}

template <typename C>
    requires std::same_as<C, model_component>
auto model_system::on_add(entity e) -> void {
    world_->registry().request_change<model_component>(e);
}

template <typename C>
    requires std::same_as<C, model_component>
auto model_system::on_remove(entity e) -> void {
    world_->registry().request_change<model_component>(e);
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

auto model_system::update(float32) -> void {
    settle_edits();
    auto& reg = world_->registry();
    auto& requested = reg.requested<model_component>();
    for (auto ent : requested) {
        reg.notify_changed<model_component>(ent);
    }
    reg.clear_requested<model_component>();
}

auto model_system::show(float32) -> void {
    settle_edits();
}

auto model_system::settle_edits() -> void {
    auto& reg = world_->registry();
    for (const seen_model& was : seen_) {
        const auto* held = reg.try_get<model_component>(was.ent);
        if (held == nullptr) {
            continue;
        }
        const auto identity = held->model ? held->model->get_identity() : asset::model_identity{};
        if (held->model.get() != was.model || held->chunk.get() != was.chunk || identity != was.identity) {
            reg.request_change<model_component>(was.ent);
        } else if (held->visible != was.visible || held->get_pivot() != was.pivot) {
            reg.request_change<transform_component>(was.ent);
        }
    }
    seen_.clear();
    ++stamp_;
}

template void model_system::on_add<model_component>(entity);
template void model_system::on_remove<model_component>(entity);

}  // namespace vw::ecs