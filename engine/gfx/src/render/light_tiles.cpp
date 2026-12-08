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
    vec2<uint32> extent,
    uint32 words,
    uint32 lights,
    uint32 max_rays,
    uint32 scale,
    float32 min_contribution
) -> light_tiles_push {
    const vec2<uint32> tiles = light_tiles_of(extent);
    return light_tiles_push{
        .extent = vec4<uint32>{extent.x, extent.y, tiles.x, std::min(words, light_tile_most_words)},
        .lights =
            vec4<uint32>{
                lights, std::min(max_rays, light_most_traced), std::clamp(scale, 1U, 2U), 0
            },
        .tune = vec4f{min_contribution, 0.0F, 0.0F, 0.0F},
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
    vulkan_context& context,
    deletion_queue& deletion,
    vk::DescriptorPool descriptor_pool,
    vk::DescriptorSetLayout uniform,
    vk::Extent2D extent
)
    : context_(&context)
    , deletion_(&deletion)
    , descriptor_pool_(descriptor_pool)
    , extent_(extent)
    , shader_(context, "shaders/light_tiles.comp.spv", shader_type::COMPUTE) {
    const vk::Device device = context_->get_device();

    sampler_ = vk_must(
        device.createSampler({
            .magFilter    = vk::Filter::eNearest,
            .minFilter    = vk::Filter::eNearest,
            .mipmapMode   = vk::SamplerMipmapMode::eNearest,
            .addressModeU = vk::SamplerAddressMode::eClampToEdge,
            .addressModeV = vk::SamplerAddressMode::eClampToEdge,
            .addressModeW = vk::SamplerAddressMode::eClampToEdge,
        }),
        "create light tiles sampler"
    );

    const vk::DescriptorSetLayoutBinding depth_binding{
        .binding         = 0,
        .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags      = vk::ShaderStageFlagBits::eCompute,
    };
    input_layout_ = vk_must(
        device.createDescriptorSetLayout({.bindingCount = 1, .pBindings = &depth_binding}),
        "create light tiles input layout"
    );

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

    const std::array set_layouts{uniform, input_layout_, data_layout_};
    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset     = 0,
        .size       = sizeof(light_tiles_push),
    };
    layout_ = vk_must(
        device.createPipelineLayout({
            .setLayoutCount         = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts            = set_layouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges    = &push_range,
        }),
        "create light tiles pipeline layout"
    );
    pipeline_ = vk_must(
        device.createComputePipeline(
            nullptr, {.stage = shader_.get_stage_info(), .layout = layout_}
        ),
        "create light tiles pipeline"
    );

    const std::array own_layouts{input_layout_, data_layout_};
    const std::vector<vk::DescriptorSet> allocated = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = static_cast<uint32>(own_layouts.size()),
            .pSetLayouts        = own_layouts.data(),
        }),
        "allocate light tiles descriptor sets"
    );
    input_set_ = allocated[0];
    data_set_  = allocated[1];

    counters_ = std::make_unique<device_storage_buffer>(*context_, counter_bytes);
    for (auto& readback : readback_) {
        readback = std::make_unique<buffer>(
            *context_,
            counter_bytes,
            vk::BufferUsageFlagBits::eTransferDst,
            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
        );
    }
    create_buffers_();
}

light_tiles::~light_tiles() {
    const vk::Device device = context_->get_device();
    destroy_buffers_();
    std::ignore = device.freeDescriptorSets(descriptor_pool_, std::array{input_set_, data_set_});
    device.destroyPipeline(pipeline_);
    device.destroyPipelineLayout(layout_);
    device.destroyDescriptorSetLayout(data_layout_);
    device.destroyDescriptorSetLayout(input_layout_);
    device.destroySampler(sampler_);
}

auto light_tiles::mask_bytes() const -> vk::DeviceSize {
    const vec2<uint32> tiles = light_tiles_of(extent_of(extent_));
    return vk::DeviceSize{tiles.x} * tiles.y * light_tile_most_words * sizeof(uint32);
}

auto light_tiles::create_buffers_() -> void {
    masks_ = std::make_unique<device_storage_buffer>(*context_, mask_bytes());
    write_sets_();
}

auto light_tiles::destroy_buffers_() -> void {
    if (masks_ != nullptr) {
        deletion_->retire(std::move(masks_));
    }
}

auto light_tiles::resize(
    vk::Extent2D extent
) -> void {
    extent_ = extent;
    depth_  = nullptr;
    destroy_buffers_();
    create_buffers_();
}

auto light_tiles::bind_inputs(
    vk::ImageView depth
) -> void {
    depth_ = depth;
    write_sets_();
}

auto light_tiles::bind_lights(
    vk::Buffer lights
) -> void {
    lights_ = lights;
    write_sets_();
}

auto light_tiles::write_sets_() -> void {
    if (depth_ != nullptr) {
        const vk::DescriptorImageInfo image{
            sampler_, depth_, vk::ImageLayout::eShaderReadOnlyOptimal
        };
        context_->get_device().updateDescriptorSets(
            vk::WriteDescriptorSet{
                .dstSet          = input_set_,
                .dstBinding      = 0,
                .descriptorCount = 1,
                .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo      = &image,
            },
            nullptr
        );
    }
    if (lights_ == nullptr || masks_ == nullptr) {
        return;
    }
    const std::array<vk::DescriptorBufferInfo, data_bindings> buffers{{
        {lights_, 0, vk::WholeSize},
        {masks_->get_buffer(), 0, vk::WholeSize},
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

auto light_tiles::record(
    vk::CommandBuffer cmd, vk::DescriptorSet uniform, const light_tiles_push& push
) const -> void {
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eComputeShader,
        vk::PipelineStageFlagBits::eComputeShader,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderRead,
            .dstAccessMask = vk::AccessFlagBits::eShaderWrite,
        },
        nullptr,
        nullptr
    );
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline_);
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eCompute, layout_, 0, {uniform, input_set_, data_set_}, nullptr
    );
    cmd.pushConstants(
        layout_, vk::ShaderStageFlagBits::eCompute, 0, sizeof(light_tiles_push), &push
    );
    cmd.dispatch(push.extent.z, light_tiles_of(vec2<uint32>{push.extent.x, push.extent.y}).y, 1);
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eComputeShader,
        vk::PipelineStageFlagBits::eComputeShader,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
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
    stats_.map_reads     = ray[8];
    stats_.map_wrong     = ray[9];
}

auto light_tiles::mark_idle() -> void {
    const vec2<uint32> tiles = light_tiles_of({extent_.width, extent_.height});
    stats_                   = light_tile_stats{.tiles = tiles.x * tiles.y};
}

}  // namespace vw::gfx
