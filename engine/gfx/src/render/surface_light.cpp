module vw.gfx;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vulkan;
import :vk;

namespace vw::gfx {
namespace {

constexpr uint32 bindings     = 9;
constexpr uint32 group_pixels = 8;
constexpr uint32 group_cells  = 64;
constexpr std::array<uint32, 4> idle_work{0, 1, 1, 0};
constexpr uint32 mark_step            = 4;
constexpr uint32 resolve_step         = 2;
constexpr uint32 pick_row             = 1U << 12U;
constexpr vk::DeviceSize counter_size = 16;

auto compute_barrier(
    vk::CommandBuffer cmd,
    vk::PipelineStageFlags before = vk::PipelineStageFlagBits::eComputeShader,
    vk::PipelineStageFlags after  = vk::PipelineStageFlagBits::eComputeShader
) -> void {
    cmd.pipelineBarrier(
        before,
        after,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eMemoryWrite,
            .dstAccessMask = vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite,
        },
        nullptr,
        nullptr
    );
}

auto share_bits(
    float32 share
) -> uint32 {
    return static_cast<uint32>(std::lround(std::clamp(share, 0.0F, 1.0F) * 65535.0F));
}

auto send_areas(
    buffer& target, const auto& areas
) -> void {
    const auto header = areas.get_header();
    const auto words  = areas.get_words();
    target.copy_from_struct(header);
    target.copy_from(words.data(), words.size_bytes(), sizeof(header));
}

}  // namespace

surface_light::surface_light(
    vulkan_context& context,
    vk::DescriptorPool descriptor_pool,
    const surface_light_layouts& layouts,
    vk::Extent2D extent
)
    : context_(&context), descriptor_pool_(descriptor_pool) {
    resize(extent);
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
        "create surface light sampler"
    );

    std::array<vk::DescriptorSetLayoutBinding, bindings> held{};
    for (uint32 binding = 0; binding < bindings; ++binding) {
        held[binding] = {
            .binding         = binding,
            .descriptorType  = binding < sampled_bindings ?
                 vk::DescriptorType::eCombinedImageSampler :
                 binding == sampled_bindings ?
                 vk::DescriptorType::eStorageImage :
                 vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        };
    }
    set_layout_ = vk_must(
        device.createDescriptorSetLayout({.bindingCount = bindings, .pBindings = held.data()}),
        "create surface light layout"
    );

    const std::array set_layouts{layouts.uniform, set_layout_, layouts.occupancy, layouts.models};
    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset     = 0,
        .size       = sizeof(surface_light_push),
    };
    layout_ = vk_must(
        device.createPipelineLayout({
            .setLayoutCount         = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts            = set_layouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges    = &push_range,
        }),
        "create surface light pipeline layout"
    );

    constexpr std::array paths{
        "shaders/surface_mark.comp.spv",
        "shaders/surface_pick.comp.spv",
        "shaders/surface_update.comp.spv",
        "shaders/surface_resolve.comp.spv",
    };
    for (std::size_t i = 0; i < paths.size(); ++i) {
        shaders_[i]   = std::make_unique<shader>(context, paths[i], shader_type::COMPUTE);
        pipelines_[i] = vk_must(
            device.createComputePipeline(
                nullptr, {.stage = shaders_[i]->get_stage_info(), .layout = layout_}
            ),
            "create surface light pipeline"
        );
    }

    const std::vector<vk::DescriptorSetLayout> wanted(frames_in_flight, set_layout_);
    const auto allocated = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = frames_in_flight,
            .pSetLayouts        = wanted.data(),
        }),
        "allocate surface light sets"
    );
    std::ranges::copy(allocated, sets_.begin());

    cells_ = std::make_unique<device_storage_buffer>(
        *context_, vk::DeviceSize{surface_cell_slots} * surface_cell_bytes
    );
    counters_ = std::make_unique<device_storage_buffer>(*context_, counter_size);
    work_     = std::make_unique<device_storage_buffer>(
        *context_,
        sizeof(idle_work) + (vk::DeviceSize{surface_cell_slots} * sizeof(uint32)),
        vk::BufferUsageFlagBits::eIndirectBuffer
    );
    constexpr auto host =
        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    for (uint32 i = 0; i < frames_in_flight; ++i) {
        emitters_[i] = std::make_unique<buffer>(
            *context_,
            vk::DeviceSize{surface_emitter_capacity} * sizeof(gpu_surface_emitter),
            vk::BufferUsageFlagBits::eStorageBuffer,
            host
        );
        tiles_[i] = std::make_unique<buffer>(
            *context_,
            sizeof(surface_lit_tiles::header) + gathered_.get_lit_tiles().get_words().size_bytes(),
            vk::BufferUsageFlagBits::eStorageBuffer,
            host
        );
        near_buffers_[i] = std::make_unique<buffer>(
            *context_,
            sizeof(surface_near_lights::header) + (surface_near_lights::capacity * sizeof(uint32)),
            vk::BufferUsageFlagBits::eStorageBuffer,
            host
        );
        readback_[i] = std::make_unique<buffer>(
            *context_, counter_size, vk::BufferUsageFlagBits::eTransferDst, host
        );
    }
}

surface_light::~surface_light() {
    const vk::Device device = context_->get_device();
    destroy_render_target(*context_, light_);
    std::ignore = device.freeDescriptorSets(descriptor_pool_, sets_);
    for (const vk::Pipeline pipeline : pipelines_) {
        device.destroyPipeline(pipeline);
    }
    device.destroyPipelineLayout(layout_);
    device.destroyDescriptorSetLayout(set_layout_);
    device.destroySampler(sampler_);
}

auto surface_light::resize(
    vk::Extent2D extent
) -> void {
    destroy_render_target(*context_, light_);
    light_ = make_render_target(
        *context_,
        extent,
        light_format,
        vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
        vk::ImageAspectFlagBits::eColor
    );
}

auto surface_light::bind_inputs(
    vk::ImageView depth, vk::ImageView normal
) -> void {
    constexpr auto read_only = vk::ImageLayout::eShaderReadOnlyOptimal;
    const std::array<vk::DescriptorImageInfo, sampled_bindings + 1> images{{
        {sampler_, depth, read_only},
        {sampler_, normal, read_only},
        {nullptr, light_.view, vk::ImageLayout::eGeneral},
    }};
    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        const std::array<vk::DescriptorBufferInfo, 6> buffers{{
            {cells_->get_buffer(), 0, vk::WholeSize},
            {emitters_[frame]->get_buffer(), 0, vk::WholeSize},
            {counters_->get_buffer(), 0, vk::WholeSize},
            {tiles_[frame]->get_buffer(), 0, vk::WholeSize},
            {near_buffers_[frame]->get_buffer(), 0, vk::WholeSize},
            {work_->get_buffer(), 0, vk::WholeSize},
        }};
        const std::array writes{
            vk::WriteDescriptorSet{
                .dstSet          = sets_[frame],
                .dstBinding      = 0,
                .descriptorCount = sampled_bindings,
                .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo      = images.data(),
            },
            vk::WriteDescriptorSet{
                .dstSet          = sets_[frame],
                .dstBinding      = sampled_bindings,
                .descriptorCount = 1,
                .descriptorType  = vk::DescriptorType::eStorageImage,
                .pImageInfo      = &images[sampled_bindings],
            },
            vk::WriteDescriptorSet{
                .dstSet          = sets_[frame],
                .dstBinding      = sampled_bindings + 1,
                .descriptorCount = static_cast<uint32>(buffers.size()),
                .descriptorType  = vk::DescriptorType::eStorageBuffer,
                .pBufferInfo     = buffers.data(),
            },
        };
        context_->get_device().updateDescriptorSets(writes, nullptr);
    }
}

auto surface_light::gather(
    ecs::world& world,
    const material_levels& emission,
    std::span<const point_light_record> carried,
    vec3f eye_voxels,
    uint32 frame_slot
) -> void {
    gathered_.update(
        world,
        {
            .emission   = emission,
            .carried    = carried,
            .eye        = eye_voxels,
            .strength   = settings_.strength,
            .everywhere = settings_.bounce > 0.0F,
        }
    );
    const auto records = gathered_.get_records();
    stats_.emitters    = static_cast<uint32>(records.size());
    stats_.dropped     = gathered_.get_dropped();
    if (records.empty()) {
        stats_.cells   = 0;
        stats_.rays    = 0;
        stats_.refused = 0;
        return;
    }
    emitters_[frame_slot]->copy_from(records.data(), records.size_bytes());
    if (lit_sent_[frame_slot] != gathered_.get_lit_turn()) {
        lit_sent_[frame_slot] = gathered_.get_lit_turn();
        send_areas(*tiles_[frame_slot], gathered_.get_lit_tiles());
    }
    if (near_sent_[frame_slot] != gathered_.get_near_turn()) {
        near_sent_[frame_slot] = gathered_.get_near_turn();
        send_areas(*near_buffers_[frame_slot], gathered_.get_near_lights());
    }
}

auto surface_light::record(
    vk::CommandBuffer cmd,
    const surface_light_sets& sets,
    vec2<uint32> extent,
    uint32 frame_slot,
    bool denoised,
    uint32 ray_frame
) -> void {
    if (written_[frame_slot]) {
        std::array<uint32, 4> held{};
        readback_[frame_slot]->copy_to(held.data(), sizeof(held));
        stats_.cells   = held[0];
        stats_.rays    = held[1];
        stats_.refused = held[2];
    }

    constexpr auto compute  = vk::PipelineStageFlagBits::eComputeShader;
    constexpr auto transfer = vk::PipelineStageFlagBits::eTransfer;
    compute_barrier(cmd, compute | transfer, transfer);
    if (!cleared_) {
        cmd.fillBuffer(cells_->get_buffer(), 0, vk::WholeSize, 0);
        cleared_ = true;
    }
    cmd.fillBuffer(counters_->get_buffer(), 0, vk::WholeSize, 0);
    cmd.updateBuffer(work_->get_buffer(), 0, sizeof(idle_work), idle_work.data());
    compute_barrier(cmd, transfer, compute);

    const surface_emitter_change& changed = gathered_.get_change();
    surface_light_push push{
        .extent = {extent.x, extent.y, ++frame_, stats_.emitters},
        .tune =
            {
                settings_.bounce,
                std::clamp(settings_.memory, 1.0F, 255.0F),
                settings_.bounce_reach,
                std::max(settings_.exact_reach, 1.0F),
            },
        .rays =
            {
                denoised ? 1U : 0U,
                ray_frame,
                share_bits(settings_.fill) | (share_bits(settings_.world_fill) << 16U),
                std::bit_cast<uint32>(std::clamp(settings_.field_shadow, 0.0F, 1.0F)),
            },
        .changed_low  = {changed.low.x, changed.low.y, changed.low.z, 0.0F},
        .changed_high = {changed.high.x, changed.high.y, changed.high.z, 0.0F},
    };
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eCompute,
        layout_,
        0,
        {sets.uniform, sets_[frame_slot], sets.occupancy, sets.models},
        nullptr
    );
    const auto start = [&](std::size_t stage) -> void {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipelines_[stage]);
        cmd.pushConstants(layout_, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push), &push);
    };
    const auto run = [&](std::size_t stage, uint32 x, uint32 y) -> void {
        start(stage);
        cmd.dispatch(x, y, 1);
        compute_barrier(cmd);
    };
    const auto groups = [](uint32 pixels, uint32 step) -> uint32 {
        const uint32 span = step * group_pixels;
        return (pixels + span - 1) / span;
    };
    run(0, groups(extent.x, mark_step), groups(extent.y, mark_step));
    run(1, pick_row / group_cells, surface_cell_slots / pick_row);
    compute_barrier(cmd, compute, compute | vk::PipelineStageFlagBits::eDrawIndirect);
    start(2);
    cmd.dispatchIndirect(work_->get_buffer(), 0);
    compute_barrier(cmd);
    run(3, groups(extent.x, resolve_step), groups(extent.y, resolve_step));

    compute_barrier(cmd, compute, transfer);
    cmd.copyBuffer(
        counters_->get_buffer(),
        readback_[frame_slot]->get_buffer(),
        vk::BufferCopy{.srcOffset = 0, .dstOffset = 0, .size = counter_size}
    );
    cmd.pipelineBarrier(
        transfer,
        vk::PipelineStageFlagBits::eHost,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eHostRead,
        },
        nullptr,
        nullptr
    );
    written_[frame_slot] = true;
}

}  // namespace vw::gfx
