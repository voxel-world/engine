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

auto point_light_reach_gain(
    vec3f half_size
) -> float32 {
    const vec3f single{point_light_half_voxel, point_light_half_voxel, point_light_half_voxel};
    return math::length(math::max(half_size - single, vec3f{})) + point_light_field_lift;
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

auto merge_point_lights(
    std::vector<point_light_candidate>& candidates,
    std::vector<gpu_point_light>& shaped,
    float32 cell,
    float32 voxel_units,
    std::unordered_map<vec3i, uint32>& cells
) -> uint32 {
    if (cell <= 0.0F || candidates.size() < 2) {
        return 0;
    }

    cells.clear();
    std::vector<point_light_candidate> kept;
    std::vector<gpu_point_light> kept_shaped;
    std::vector<vec3f> lows;
    std::vector<vec3f> highs;
    std::vector<float32> powers;
    kept.reserve(candidates.size());
    kept_shaped.reserve(candidates.size());
    lows.reserve(candidates.size());
    highs.reserve(candidates.size());
    powers.reserve(candidates.size());
    for (uint32 index = 0; index < candidates.size(); ++index) {
        const point_light_candidate& light = candidates[index];
        const gpu_point_light& drawn       = shaped[index];
        const vec3i home{
            static_cast<int32>(std::floor(drawn.position.x / cell)),
            static_cast<int32>(std::floor(drawn.position.y / cell)),
            static_cast<int32>(std::floor(drawn.position.z / cell)),
        };
        const vec3f low           = drawn.position - drawn.half_size;
        const vec3f high          = drawn.position + drawn.half_size;
        const auto [at, new_cell] = cells.try_emplace(home, static_cast<uint32>(kept.size()));
        if (new_cell) {
            kept.push_back(light);
            kept_shaped.push_back(drawn);
            lows.push_back(low);
            highs.push_back(high);
            powers.push_back(drawn.weight * drawn.range * drawn.range);
            continue;
        }
        const uint32 into           = at->second;
        point_light_candidate& held = kept[into];
        held.key                    = std::min(held.key, light.key);
        held.range                  = std::max(held.range, light.range);
        held.strength               = held.strength + light.strength;
        held.reserved               = held.reserved || light.reserved;
        kept_shaped[into].range     = std::max(kept_shaped[into].range, drawn.range);
        lows[into]                  = math::min(lows[into], low);
        highs[into]                 = math::max(highs[into], high);
        powers[into] += drawn.weight * drawn.range * drawn.range;
    }

    const auto merged = static_cast<uint32>(candidates.size() - kept.size());
    if (merged == 0) {
        return 0;
    }
    for (uint32 index = 0; index < kept.size(); ++index) {
        gpu_point_light& drawn = kept_shaped[index];
        drawn.position         = (lows[index] + highs[index]) * 0.5F;
        drawn.half_size        = (highs[index] - lows[index]) * 0.5F;
        drawn.weight =
            drawn.range > 0.0F ? powers[index] / (drawn.range * drawn.range) : drawn.weight;
        kept[index].position = drawn.position * voxel_units;
        kept[index].extent   = point_light_reach_gain(drawn.half_size) * voxel_units;
    }
    candidates = std::move(kept);
    shaped     = std::move(kept_shaped);
    return merged;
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
            !point_light_sphere_visible(view, light.position, light.range + light.extent)) {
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
    world_type& world, const spatial::frustum& view, vec3f eye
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
                    .position = at * per_unit,
                    .range    = reach,
                    .half_size =
                        vec3f{
                            point_light_half_voxel, point_light_half_voxel, point_light_half_voxel
                        },
                    .skip_model = skips_own ? ent.index + 1 : 0,
                });
            }
        );
    }

    const uint32 merged =
        merge_point_lights(candidates_, shaped_, settings_.merge_voxels, 1.0F / per_unit, cells_);

    const uint32 uploaded = stats_.uploaded;
    stats_                = select_point_lights(
        candidates_, view, eye, settings_.capacity, settings_.hysteresis, previous_, chosen_
    );
    stats_.uploaded = uploaded;
    stats_.merged   = merged;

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
