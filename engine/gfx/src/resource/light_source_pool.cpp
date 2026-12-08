module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world.content;
import vw.world;
import :vk;

namespace vw::gfx {

auto light_source_reach(
    const gpu_light_source& source
) -> float32 {
    return source.reach + (math::length(source.high - source.low) * 0.5F);
}

auto light_source_centre(
    const gpu_light_source& source
) -> vec3f {
    return (source.low + source.high) * 0.5F;
}

light_source_pool::light_source_pool(
    vulkan_context& context,
    deletion_queue& deletion,
    vk::DescriptorPool descriptor_pool,
    vk::DescriptorSetLayout set_layout
)
    : context_{&context}
    , descriptor_pool_{descriptor_pool}
    , records_(context, deletion, dynamic_capacity, dynamic_capacity) {
    const std::vector<vk::DescriptorSetLayout> layouts(frames_in_flight, set_layout);
    const auto sets = vk_must(
        context_->get_device().allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = frames_in_flight,
            .pSetLayouts        = layouts.data(),
        }),
        "allocate light source sets"
    );
    std::ranges::copy(sets, sets_.begin());

    const vk::DescriptorBufferInfo info{
        .buffer = records_.get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };
    for (const vk::DescriptorSet set : sets_) {
        context_->get_device().updateDescriptorSets(
            vk::WriteDescriptorSet{
                .dstSet          = set,
                .dstBinding      = 0,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType  = vk::DescriptorType::eStorageBuffer,
                .pBufferInfo     = &info,
            },
            nullptr
        );
    }
}

light_source_pool::~light_source_pool() {
    if (descriptor_pool_) {
        static_cast<void>(context_->get_device().freeDescriptorSets(descriptor_pool_, sets_));
    }
}

auto light_source_pool::update(
    world_type& world
) -> void {
    const ecs::world_grid* grid = world.system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return;
    }

    const float32 per_unit = 1.0F / static_cast<float32>(grid->world_units_per_voxel());
    uint32 used            = 0;

    world.for_each<ecs::light_component, ecs::transform_component>(
        [&](ecs::entity ent, const ecs::light_component& light, const ecs::transform_component&) {
            if (used >= dynamic_capacity) {
                return;
            }
            const vec3f at = ecs::shown_position_of(world, ent) * per_unit;
            records_.write(
                used,
                gpu_light_source{
                    .low      = at,
                    .kind     = light_source_kind::point,
                    .high     = at,
                    .reach    = light.range * per_unit,
                    .centre   = at,
                    .power    = light.intensity,
                    .radiance = light.color * light.intensity,
                    .voxels   = 1,
                }
            );
            ++used;
        }
    );

    for (uint32 index = used; index < used_; ++index) {
        records_.write(index, gpu_light_source{});
    }
    used_                 = used;
    stats_.dynamic_lights = used;
}

auto light_source_pool::record_uploads(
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
