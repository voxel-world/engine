module vw.world;

import std;
import vw.core;

namespace vw::ecs {
namespace {

constexpr spatial_layer_mask still_layers = spatial_layer::terrain | spatial_layer::fixture;

auto owner_of(entity ent) -> uint64 {
    return (static_cast<uint64>(ent.generation) << 32U) | ent.index;
}

auto entity_of(uint64 owner) -> entity {
    return {
        .index      = static_cast<uint32>(owner & 0xFFFFFFFFULL),
        .generation = static_cast<uint32>(owner >> 32U),
    };
}

auto box_of_model(const model_component& model, const transform_component& placed)
    -> physics::oriented_box {
    const mat4f matrix = model_matrix(placed, model);
    const vec3i size   = model.size();
    const vec3f middle{
        static_cast<float32>(size.x) * 0.5f, static_cast<float32>(size.y) * 0.5f,
        static_cast<float32>(size.z) * 0.5f
    };
    physics::oriented_box box;
    box.center = matrix * middle;
    for (int32 column = 0; column < 3; ++column) {
        const vec3f edge{matrix[0, column], matrix[1, column], matrix[2, column]};
        const float32 stretch = math::length(edge);
        const float32 half    = column == 0 ? middle.x : column == 1 ? middle.y : middle.z;
        if (stretch > math::epsilon) {
            box.axes[static_cast<std::size_t>(column)] = edge / stretch;
        }
        (column == 0 ? box.half.x : column == 1 ? box.half.y : box.half.z) = half * stretch;
    }
    return box;
}

auto box_of_collider(const collider_box& body, const transform_component& placed)
    -> physics::oriented_box {
    physics::oriented_box box;
    box.axes   = physics::axes_of(placed.get_rotation());
    box.center = placed.get_position() + box.axes[0] * body.position.x +
        box.axes[1] * body.position.y + box.axes[2] * body.position.z;
    box.half   = body.size * 0.5f;
    return box;
}

}  // namespace

spatial_system::spatial_system(
    world& w
)
    : world_(&w) {}

auto spatial_system::modify(entity ent) -> spatial_modifier {
    return spatial_modifier(this, ent);
}

spatial_system::spatial_modifier::spatial_modifier(
    spatial_system* system, entity ent
)
    : system_(system)
    , entity_(ent) {}

auto spatial_system::spatial_modifier::set_layer(
    spatial_layer_mask layer
) -> spatial_modifier& {
    if (auto* spatial = system_->world_->registry().try_get<spatial_component>(entity_)) {
        spatial->layer_ = layer;
        if (const auto shape = system_->shape_body_(entity_); shape.is_valid()) {
            system_->shapes_.set_layer(shape, layer);
        }
    }
    return *this;
}

auto spatial_system::update(float32) -> void {
    auto& reg       = world_->registry();
    auto& requested = reg.requested<spatial_component>();
    if (requested.empty()) {
        return;
    }

    for (entity ent : requested) {
        const auto* placed   = reg.try_get<transform_component>(ent);
        auto* spatial        = reg.try_get<spatial_component>(ent);
        const auto* model    = reg.try_get<model_component>(ent);
        const auto* collider = body_of_(reg, ent);
        if (placed != nullptr && spatial != nullptr && (model != nullptr || collider != nullptr)) {
            update_entity(ent, *spatial, *placed, model, collider);
        }
    }

    reg.clear_requested<spatial_component>();
}

auto spatial_system::update_entity(
    entity ent, spatial_component& spatial, const transform_component& transform_comp,
    const model_component* model, const collider_box* collider
) -> void {
    spatial::aabb new_bounds = model != nullptr
        ? calculate_aabb_from_model(ent, *model, transform_comp)
        : calculate_aabb_from_collider(*collider, transform_comp);
    // см. docs/world.md#рамка-тела-в-индексе
    if (model != nullptr && collider != nullptr) {
        const spatial::aabb boxed = calculate_aabb_from_collider(*collider, transform_comp);
        new_bounds = {
            .min = {std::min(new_bounds.min.x, boxed.min.x), std::min(new_bounds.min.y, boxed.min.y),
                    std::min(new_bounds.min.z, boxed.min.z)},
            .max = {std::max(new_bounds.max.x, boxed.max.x), std::max(new_bounds.max.y, boxed.max.y),
                    std::max(new_bounds.max.z, boxed.max.z)},
        };
    }

    const bool bounds_changed =  //
        spatial.bounds_.min != new_bounds.min || spatial.bounds_.max != new_bounds.max;
    if (bounds_changed || !shape_body_(ent).is_valid()) {
        spatial.bounds_ = new_bounds;
        place_shape_(ent, spatial, transform_comp, model, collider);
    }

    if (bounds_changed) {
        const bool needs_tree_update = spatial.dirty_ || new_bounds.min.x < spatial.fat_bounds_.min.x ||
            new_bounds.min.y < spatial.fat_bounds_.min.y ||
            new_bounds.min.z < spatial.fat_bounds_.min.z ||
            new_bounds.max.x > spatial.fat_bounds_.max.x ||
            new_bounds.max.y > spatial.fat_bounds_.max.y ||
            new_bounds.max.z > spatial.fat_bounds_.max.z;

        if (needs_tree_update) {
            spatial::aabb new_fat_bounds = expand_aabb_for_fat(new_bounds);

            if (!spatial.dirty_) {
                tree_.update(ent, new_fat_bounds, spatial.layer_);
            } else {
                tree_.insert(ent, new_fat_bounds, spatial.layer_);
            }

            spatial.bounds_     = new_bounds;
            spatial.fat_bounds_ = new_fat_bounds;
            spatial.dirty_      = false;
        } else {
            spatial.bounds_ = new_bounds;
            spatial.dirty_  = false;
        }
    } else {
        spatial.dirty_ = false;
    }
}

auto spatial_system::expand_aabb_for_fat(
    const spatial::aabb& bounds
) -> spatial::aabb {
    constexpr float expansion_factor = 0.1f;
    constexpr float min_expansion    = 0.1f;

    const vec3f size = bounds.size();
    vec3f expansion{
        std::max(size.x * expansion_factor, min_expansion),
        std::max(size.y * expansion_factor, min_expansion),
        std::max(size.z * expansion_factor, min_expansion)
    };

    return spatial::aabb{
        vec3f{bounds.min.x - expansion.x, bounds.min.y - expansion.y, bounds.min.z - expansion.z},
        vec3f{bounds.max.x + expansion.x, bounds.max.y + expansion.y, bounds.max.z + expansion.z}
    };
}

auto spatial_system::body_of_(
    const registry& reg, entity ent
) -> const collider_box* {
    const auto* collider = reg.try_get<collider_component>(ent);
    return collider != nullptr ? collider->get_body() : nullptr;
}

auto spatial_system::calculate_aabb_from_collider(
    const collider_box& body, const transform_component& transform_comp
) -> spatial::aabb {
    const mat4f turn   = math::rotation_matrix(transform_comp.get_rotation());
    const vec3f centre = transform_comp.get_position() + turn * body.position;
    const vec3f half   = body.size * 0.5f;
    vec3f reach{0.0f, 0.0f, 0.0f};
    for (int32 row = 0; row < 3; ++row) {
        const float32 spread = std::abs(turn[row, 0]) * half.x + std::abs(turn[row, 1]) * half.y +
            std::abs(turn[row, 2]) * half.z;
        (row == 0 ? reach.x : row == 1 ? reach.y : reach.z) = spread;
    }
    return spatial::aabb{centre - reach, centre + reach};
}

auto spatial_system::calculate_aabb_from_model(
    entity, const model_component& model_comp, const transform_component& transform_comp
) const -> spatial::aabb {
    if (!model_comp.has_model()) {
        return spatial::aabb{.min={0.0f, 0.0f, 0.0f}, .max={0.0f, 0.0f, 0.0f}};
    }

    const vec3i model_size = model_comp.size();

    constexpr vec3f local_min{0.0f, 0.0f, 0.0f};
    const vec3f local_max{
        static_cast<float32>(model_size.x),
        static_cast<float32>(model_size.y),
        static_cast<float32>(model_size.z)
    };

    const mat4f world_matrix = model_matrix(transform_comp, model_comp);

    const std::array vertices = {
        vec3f{local_min.x, local_min.y, local_min.z},
        vec3f{local_max.x, local_min.y, local_min.z},
        vec3f{local_max.x, local_max.y, local_min.z},
        vec3f{local_min.x, local_max.y, local_min.z},
        vec3f{local_min.x, local_min.y, local_max.z},
        vec3f{local_max.x, local_min.y, local_max.z},
        vec3f{local_max.x, local_max.y, local_max.z},
        vec3f{local_min.x, local_max.y, local_max.z}
    };

    vec3f min_point{std::numeric_limits<float>::max()};
    vec3f max_point{std::numeric_limits<float>::lowest()};

    for (auto vertice : vertices) {
        vec3f world_vertex = world_matrix * vertice;
        min_point.x        = std::min(min_point.x, world_vertex.x);
        min_point.y        = std::min(min_point.y, world_vertex.y);
        min_point.z        = std::min(min_point.z, world_vertex.z);

        max_point.x = std::max(max_point.x, world_vertex.x);
        max_point.y = std::max(max_point.y, world_vertex.y);
        max_point.z = std::max(max_point.z, world_vertex.z);
    }

    return spatial::aabb{min_point, max_point};
}

auto spatial_system::query_all(
    const spatial::frustum& f, std::vector<entity>& result_out, spatial_layer_mask layer_mask
) const -> void {
    tree_.query_all(f, result_out, layer_mask);
}

auto spatial_system::query_all_any(
    std::span<const spatial::frustum> frustums, std::vector<entity>& result_out
) const -> void {
    tree_.query_all_any(frustums, result_out);
    std::sort(result_out.begin(), result_out.end());
}

// см. docs/world.md#фигуры-в-пространстве
auto spatial_system::query_all(
    const spatial::ray& r, std::vector<entity>& result_out, spatial_layer_mask layer_mask
) const -> void {
    shapes_.bodies_along(r.start, r.end, static_cast<physics::layer_mask>(layer_mask), found_);
    gather_entities_(result_out);
}

auto spatial_system::query_all(
    const spatial::aabb& bounds, std::vector<entity>& result_out, spatial_layer_mask layer_mask
) const -> void {
    const auto box = physics::upright_box(bounds.min, bounds.max);
    static_cast<void>(
        shapes_.overlap(nullptr, box, static_cast<physics::layer_mask>(layer_mask), found_)
    );
    gather_entities_(result_out);
}

auto spatial_system::gather_entities_(
    std::vector<entity>& out
) const -> void {
    out.clear();
    for (const physics::body_id body : found_) {
        out.push_back(entity_of(shapes_.owner_of(body)));
    }
}

auto spatial_system::shape_body_(
    entity ent
) const -> physics::body_id {
    if (ent.index >= shape_of_.size()) {
        return {};
    }
    const physics::body_id body = shape_of_[ent.index];
    const bool ours = shapes_.contains(body) && shapes_.owner_of(body) == owner_of(ent);
    return ours ? body : physics::body_id{};
}

auto spatial_system::place_shape_(
    entity ent, const spatial_component& spatial, const transform_component& transform_comp,
    const model_component* model, const collider_box* collider
) -> void {
    const physics::oriented_box box = model != nullptr && collider != nullptr
        ? physics::upright_box(spatial.bounds_.min, spatial.bounds_.max)
        : model != nullptr ? box_of_model(*model, transform_comp)
                           : box_of_collider(*collider, transform_comp);
    if (const auto shape = shape_body_(ent); shape.is_valid()) {
        shapes_.place(shape, box);
        shapes_.set_layer(shape, static_cast<physics::layer_mask>(spatial.layer_));
        return;
    }
    if (shape_of_.size() <= ent.index) {
        shape_of_.resize(static_cast<std::size_t>(ent.index) + 1);
    }
    shape_of_[ent.index] = shapes_.add({
        .box   = box,
        .layer = static_cast<physics::layer_mask>(spatial.layer_),
        .owner = owner_of(ent),
        .still = (spatial.layer_ & still_layers) != 0,
    });
}

auto spatial_system::cleanup(
    entity ent
) -> void {
    tree_.remove(ent);
    if (const auto shape = shape_body_(ent); shape.is_valid()) {
        shapes_.remove(shape);
    }
}

auto spatial_system::voxel_ray_cast(
    const spatial::ray& r, std::vector<entity>& candidates, spatial_layer_mask layer_mask
) const -> std::optional<voxel_ray_hit> {
    query_all(r, candidates, layer_mask);
    return closest_voxel_hit(r, candidates);
}

auto spatial_system::closest_voxel_hit(
    const spatial::ray& r, std::span<const entity> among
) const -> std::optional<voxel_ray_hit> {
    auto& reg = world_->registry();
    std::optional<voxel_ray_hit> closest_hit;
    float closest_distance_sq = std::numeric_limits<float>::max();

    for (entity ent : among) {
        const bool can_be_processed =  //
            reg.has<model_component>(ent) &&
            reg.has<transform_component>(ent);
        if (!can_be_processed) {
            continue;
        }

        const auto& model_comp     = reg.get<model_component>(ent);
        const auto& transform_comp = reg.get<transform_component>(ent);

        if (!model_comp.has_model() || !model_comp.is_visible()) {
            continue;
        }

        const vec3i model_size = model_comp.size();

        if (model_size.x <= 0 || model_size.y <= 0 || model_size.z <= 0) {
            continue;
        }

        const int width  = model_size.x;
        const int height = model_size.y;
        const int depth  = model_size.z;

        const mat4f world_matrix    = model_matrix(transform_comp, model_comp);
        const auto inv_result       = math::inverse_matrix(world_matrix);
        const mat4f inverse_world   = inv_result.value_or(math::identity_matrix());
        const vec3f local_start     = inverse_world * r.start;
        const vec3f local_end       = inverse_world * r.end;
        const vec3f local_direction = math::normalize(local_end - local_start);

        const spatial::aabb model_aabb{
            .min=vec3f{-1.f, -1.f, -1.f},
            .max=vec3f{
                static_cast<float>(width) + 1.f,
                static_cast<float>(height) + 1.f,
                static_cast<float>(depth) + 1.f
            }
        };

        float t_entry = 0.0f;
        spatial::ray local_ray{local_start, local_end};
        if (!local_ray.intersects_at(model_aabb, t_entry)) {
            continue;
        }

        vec3f entry_point = local_ray.point_at(t_entry);

        entry_point.x = math::clamp(entry_point.x, -1.f, static_cast<float>(width) + 1.f);
        entry_point.y = math::clamp(entry_point.y, -1.f, static_cast<float>(height) + 1.f);
        entry_point.z = math::clamp(entry_point.z, -1.f, static_cast<float>(depth) + 1.f);

        int x = static_cast<int>(std::floor(entry_point.x));
        int y = static_cast<int>(std::floor(entry_point.y));
        int z = static_cast<int>(std::floor(entry_point.z));

        x = std::max(-1, std::min(width, x));
        y = std::max(-1, std::min(height, y));
        z = std::max(-1, std::min(depth, z));

        int prev_x = x;
        int prev_y = y;
        int prev_z = z;

        const int step_x = local_direction.x > 0.0f ? 1 : -1;
        const int step_y = local_direction.y > 0.0f ? 1 : -1;
        const int step_z = local_direction.z > 0.0f ? 1 : -1;

        float t_max_x = 0.0f;
        float t_max_y = 0.0f;
        float t_max_z = 0.0f;

        if (local_direction.x != 0.0f) {
            const auto next_boundary_x =  //
                static_cast<float>(step_x > 0 ? x + 1 : x);
            t_max_x = (next_boundary_x - entry_point.x) / local_direction.x;
        } else {
            t_max_x = std::numeric_limits<float>::max();
        }

        if (local_direction.y != 0.0f) {
            const auto next_boundary_y =  //
                static_cast<float>(step_y > 0 ? y + 1 : y);
            t_max_y = (next_boundary_y - entry_point.y) / local_direction.y;
        } else {
            t_max_y = std::numeric_limits<float>::max();
        }

        if (local_direction.z != 0.0f) {
            const auto next_boundary_z =  //
                static_cast<float>(step_z > 0 ? z + 1 : z);
            t_max_z = (next_boundary_z - entry_point.z) / local_direction.z;
        } else {
            t_max_z = std::numeric_limits<float>::max();
        }

        const float t_delta_x =  //
            local_direction.x != 0.0f ?
            static_cast<float>(step_x) / local_direction.x :
            std::numeric_limits<float>::max();
        const float t_delta_y =  //
            local_direction.y != 0.0f ?
            static_cast<float>(step_y) / local_direction.y :
            std::numeric_limits<float>::max();
        const float t_delta_z =  //
            local_direction.z != 0.0f ?
            static_cast<float>(step_z) / local_direction.z :
            std::numeric_limits<float>::max();

        constexpr int max_iterations = 10000;
        int iterations               = 0;

        while (iterations < max_iterations) {
            if (x < -1 || x > width || y < -1 || y > height || z < -1 || z > depth) {
                break;
            }

            bool is_out_of_bounds =  //
                x == -1 || x == width || y == -1 || y == height || z == -1 || z == depth;

            if (!is_out_of_bounds && !model_comp.is_empty(x, y, z)) {
                vec3f hit_point_local{
                    static_cast<float>(x) + 0.5f,
                    static_cast<float>(y) + 0.5f,
                    static_cast<float>(z) + 0.5f
                };
                vec3f hit_point_world = world_matrix * hit_point_local;
                float distance_sq     = math::length_squared(hit_point_world - r.start);

                if (distance_sq < closest_distance_sq) {
                    closest_distance_sq = distance_sq;

                    closest_hit = voxel_ray_hit{
                        .ent       = ent,
                        .voxel_pos = vec3i{x, y, z},
                        .empty_pos = vec3i{prev_x, prev_y, prev_z}
                    };
                }
                break;
            }

            prev_x = x;
            prev_y = y;
            prev_z = z;

            if (t_max_x < t_max_y && t_max_x < t_max_z) {
                x += step_x;
                t_max_x += t_delta_x;
            } else if (t_max_y < t_max_z) {
                y += step_y;
                t_max_y += t_delta_y;
            } else {
                z += step_z;
                t_max_z += t_delta_z;
            }

            ++iterations;
        }
    }

    return closest_hit;
}

}  // namespace vw::ecs
