module vw.world;

import std;
import vw.core;
import vw.asset;

namespace vw::ecs {

model_system::model_system(
    world& w
)
    : world_(&w) {}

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
    if (state->strength_ == level && (level == 0 || state->color_ == color)) {
        return;
    }
    state->color_    = color;
    state->strength_ = level;
    world_->registry().request_change<transform_component>(e);
}

auto model_system::update(float32) -> void {
    auto& reg       = world_->registry();
    auto& requested = reg.requested<model_component>();
    for (auto ent : requested) {
        reg.notify_changed<model_component>(ent);
    }
    reg.clear_requested<model_component>();
}

auto model_system::modify(
    entity e
) -> model_modifier {
    auto& comp = world_->registry().get<model_component>(e);
    return model_modifier(*this, &comp, e);
}

model_system::model_modifier::model_modifier(
    model_system& system, model_component* component, entity entity_id
)
    : system_(&system), component_(component), entity_(entity_id) {}

auto model_system::model_modifier::get_model() const -> std::shared_ptr<asset::model> {
    return component_->model_;
}

auto model_system::model_modifier::set_model(
    std::shared_ptr<asset::model> model_ptr
) -> void {
    component_->model_ = std::move(model_ptr);
    component_->chunk_.reset();
    system_->world_->registry().request_change<model_component>(entity_);
}

auto model_system::model_modifier::set_model(
    std::shared_ptr<asset::model> model_ptr, const asset::asset_ref& source
) -> void {
    component_->source_ = source;
    set_model(std::move(model_ptr));
}

auto model_system::model_modifier::set_source(
    const asset::asset_ref& source
) -> void {
    component_->source_ = source;
}

auto model_system::model_modifier::set_visible(
    bool visible
) -> void {
    if (component_->visible_ == visible) {
        return;
    }

    component_->visible_ = visible;

    system_->world_->registry().request_change<transform_component>(entity_);
}

auto model_system::model_modifier::set_pivot(
    const vec3f& pivot
) -> void {
    if (!component_->model_) {
        return;
    }

    component_->model_->set_pivot(pivot);

    system_->world_->registry().request_change<transform_component>(entity_);
}

auto model_system::model_modifier::set_chunk(
    std::shared_ptr<asset::chunk_volume> volume
) -> void {
    component_->model_ = volume->shared_voxels();
    component_->chunk_ = std::move(volume);
    system_->world_->registry().request_change<model_component>(entity_);
}

auto model_system::model_modifier::set_voxel(
    int x, int y, int z, matter v
) -> void {
    if (component_->model_) {
        component_->model_->set_voxel(x, y, z, v);
        system_->world_->registry().request_change<model_component>(entity_);
    }
}

auto model_system::model_modifier::set_voxel(
    vec3i pos, matter v
) -> void {
    if (component_->model_) {
        component_->model_->set_voxel(pos.x, pos.y, pos.z, v);
        system_->world_->registry().request_change<model_component>(entity_);
    }
}

auto model_system::model_modifier::fill(
    matter v
) -> void {
    if (component_->model_) {
        component_->model_->fill(v);
        system_->world_->registry().request_change<model_component>(entity_);
    }
}

template void model_system::on_add<model_component>(entity);
template void model_system::on_remove<model_component>(entity);

}  // namespace vw::ecs