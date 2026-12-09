module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world;
import vw.gfx.window;
import :vk;

namespace vw::gfx {

namespace {

constexpr uint32 blob_counts_binding  = 2;
constexpr uint32 blob_indices_binding = 3;

}  // namespace

light_grid::light_grid(
    vulkan_context& context,
    deletion_queue& deletion,
    vk::DescriptorPool descriptor_pool,
    vk::DescriptorSetLayout light_set_layout,
    std::span<const vk::DescriptorSet> light_sets
)
    : context_(&context)
    , deletion_(&deletion)
    , descriptor_pool_(descriptor_pool)
    , light_set_layout_(light_set_layout) {
    std::ranges::copy_n(light_sets.begin(), frames_in_flight, light_sets_.begin());

    compute_shader_ =
        std::make_unique<shader>(*context_, "shaders/light_cull.comp.spv", shader_type::COMPUTE);

    create_params_ubos_();
    create_pipeline_();
}

light_grid::~light_grid() {
    const vk::Device device = context_->get_device();

    device.destroyPipeline(compute_pipeline_);
    device.destroyPipelineLayout(compute_pipeline_layout_);
    device.destroyDescriptorSetLayout(params_descriptor_set_layout_);

    if (descriptor_pool_) {
        static_cast<void>(device.freeDescriptorSets(descriptor_pool_, params_descriptor_sets_));
    }
}

auto light_grid::create_params_ubos_() -> void {
    const vk::DescriptorSetLayoutBinding params_binding{
        .binding         = 0,
        .descriptorType  = vk::DescriptorType::eUniformBuffer,
        .descriptorCount = 1,
        .stageFlags      = vk::ShaderStageFlagBits::eCompute,
    };

    params_descriptor_set_layout_ = vk_must(
        context_->get_device().createDescriptorSetLayout({
            .bindingCount = 1,
            .pBindings    = &params_binding,
        }),
        "create light cull params descriptor set layout"
    );

    std::array<vk::DescriptorSetLayout, frames_in_flight> layouts{};
    layouts.fill(params_descriptor_set_layout_);

    const auto sets = vk_must(
        context_->get_device().allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = frames_in_flight,
            .pSetLayouts        = layouts.data(),
        }),
        "allocate light cull params descriptor sets"
    );
    std::ranges::copy(sets, params_descriptor_sets_.begin());

    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        params_ubos_[frame] = std::make_unique<uniform_buffer>(
            *context_, static_cast<vk::DeviceSize>(sizeof(light_cull_ubo))
        );

        const vk::DescriptorBufferInfo buffer_info{
            .buffer = params_ubos_[frame]->get_buffer(),
            .offset = 0,
            .range  = sizeof(light_cull_ubo),
        };

        context_->get_device().updateDescriptorSets(
            vk::WriteDescriptorSet{
                .dstSet          = params_descriptor_sets_[frame],
                .dstBinding      = 0,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType  = vk::DescriptorType::eUniformBuffer,
                .pBufferInfo     = &buffer_info,
            },
            nullptr
        );
    }
}

auto light_grid::create_pipeline_() -> void {
    std::array<vk::DescriptorSetLayout, 2> set_layouts{
        params_descriptor_set_layout_,
        light_set_layout_,
    };

    compute_pipeline_layout_ = vk_must(
        context_->get_device().createPipelineLayout({
            .setLayoutCount = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts    = set_layouts.data(),
        }),
        "create light cull pipeline layout"
    );

    compute_pipeline_ = vk_must(
        context_->get_device().createComputePipeline(
            nullptr,
            {
                .stage  = compute_shader_->get_stage_info(),
                .layout = compute_pipeline_layout_,
            }
        ),
        "create light cull pipeline"
    );
}

auto light_grid::counts_size_() const -> vk::DeviceSize {
    return (static_cast<vk::DeviceSize>(cluster_count_) * sizeof(uint32)) +
        sizeof(cluster_readback::overflow_count);
}

auto light_grid::indices_size_() const -> vk::DeviceSize {
    return static_cast<vk::DeviceSize>(cluster_count_) * cap_ * sizeof(uint32);
}

auto light_grid::set_grid(
    const gfx::cluster_grid& grid, uint32 cap
) -> void {
    const uint32 clusters = grid.cluster_count();

    if (clusters != cluster_count_ || cap != cap_) {
        ++generation_;
    }

    grid_          = grid;
    cap_           = cap;
    cluster_count_ = clusters;
}

auto light_grid::rebuild_frame_(
    uint32 frame_index
) -> void {
    list_frame& lf = lists_[frame_index];

    auto new_counts  = std::make_unique<device_storage_buffer>(*context_, counts_size_());
    auto new_indices = std::make_unique<device_storage_buffer>(*context_, indices_size_());

    if (lf.counts) {
        deletion_->retire(std::exchange(lf.counts, std::move(new_counts)));
        deletion_->retire(std::exchange(lf.indices, std::move(new_indices)));
    } else {
        lf.counts  = std::move(new_counts);
        lf.indices = std::move(new_indices);
    }

    const vk::DescriptorBufferInfo counts_info{
        .buffer = lf.counts->get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };

    const vk::DescriptorBufferInfo indices_info{
        .buffer = lf.indices->get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };

    const std::array<vk::WriteDescriptorSet, 2> writes{
        vk::WriteDescriptorSet{
            .dstSet          = light_sets_[frame_index],
            .dstBinding      = blob_counts_binding,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &counts_info,
        },
        vk::WriteDescriptorSet{
            .dstSet          = light_sets_[frame_index],
            .dstBinding      = blob_indices_binding,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &indices_info,
        },
    };

    context_->get_device().updateDescriptorSets(writes, nullptr);

    rebuild_mirrors_(frame_index);
    lf.pending_valid    = false;
    built_[frame_index] = generation_;
}

auto light_grid::rebuild_mirrors_(
    uint32 frame_index
) -> void {
    list_frame& lf = lists_[frame_index];

    auto drop = [this](std::unique_ptr<storage_buffer>& slot) -> void {
        if (slot) {
            deletion_->retire(std::move(slot));
        }
    };

    drop(lf.counts_host);
    drop(lf.indices_host);

    if (readback_ == cluster_readback_level::off) {
        return;
    }

    lf.counts_host = std::make_unique<storage_buffer>(
        *context_, counts_size_(), vk::BufferUsageFlagBits::eTransferDst
    );

    if (readback_ == cluster_readback_level::full) {
        lf.indices_host = std::make_unique<storage_buffer>(
            *context_, indices_size_(), vk::BufferUsageFlagBits::eTransferDst
        );
    }
}

auto light_grid::set_readback(
    cluster_readback_level level
) -> void {
    if (level == readback_) {
        return;
    }

    readback_ = level;

    ++generation_;

    ready_.reset();

    for (auto& lf : lists_) {
        lf.pending_valid = false;
    }
}

auto light_grid::take_readback() -> std::optional<cluster_readback> {
    if (!ready_) {
        return std::nullopt;
    }

    auto out = std::move(*ready_);
    ready_.reset();

    return out;
}

auto light_grid::harvest_(
    uint32 frame_index
) -> void {
    list_frame& lf = lists_[frame_index];

    if (!lf.pending_valid) {
        return;
    }

    lf.pending_valid = false;

    const auto clusters = static_cast<std::size_t>(lf.pending.grid.cluster_count());

    if (lf.counts_host) {
        const std::size_t cluster_counts_bytes = clusters * sizeof(uint32);

        lf.pending.cluster_counts.resize(clusters);
        lf.counts_host->copy_to(lf.pending.cluster_counts.data(), cluster_counts_bytes);
        lf.counts_host->copy_to_struct(lf.pending.overflow_count, cluster_counts_bytes);
    }

    if (lf.indices_host) {
        lf.pending.indices.resize(clusters * lf.pending.cap);
        lf.indices_host->copy_to(
            lf.pending.indices.data(), clusters * lf.pending.cap * sizeof(uint32)
        );
    } else {
        lf.pending.indices.clear();
    }

    ready_ = std::move(lf.pending);
}

auto light_grid::write_params_(
    const mat4f& view, uint32 blob_count, uint32 frame_index
) -> void {
    light_cull_ubo ubo{
        .z_scale       = grid_.z_scale(),
        .z_bias        = grid_.z_bias(),
        .tile_size     = static_cast<float32>(grid_.tile_size),
        .slices        = static_cast<float32>(grid_.slices),
        .near_depth    = grid_.near_depth,
        .far_depth     = grid_.far_depth,
        .proj_x        = grid_.proj_x,
        .proj_y        = grid_.proj_y,
        .screen_width  = static_cast<float32>(grid_.screen_width),
        .screen_height = static_cast<float32>(grid_.screen_height),
        .tiles_x       = static_cast<float32>(grid_.tiles_x()),
        .tiles_y       = static_cast<float32>(grid_.tiles_y()),
        .cap           = cap_,
        .shape_count   = blob_count,
        .cluster_count = cluster_count_,
        .orthographic  = grid_.orthographic ? 1U : 0U,
    };

    std::memcpy(ubo.view, view.cptr(), sizeof(mat4f));

    params_ubos_[frame_index]->copy_from_struct(ubo);
}

auto light_grid::dispatch(
    vk::CommandBuffer cmd,
    vk::DescriptorSet light_set,
    const mat4f& view,
    std::span<const blob_data> blobs,
    uint32 frame_index
) -> void {
    if (cluster_count_ == 0) {
        return;
    }

    harvest_(frame_index);

    if (built_[frame_index] != generation_) {
        rebuild_frame_(frame_index);
    }

    list_frame& lf        = lists_[frame_index];
    const auto blob_count = static_cast<uint32>(blobs.size());

    write_params_(view, blob_count, frame_index);

    cmd.fillBuffer(lf.counts->get_buffer(), 0, counts_size_(), 0);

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

    if (blob_count > 0) {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, compute_pipeline_);
        cmd.bindDescriptorSets(
            vk::PipelineBindPoint::eCompute,
            compute_pipeline_layout_,
            0,
            {params_descriptor_sets_[frame_index], light_set},
            nullptr
        );
        cmd.dispatch(blob_count, grid_.slices, 1);
    }

    const bool reading_back = readback_ != cluster_readback_level::off;

    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eComputeShader,
        reading_back ?
            vk::PipelineStageFlagBits::eFragmentShader | vk::PipelineStageFlagBits::eComputeShader |
                vk::PipelineStageFlagBits::eTransfer :
            vk::PipelineStageFlagBits::eFragmentShader | vk::PipelineStageFlagBits::eComputeShader,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
            .dstAccessMask = reading_back ?
                vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eTransferRead :
                vk::AccessFlagBits::eShaderRead,
        },
        nullptr,
        nullptr
    );

    if (!reading_back) {
        return;
    }

    if (lf.counts_host) {
        cmd.copyBuffer(
            lf.counts->get_buffer(),
            lf.counts_host->get_buffer(),
            vk::BufferCopy{.size = counts_size_()}
        );
    }

    if (lf.indices_host) {
        cmd.copyBuffer(
            lf.indices->get_buffer(),
            lf.indices_host->get_buffer(),
            vk::BufferCopy{.size = indices_size_()}
        );
    }

    auto to_view_depth = [&view](const vec4f& point) -> gfx::view_depth_point {
        const vec4f in_view = view * vec4f{point.x, point.y, point.z, 1.0F};

        return gfx::view_depth_point{.x = in_view.x, .y = in_view.y, .depth = -in_view.z};
    };

    lf.pending.grid = grid_;
    lf.pending.cap  = cap_;
    lf.pending.columns.clear();
    lf.pending.columns.reserve(blobs.size());
    for (const blob_data& blob : blobs) {
        lf.pending.columns.push_back(
            gfx::view_capsule{
                .end_a  = to_view_depth(blob.cull_a),
                .end_b  = to_view_depth(blob.cull_b),
                .radius = blob.cull_a.w,
            }
        );
    }
    lf.pending_valid = true;
}

auto light_grid::get_cluster_count() const -> uint32 {
    return cluster_count_;
}

auto light_grid::get_cap() const -> uint32 {
    return cap_;
}

}  // namespace vw::gfx
