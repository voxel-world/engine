module vw.gfx;

import std;

import vw.core;
import vulkan;
import :vk;

namespace vw::gfx {
namespace {

constexpr vk::DeviceSize counter_bytes = vk::DeviceSize{light_counter::count} * sizeof(uint32);

}  // namespace

auto light_tiles_of(
    vec2<uint32> extent
) -> vec2<uint32> {
    return {
        (extent.x + light_tile_size - 1) / light_tile_size,
        (extent.y + light_tile_size - 1) / light_tile_size,
    };
}

auto light_tiles_push_of(
    vec2<uint32> extent, uint32 words, uint32 lights, uint32 keep, float32 min_contribution
) -> light_tiles_push {
    const vec2<uint32> tiles = light_tiles_of(extent);
    return light_tiles_push{
        .extent = vec4<uint32>{extent.x, extent.y, tiles.x, std::min(words, light_tile_most_words)},
        .lights = vec4<uint32>{lights, std::min(keep, light_tile_keep_most), 0, 0},
        .tune   = vec4f{min_contribution, 0.0F, 0.0F, 0.0F},
    };
}

auto light_bucket_of(
    uint32 count
) -> uint32 {
    if (count == 0) {
        return 0;
    }
    return std::min(static_cast<uint32>(std::bit_width(count)), light_bucket_count - 1);
}

auto light_bucket_floor(
    uint32 bucket
) -> uint32 {
    return bucket == 0 ? 0U : 1U << (bucket - 1);
}

auto light_tile_touches(
    vec3f low, vec3f high, vec3f centre, float32 radius
) -> bool {
    const vec3f outside{
        std::max(low.x - centre.x, 0.0F) + std::max(centre.x - high.x, 0.0F),
        std::max(low.y - centre.y, 0.0F) + std::max(centre.y - high.y, 0.0F),
        std::max(low.z - centre.z, 0.0F) + std::max(centre.z - high.z, 0.0F),
    };
    return math::dot(outside, outside) <= radius * radius;
}

light_tiles::light_tiles(
    vulkan_context& context, vk::DescriptorPool descriptor_pool, vk::Extent2D extent
)
    : context_(&context), descriptor_pool_(descriptor_pool), extent_(extent) {
    const vk::Device device = context_->get_device();

    std::array<vk::DescriptorSetLayoutBinding, data_bindings> data{};
    for (uint32 binding = 0; binding < data_bindings; ++binding) {
        data[binding] = {
            .binding         = binding,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        };
    }
    data_layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(data.size()),
            .pBindings    = data.data(),
        }),
        "create light tiles data layout"
    );

    const std::vector<vk::DescriptorSet> allocated = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = 1,
            .pSetLayouts        = &data_layout_,
        }),
        "allocate light tiles descriptor set"
    );
    data_set_ = allocated[0];

    counters_ = std::make_unique<device_storage_buffer>(*context_, counter_bytes);
    for (auto& readback : readback_) {
        readback = std::make_unique<buffer>(
            *context_,
            counter_bytes,
            vk::BufferUsageFlagBits::eTransferDst,
            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
        );
    }
}

light_tiles::~light_tiles() {
    const vk::Device device = context_->get_device();
    std::ignore             = device.freeDescriptorSets(descriptor_pool_, data_set_);
    device.destroyDescriptorSetLayout(data_layout_);
}

auto light_tiles::resize(
    vk::Extent2D extent
) -> void {
    extent_ = extent;
}

auto light_tiles::bind_lights(
    vk::Buffer lights
) -> void {
    lights_ = lights;
    write_sets_();
}

auto light_tiles::write_sets_() -> void {
    if (lights_ == nullptr) {
        return;
    }
    const std::array<vk::DescriptorBufferInfo, data_bindings> buffers{{
        {lights_, 0, vk::WholeSize},
        {counters_->get_buffer(), 0, vk::WholeSize},
    }};
    context_->get_device().updateDescriptorSets(
        vk::WriteDescriptorSet{
            .dstSet          = data_set_,
            .dstBinding      = 0,
            .descriptorCount = data_bindings,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = buffers.data(),
        },
        nullptr
    );
}

auto light_tiles::clear_counters(
    vk::CommandBuffer cmd
) const -> void {
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eComputeShader | vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eTransfer,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite |
                vk::AccessFlagBits::eTransferRead,
            .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        },
        nullptr,
        nullptr
    );
    cmd.fillBuffer(counters_->get_buffer(), 0, counter_bytes, 0);
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eComputeShader,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite,
        },
        nullptr,
        nullptr
    );
}

auto light_tiles::record_readback(
    vk::CommandBuffer cmd, uint32 frame
) -> void {
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eComputeShader,
        vk::PipelineStageFlagBits::eTransfer,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
            .dstAccessMask = vk::AccessFlagBits::eTransferRead,
        },
        nullptr,
        nullptr
    );
    cmd.copyBuffer(
        counters_->get_buffer(),
        readback_[frame]->get_buffer(),
        vk::BufferCopy{.size = counter_bytes}
    );
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        vk::PipelineStageFlagBits::eHost,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eHostRead,
        },
        nullptr,
        nullptr
    );
    pending_[frame] = true;
}

auto light_tiles::collect_stats(
    uint32 frame
) -> void {
    if (!pending_[frame]) {
        return;
    }
    pending_[frame] = false;

    std::array<uint32, light_counter::count> values{};
    readback_[frame]->copy_to(values.data(), counter_bytes);
    stats_.rays      = values[light_counter::rays];
    stats_.lit_tiles = values[light_counter::lit_tiles];
    stats_.most      = values[light_counter::most];
    stats_.tiles     = values[light_counter::tiles];
    for (uint32 bucket = 0; bucket < light_bucket_count; ++bucket) {
        stats_.buckets[bucket] = values[light_counter::buckets + bucket];
    }
    const auto* ray      = values.data() + light_counter::first_ray;
    stats_.lit_rays      = ray[0];
    stats_.rock_rays     = ray[1];
    stats_.model_rays    = ray[2];
    stats_.steps         = ray[3];
    stats_.lit_steps     = ray[4];
    stats_.model_nodes   = ray[5];
    stats_.model_tests   = ray[6];
    stats_.model_entries = ray[7];
}

auto light_tiles::mark_idle() -> void {
    const vec2<uint32> tiles = light_tiles_of({extent_.width, extent_.height});
    stats_                   = light_tile_stats{.tiles = tiles.x * tiles.y};
}

}  // namespace vw::gfx
