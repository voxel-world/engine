module vw.gfx;

import std;
import vulkan;
import vw.core;
import :vk;

namespace vw::gfx {
namespace {

constexpr vk::ShaderStageFlags readers =
    vk::ShaderStageFlagBits::eCompute | vk::ShaderStageFlagBits::eFragment;

constexpr vk::PipelineStageFlags reading_stages =
    vk::PipelineStageFlagBits::eComputeShader | vk::PipelineStageFlagBits::eFragmentShader;

auto offset_of(
    int32 value
) -> uint32 {
    return static_cast<uint32>(value + candidate_offset_zero) & 0xFFFFU;
}

auto value_of(
    uint32 offset
) -> int32 {
    return static_cast<int32>(offset & 0xFFFFU) - candidate_offset_zero;
}

auto floor_div(
    int32 value, int32 by
) -> int32 {
    return value >= 0 ? value / by : -((-value + by - 1) / by);
}

}  // namespace

auto pack_light_candidate(
    const light_candidate_face& face, vec3i anchor, float32 pdf
) -> gpu_light_candidate {
    const vec3i relative = face.cell - anchor;
    return {
        .where = offset_of(relative.x) | (offset_of(relative.y) << 16U),
        .what  = offset_of(relative.z) | (static_cast<uint32>(face.facing) << 16U) |
            (static_cast<uint32>(face.level) << 19U),
        .pdf = pdf,
    };
}

auto pack_light_candidate(
    uint32 light, float32 pdf
) -> gpu_light_candidate {
    return {.where = light, .what = candidate_dynamic, .pdf = pdf};
}

auto unpack_light_candidate(
    const gpu_light_candidate& candidate, vec3i anchor
) -> std::variant<light_candidate_face, uint32> {
    if ((candidate.what & candidate_dynamic) != 0) {
        return candidate.where;
    }
    return light_candidate_face{
        .cell = anchor +
            vec3i{
                value_of(candidate.where),
                value_of(candidate.where >> 16U),
                value_of(candidate.what)
            },
        .facing = static_cast<spatial::cube::face>((candidate.what >> 16U) & 7U),
        .level  = static_cast<uint8>((candidate.what >> 19U) & 255U),
    };
}

auto light_candidate_point(
    vec3f voxel, vec3f normal
) -> vec3f {
    return voxel + (normal * candidate_receiver_lift);
}

auto light_candidate_page(
    vec3f point
) -> vec3i {
    const auto side = static_cast<float32>(candidate_page_side);
    return {
        static_cast<int32>(std::floor(point.x / side)),
        static_cast<int32>(std::floor(point.y / side)),
        static_cast<int32>(std::floor(point.z / side)),
    };
}

auto light_candidate_cell(
    vec3i page
) -> uint32 {
    constexpr int32 side = candidate_table_side;
    const auto wrap      = [](int32 value) { return ((value % side) + side) % side; };
    return static_cast<uint32>(wrap(page.x) + (side * (wrap(page.y) + (side * wrap(page.z)))));
}

auto light_candidate_in_reach(
    vec3i page, vec3i eye_chunk
) -> bool {
    constexpr int32 pages_per_chunk = emitter_chunk_side / candidate_page_side;
    const vec3i chunk{
        floor_div(page.x, pages_per_chunk),
        floor_div(page.y, pages_per_chunk),
        floor_div(page.z, pages_per_chunk),
    };
    const vec3i apart = chunk - eye_chunk;
    return std::max({std::abs(apart.x), std::abs(apart.y), std::abs(apart.z)}) <=
        direct_radius_chunks;
}

auto direct_zone(
    vec3f from_eye
) -> float32 {
    const float32 apart =
        std::max({std::abs(from_eye.x), std::abs(from_eye.y), std::abs(from_eye.z)});
    const auto reach = static_cast<float32>(direct_radius_chunks * emitter_chunk_side);
    return std::clamp((reach - apart) / direct_fade_voxels, 0.0F, 1.0F);
}

auto light_candidate_anchor(
    vec3i page
) -> vec3i {
    return page * candidate_page_side;
}

light_candidates::light_candidates(
    vulkan_context& context,
    vk::DescriptorPool descriptor_pool,
    const light_candidates_layouts& layouts
)
    : context_{&context}, descriptor_pool_{descriptor_pool} {
    table_ = std::make_unique<device_storage_buffer>(
        context, vk::DeviceSize{candidate_table_cells} * sizeof(uint32)
    );
    args_ = std::make_unique<device_storage_buffer>(
        context, sizeof(gpu_candidate_args), vk::BufferUsageFlagBits::eIndirectBuffer
    );
    pages_ = std::make_unique<device_storage_buffer>(
        context, vk::DeviceSize{candidate_page_limit} * 4 * sizeof(int32)
    );
    candidates_ = std::make_unique<device_storage_buffer>(
        context,
        vk::DeviceSize{candidate_page_limit} * candidates_per_page * sizeof(gpu_light_candidate)
    );
    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        readback_[frame] = std::make_unique<buffer>(
            context,
            sizeof(gpu_candidate_args),
            vk::BufferUsageFlagBits::eTransferDst,
            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
        );
        read_[frame] = static_cast<const gpu_candidate_args*>(readback_[frame]->map());
    }

    create_layouts_();
    create_pipelines_(layouts);
    write_buffers_();
}

light_candidates::~light_candidates() {
    const vk::Device device = context_->get_device();
    device.destroyPipeline(mark_);
    device.destroyPipeline(fill_);
    device.destroyPipelineLayout(pipeline_layout_);
    if (descriptor_pool_) {
        static_cast<void>(device.freeDescriptorSets(descriptor_pool_, {set_, read_set_}));
    }
    device.destroyDescriptorSetLayout(layout_);
    device.destroyDescriptorSetLayout(read_layout_);
    device.destroySampler(sampler_);
}

auto light_candidates::create_layouts_() -> void {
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
        "create light candidate sampler"
    );

    std::array<vk::DescriptorSetLayoutBinding, sampled_inputs + 4> bindings{};
    for (uint32 binding = 0; binding < bindings.size(); ++binding) {
        bindings[binding] = vk::DescriptorSetLayoutBinding{
            .binding         = binding,
            .descriptorType  = binding < sampled_inputs ?
                 vk::DescriptorType::eCombinedImageSampler :
                 vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        };
    }
    layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "create light candidate set layout"
    );

    const std::array read_bindings{
        vk::DescriptorSetLayoutBinding{
            .binding         = 0,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = readers,
        },
        vk::DescriptorSetLayoutBinding{
            .binding         = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = readers,
        },
    };
    read_layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(read_bindings.size()),
            .pBindings    = read_bindings.data(),
        }),
        "create light candidate read layout"
    );

    const std::array set_layouts{layout_, read_layout_};
    const auto sets = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts        = set_layouts.data(),
        }),
        "allocate light candidate sets"
    );
    set_      = sets[0];
    read_set_ = sets[1];
}

auto light_candidates::create_pipelines_(
    const light_candidates_layouts& layouts
) -> void {
    const vk::Device device = context_->get_device();

    mark_shader_ = std::make_unique<shader>(
        *context_, "shaders/light_candidates_mark.comp.spv", shader_type::COMPUTE
    );
    fill_shader_ = std::make_unique<shader>(
        *context_, "shaders/light_candidates.comp.spv", shader_type::COMPUTE
    );

    const std::array set_layouts{
        layouts.uniform,
        layout_,
        layouts.vacant,
        layouts.lights,
        layouts.emitters,
    };
    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset     = 0,
        .size       = sizeof(light_candidates_push),
    };
    pipeline_layout_ = vk_must(
        device.createPipelineLayout({
            .setLayoutCount         = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts            = set_layouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges    = &push_range,
        }),
        "create light candidate pipeline layout"
    );

    mark_ = vk_must(
        device.createComputePipeline(
            nullptr, {.stage = mark_shader_->get_stage_info(), .layout = pipeline_layout_}
        ),
        "create light candidate mark pipeline"
    );
    fill_ = vk_must(
        device.createComputePipeline(
            nullptr, {.stage = fill_shader_->get_stage_info(), .layout = pipeline_layout_}
        ),
        "create light candidate fill pipeline"
    );
}

auto light_candidates::write_buffers_() -> void {
    const auto whole = [](const device_storage_buffer& source) {
        return vk::DescriptorBufferInfo{
            .buffer = source.get_buffer(), .offset = 0, .range = vk::WholeSize
        };
    };
    const std::array own{whole(*table_), whole(*args_), whole(*pages_), whole(*candidates_)};
    const std::array read{whole(*table_), whole(*candidates_)};

    const std::array writes{
        vk::WriteDescriptorSet{
            .dstSet          = set_,
            .dstBinding      = sampled_inputs,
            .descriptorCount = static_cast<uint32>(own.size()),
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = own.data(),
        },
        vk::WriteDescriptorSet{
            .dstSet          = read_set_,
            .dstBinding      = 0,
            .descriptorCount = static_cast<uint32>(read.size()),
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = read.data(),
        },
    };
    context_->get_device().updateDescriptorSets(writes, nullptr);
}

auto light_candidates::bind_inputs(
    const light_candidates_inputs& inputs
) -> void {
    const std::array<vk::DescriptorImageInfo, sampled_inputs> sampled{{
        {sampler_, inputs.depth, vk::ImageLayout::eShaderReadOnlyOptimal},
        {sampler_, inputs.normal, vk::ImageLayout::eShaderReadOnlyOptimal},
    }};
    context_->get_device().updateDescriptorSets(
        vk::WriteDescriptorSet{
            .dstSet          = set_,
            .dstBinding      = 0,
            .descriptorCount = sampled_inputs,
            .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo      = sampled.data(),
        },
        nullptr
    );
}

auto light_candidates::record(
    vk::CommandBuffer cmd,
    const light_candidates_sets& sets,
    const light_candidates_push& push,
    uint32 frame
) -> void {
    if (recorded_[frame]) {
        const gpu_candidate_args& counted = *read_[frame];
        stats_.pages                      = std::min(counted.pages, candidate_page_limit);
        stats_.overflowed                 = counted.pages - stats_.pages;
    }

    cmd.pipelineBarrier(
        reading_stages | vk::PipelineStageFlagBits::eDrawIndirect,
        vk::PipelineStageFlagBits::eTransfer,
        {},
        vk::MemoryBarrier{
            .srcAccessMask =
                vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eIndirectCommandRead,
            .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        },
        nullptr,
        nullptr
    );
    cmd.fillBuffer(table_->get_buffer(), 0, vk::WholeSize, 0);
    const gpu_candidate_args empty{};
    cmd.updateBuffer(args_->get_buffer(), 0, sizeof(gpu_candidate_args), &empty);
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

    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eCompute, pipeline_layout_, 0, {sets.uniform, set_}, nullptr
    );
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eCompute, pipeline_layout_, 3, {sets.lights, sets.emitters}, nullptr
    );
    cmd.pushConstants(
        pipeline_layout_, vk::ShaderStageFlagBits::eCompute, 0, sizeof(light_candidates_push), &push
    );

    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, mark_);
    const uint32 cover_x = (push.frame.x + 1) / 2;
    const uint32 cover_y = (push.frame.y + 1) / 2;
    cmd.dispatch(
        (cover_x + group_size - 1) / group_size, (cover_y + group_size - 1) / group_size, 1
    );

    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eComputeShader,
        vk::PipelineStageFlagBits::eComputeShader | vk::PipelineStageFlagBits::eDrawIndirect,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
            .dstAccessMask =
                vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eIndirectCommandRead,
        },
        nullptr,
        nullptr
    );

    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, fill_);
    cmd.dispatchIndirect(args_->get_buffer(), 0);

    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eComputeShader,
        reading_stages | vk::PipelineStageFlagBits::eTransfer,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eTransferRead,
        },
        nullptr,
        nullptr
    );
    cmd.copyBuffer(
        args_->get_buffer(),
        readback_[frame]->get_buffer(),
        vk::BufferCopy{.size = sizeof(gpu_candidate_args)}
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
    recorded_[frame] = true;
}

}  // namespace vw::gfx
