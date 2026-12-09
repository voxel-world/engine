module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::gfx {
namespace {

auto key_of(
    ecs::entity ent
) -> uint64 {
    return (uint64{ent.generation} << 32U) | ent.index;
}

auto score_of(
    const point_light_candidate& light, vec3f eye
) -> float32 {
    if (light.reserved) {
        return std::numeric_limits<float32>::infinity();
    }
    const vec3f apart   = light.position - eye;
    const float32 floor = std::max(light.range * 0.1F, 1.0e-3F);
    const float32 near  = std::max(math::dot(apart, apart), floor * floor);
    return light.strength * light.range * light.range / near;
}

}  // namespace

auto point_light_mask_words(
    uint32 capacity
) -> uint32 {
    return (point_light_capacity_of(capacity) + point_light_mask_bits - 1) / point_light_mask_bits;
}

auto point_light_capacity_of(
    uint32 wanted
) -> uint32 {
    return std::clamp(wanted, 1U, point_light_capacity);
}

auto point_light_sphere_visible(
    const spatial::frustum& view, vec3f centre, float32 radius
) -> bool {
    for (const spatial::plane& side : view.planes) {
        const float32 length = math::length(side.normal);
        if (length <= 0.0F) {
            continue;
        }
        if (side.distance_to_point(centre) < -radius * length) {
            return false;
        }
    }
    return true;
}

auto select_point_lights(
    std::span<const point_light_candidate> candidates,
    const spatial::frustum& view,
    vec3f eye,
    uint32 capacity,
    float32 hysteresis,
    std::span<const uint64> previous,
    std::vector<uint32>& chosen
) -> point_light_stats {
    point_light_stats stats{.considered = static_cast<uint32>(candidates.size())};
    chosen.clear();

    struct ranked {
        float32 score = 0.0F;
        uint64 key    = 0;
        uint32 index  = 0;
    };
    std::vector<ranked> order;
    order.reserve(candidates.size());

    for (uint32 index = 0; index < candidates.size(); ++index) {
        const point_light_candidate& light = candidates[index];
        if (light.range <= 0.0F || light.strength <= 0.0F ||
            !point_light_sphere_visible(view, light.position, light.range)) {
            continue;
        }
        float32 score = score_of(light, eye);
        if (std::ranges::binary_search(previous, light.key)) {
            score *= hysteresis;
        }
        order.push_back({.score = score, .key = light.key, .index = index});
        stats.reserved += light.reserved ? 1U : 0U;
    }
    stats.visible = static_cast<uint32>(order.size());

    const uint32 kept = std::min(point_light_capacity_of(capacity), stats.visible);
    const auto before = [](const ranked& a, const ranked& b) -> bool {
        return a.score != b.score ? a.score > b.score : a.key < b.key;
    };
    std::ranges::partial_sort(order, order.begin() + kept, before);

    chosen.reserve(kept);
    for (uint32 i = 0; i < kept; ++i) {
        chosen.push_back(order[i].index);
    }
    stats.selected = kept;
    stats.overflow = stats.visible - kept;
    return stats;
}

point_light_set::point_light_set(
    vulkan_context& context, deletion_queue& deletion
)
    : records_(context, deletion, point_light_capacity, point_light_capacity) {}

auto point_light_set::update(
    world_type& world, const spatial::frustum& view, vec3f eye, vec3f lamp
) -> void {
    const ecs::world_grid* grid = world.system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return;
    }
    const float32 per_unit = 1.0F / static_cast<float32>(grid->world_units_per_voxel());

    candidates_.clear();
    shaped_.clear();
    if (settings_.enabled) {
        world.for_each<ecs::light_component, ecs::transform_component>(
            [&](
                ecs::entity ent, const ecs::light_component& light, const ecs::transform_component&
            ) {
                const vec3f at = ecs::shown_matrix_of(world, ent) * light.offset;
                const float32 reach =
                    std::clamp(light.range, 0.0F, static_cast<float32>(light_range_max));
                candidates_.push_back({
                    .key      = key_of(ent),
                    .position = at,
                    .range    = reach / per_unit,
                    .strength = reach,
                    .reserved = light.reserved,
                });
                const bool skips_own =
                    !light.cast_by_self && world.try_get<ecs::model_component>(ent) != nullptr;
                shaped_.push_back({
                    .position   = at * per_unit,
                    .range      = reach,
                    .radiance   = lamp,
                    .skip_model = skips_own ? ent.index + 1 : 0,
                });
            }
        );
    }

    const uint32 uploaded = stats_.uploaded;
    stats_                = select_point_lights(
        candidates_, view, eye, settings_.capacity, settings_.hysteresis, previous_, chosen_
    );
    stats_.uploaded = uploaded;

    previous_.clear();
    uint32 used = 0;
    for (const uint32 index : chosen_) {
        records_.write(used, shaped_[index]);
        previous_.push_back(candidates_[index].key);
        ++used;
    }
    std::ranges::sort(previous_);

    for (uint32 index = used; index < used_; ++index) {
        records_.write(index, gpu_point_light{});
    }
    used_ = used;
}

auto point_light_set::record_uploads(
    vk::CommandBuffer cmd, uint32 frame
) -> void {
    constexpr vk::PipelineStageFlags readers =
        vk::PipelineStageFlagBits::eComputeShader | vk::PipelineStageFlagBits::eFragmentShader;

    cmd.pipelineBarrier(
        readers,
        vk::PipelineStageFlagBits::eTransfer,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderRead,
            .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        },
        nullptr,
        nullptr
    );

    stats_.uploaded = records_.record_copies(cmd, frame);

    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        readers,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead,
        },
        nullptr,
        nullptr
    );
}

}  // namespace vw::gfx
