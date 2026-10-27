module vw.world;

import std;
import vw.core;

namespace vw::ecs {

transform_system::transform_system(world& w)
    : world_(&w) {}

template <typename C>
    requires (std::same_as<C, transform_component> || std::same_as<C, spatial_component>)
auto transform_system::on_add(entity e) -> void {
    world_->registry().request_change<transform_component>(e);
    if constexpr (std::same_as<C, transform_component>) {
        if (auto* comp = world_->registry().try_get<transform_component>(e)) {
            comp->prior_tick_ = 0;
            snapped_.push_back(e);
        }
    }
}

transform_system::transform_modifier::transform_modifier(
    transform_system* system, entity ent
)
    : system_(system)
    , entity_(ent)
    , comp_(system->world_->registry().try_get<transform_component>(ent)) {}

auto transform_system::modify(
    entity ent
) -> transform_modifier {
    return transform_modifier(this, ent);
}

// см. docs/ENGINE.md#положение-для-показа
auto transform_system::transform_modifier::remember_() -> void {
    const world& w = *system_->world_;
    if (!w.is_ticking()) {
        return;
    }
    const uint64 tick = w.tick_count();
    if (comp_->prior_tick_ != tick && comp_->snap_tick_ != tick) {
        comp_->prior_      = comp_->transform_;
        comp_->prior_tick_ = tick;
        system_->touched_.push_back(entity_);
    }
}

auto transform_system::transform_modifier::moved_(
    bool local
) -> transform_modifier& {
    const world& w = *system_->world_;
    if (!w.is_ticking() || !local) {
        comp_->prior_tick_ = 0;
        comp_->snap_tick_  = w.is_ticking() ? w.tick_count() : 0;
        system_->snapped_.push_back(entity_);
    }
    comp_->local_dirty_ = comp_->local_dirty_ || local;
    comp_->world_dirty_ = true;
    system_->world_->registry().request_change<transform_component>(entity_);
    system_->mark_children_world_dirty(entity_);
    return *this;
}

auto transform_system::transform_modifier::set_position(
    const vec3f& position
) -> transform_modifier& {
    if (comp_ == nullptr) {
        return *this;
    }
    remember_();
    comp_->transform_.set_position(position);
    return moved_(true);
}

auto transform_system::transform_modifier::set_rotation(
    const quat& rotation
) -> transform_modifier& {
    if (comp_ == nullptr) {
        return *this;
    }
    remember_();
    comp_->transform_.set_rotation(rotation);
    return moved_(true);
}

auto transform_system::transform_modifier::set_rotation_euler(
    const vec3f& euler
) -> transform_modifier& {
    if (comp_ == nullptr) {
        return *this;
    }
    remember_();
    comp_->transform_.set_rotation_euler(euler);
    return moved_(true);
}

auto transform_system::transform_modifier::set_scale(
    const vec3f& scale
) -> transform_modifier& {
    if (comp_ == nullptr) {
        return *this;
    }
    remember_();
    comp_->transform_.set_scale(scale);
    return moved_(true);
}

auto transform_system::transform_modifier::translate(
    const vec3f& offset
) -> transform_modifier& {
    if (comp_ == nullptr) {
        return *this;
    }
    remember_();
    comp_->transform_.translate(offset);
    return moved_(true);
}

auto transform_system::transform_modifier::rotate(
    const vec3f& angles
) -> transform_modifier& {
    if (comp_ == nullptr) {
        return *this;
    }
    remember_();
    comp_->transform_.rotate(angles);
    return moved_(true);
}

auto transform_system::transform_modifier::scale(
    const vec3f& factor
) -> transform_modifier& {
    if (comp_ == nullptr) {
        return *this;
    }
    remember_();
    comp_->transform_.scale(factor);
    return moved_(true);
}

auto transform_system::transform_modifier::mark_world_dirty() -> transform_modifier& {
    if (comp_ == nullptr) {
        return *this;
    }
    return moved_(false);
}

auto transform_system::transform_modifier::set_transform(
    const transform& transform
) -> transform_modifier& {
    if (comp_ == nullptr) {
        return *this;
    }
    remember_();
    comp_->transform_ = transform;
    return moved_(true);
}

auto transform_system::transform_modifier::set_transform_with_matrix(
    const transform& transform,
    const mat4f& local_matrix
) -> transform_modifier& {
    if (comp_ == nullptr) {
        return *this;
    }
    remember_();
    comp_->transform_    = transform;
    comp_->local_matrix_ = local_matrix;
    comp_->local_dirty_  = false;
    return moved_(false);
}

// см. docs/ENGINE.md#порядок-пересчёта-трансформов
auto transform_system::update(float32) -> void {
    auto& reg       = world_->registry();
    auto& requested = reg.requested<transform_component>();
    if (requested.empty()) {
        return;
    }

    for (entity ent : requested) {
        if (auto* comp = reg.try_get<transform_component>(ent)) {
            settle_(ent, *comp, 0);
        }
    }

    reg.clear_requested<transform_component>();
    ++subtree_stamp_;
}

auto transform_system::settle_(
    entity ent, transform_component& comp, uint32 depth
) -> void {
    auto& reg = world_->registry();
    if (comp.local_dirty_) {
        comp.local_matrix_ = comp.transform_.calc_matrix();
        comp.local_dirty_  = false;
    }

    if (comp.world_dirty_) {
        const transform_component* parent_comp = nullptr;
        if (const auto* hierarchy_comp = reg.try_get<hierarchy_component>(ent)) {
            if (hierarchy_comp->has_parent()) {
                const entity parent = hierarchy_comp->get_parent();
                auto* above         = reg.try_get<transform_component>(parent);
                if (above != nullptr && (above->local_dirty_ || above->world_dirty_) &&
                    depth < most_settle_depth) {
                    settle_(parent, *above, depth + 1);
                }
                parent_comp = above;
            }
        }
        comp.world_matrix_ = parent_comp != nullptr ? parent_comp->get_world_matrix() * comp.local_matrix_
                                                    : comp.local_matrix_;
        comp.world_dirty_ = false;
    }

    reg.notify_changed<transform_component>(ent);
}

// см. docs/ENGINE.md#положение-для-показа
auto transform_system::show(float32 between) -> void {
    auto& reg         = world_->registry();
    const uint64 tick = world_->tick_count();

    shown_queue_.clear();
    shown_queue_.insert(shown_queue_.end(), blending_.begin(), blending_.end());
    shown_queue_.insert(shown_queue_.end(), touched_.begin(), touched_.end());
    shown_queue_.insert(shown_queue_.end(), snapped_.begin(), snapped_.end());
    touched_.clear();
    snapped_.clear();
    blending_.clear();
    std::sort(shown_queue_.begin(), shown_queue_.end());
    shown_queue_.erase(std::unique(shown_queue_.begin(), shown_queue_.end()), shown_queue_.end());

    ++shown_stamp_;
    between_    = between;
    shown_jump_ = longest_shown_jump_();
    for (const entity ent : shown_queue_) {
        auto* comp = reg.try_get<transform_component>(ent);
        if (comp == nullptr || comp->shown_stamp_ == shown_stamp_) {
            continue;
        }
        const mat4f* above = nullptr;
        if (const auto* hierarchy = reg.try_get<hierarchy_component>(ent);
            hierarchy != nullptr && hierarchy->has_parent()) {
            if (const auto* parent = reg.try_get<transform_component>(hierarchy->get_parent())) {
                above = &parent->shown_matrix_;
            }
        }
        show_subtree_(ent, *comp, above, tick, between);
    }
}

auto transform_system::turn_shown(
    entity ent, float32 yaw_radians, std::span<const entity> kept
) -> void {
    auto& reg  = world_->registry();
    auto* comp = reg.try_get<transform_component>(ent);
    if (comp == nullptr) {
        return;
    }
    const mat4f* above = nullptr;
    if (const auto* hierarchy = reg.try_get<hierarchy_component>(ent);
        hierarchy != nullptr && hierarchy->has_parent()) {
        if (const auto* parent = reg.try_get<transform_component>(hierarchy->get_parent())) {
            above = &parent->shown_matrix_;
        }
    }
    show_subtree_(ent, *comp, above, world_->tick_count(), between_, yaw_radians, kept);
    blending_.push_back(ent);
}

auto transform_system::show_subtree_(
    entity ent, transform_component& comp, const mat4f* above, uint64 tick, float32 between,
    float32 yaw_radians, std::span<const entity> kept
) -> void {
    auto& reg = world_->registry();

    bool blends = comp.prior_tick_ == tick && tick != 0;
    if (blends) {
        const vec3f jump = comp.transform_.get_position() - comp.prior_.get_position();
        blends           = math::dot(jump, jump) <= shown_jump_ * shown_jump_;
    }

    const mat4f local = blends
        ? math::transform_matrix(
              math::lerp(comp.prior_.get_position(), comp.transform_.get_position(), between),
              math::slerp(comp.prior_.get_rotation(), comp.transform_.get_rotation(), between),
              math::lerp(comp.prior_.get_scale(), comp.transform_.get_scale(), between)
          )
        : comp.get_local_matrix();
    comp.shown_matrix_ = above != nullptr ? *above * local : local;
    if (yaw_radians != 0.0F) {
        const vec3f pivot = comp.shown_matrix_ * vec3f{0.0F, 0.0F, 0.0F};
        const float32 half = yaw_radians * 0.5F;
        comp.shown_matrix_ = math::transform_matrix(
                                 pivot, quat{0.0F, std::sin(half), 0.0F, std::cos(half)}, vec3f{1.0F, 1.0F, 1.0F}
                             ) *
            math::translation_matrix(-pivot) * comp.shown_matrix_;
    }
    comp.shown_stamp_  = shown_stamp_;
    reg.notify_changed<shown_transform>(ent);
    if (blends) {
        blending_.push_back(ent);
    }

    const auto* hierarchy = reg.try_get<hierarchy_component>(ent);
    if (hierarchy == nullptr) {
        return;
    }
    for (const entity child : hierarchy->get_children()) {
        if (std::ranges::contains(kept, child)) {
            continue;
        }
        if (auto* below = reg.try_get<transform_component>(child)) {
            show_subtree_(child, *below, &comp.shown_matrix_, tick, between, 0.0F, kept);
        }
    }
}

auto transform_system::longest_shown_jump_() const -> float32 {
    const auto* grid = world_->system<world_grid_system>().grid();
    const int32 unit =
        grid != nullptr ? grid->world_units_per_voxel() : default_world_units_per_voxel;
    return longest_shown_step * static_cast<float32>(unit);
}

auto transform_system::mark_children_world_dirty(
    entity ent
) -> void {
    auto& reg             = world_->registry();
    const auto* hierarchy = reg.try_get<hierarchy_component>(ent);
    if (hierarchy == nullptr) {
        return;
    }

    for (entity child : hierarchy->get_children()) {
        if (auto* child_transform = reg.try_get<transform_component>(child)) {
            if (child_transform->subtree_stamp_ == subtree_stamp_) {
                continue;
            }

            child_transform->subtree_stamp_ = subtree_stamp_;
            child_transform->world_dirty_   = true;
            reg.request_change<transform_component>(child);
        }
        mark_children_world_dirty(child);
    }
}
template void transform_system::on_add<transform_component>(entity);
template void transform_system::on_add<spatial_component>(entity);

}  // namespace vw::ecs