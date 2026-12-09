module vw.gfx;

import std;

import vw.core;
import vulkan;
import :vk;

namespace vw::gfx {
namespace {

auto memory_type_for(
    vk::PhysicalDevice device, uint32 allowed_types, vk::MemoryPropertyFlags wanted
) -> uint32 {
    const vk::PhysicalDeviceMemoryProperties memory = device.getMemoryProperties();
    for (uint32 type = 0; type < memory.memoryTypeCount; ++type) {
        if ((allowed_types & (1U << type)) != 0 &&
            (memory.memoryTypes[type].propertyFlags & wanted) == wanted) {
            return type;
        }
    }
    throw std::runtime_error("no memory type fits the sun shadow map");
}

auto groups_of(
    int32 size
) -> uint32 {
    return (static_cast<uint32>(std::max(size, 0)) + sun_map_group - 1) / sun_map_group;
}

auto whole_side() -> sun_map_rect {
    constexpr auto side = static_cast<int32>(sun_map_side);
    return {{0, 0}, {side, side}};
}

auto grid_of(
    float64 along, float32 texel
) -> float32 {
    const float64 corner = (std::floor(along / texel) * texel) - along -
        (static_cast<float64>(sun_map_side / 2) * texel);
    return static_cast<float32>(corner);
}

}  // namespace

auto sun_map_version_of(
    vec3f toward,
    vec3i anchor,
    uint32 first_layer,
    const std::array<float32, sun_map_cascades>& texels
) -> gpu_sun_map_version {
    const vec3f light = math::length(toward) > 0.0F ? math::normalize(toward) : vec3f{0, 1, 0};
    const vec3f helper =
        std::abs(light.y) < 0.99F ? vec3f{0.0F, 1.0F, 0.0F} : vec3f{1.0F, 0.0F, 0.0F};
    const vec3f across = math::normalize(math::cross(helper, light));
    const vec3f up     = math::cross(light, across);

    const auto project = [&](vec3f axis) {
        return (static_cast<float64>(anchor.x) * axis.x) +
            (static_cast<float64>(anchor.y) * axis.y) + (static_cast<float64>(anchor.z) * axis.z);
    };

    gpu_sun_map_version version{
        .toward = vec4f{light.x, light.y, light.z, sun_map_above},
        .across = vec4f{across.x, across.y, across.z, sun_map_above + sun_map_below},
        .up     = vec4f{up.x, up.y, up.z, 0.0F},
        .anchor = vec4<int32>{anchor.x, anchor.y, anchor.z, static_cast<int32>(first_layer)},
    };
    for (uint32 cascade = 0; cascade < sun_map_cascades; ++cascade) {
        const float32 texel       = texels[cascade];
        version.cascades[cascade] = vec4f{
            grid_of(project(across), texel),
            grid_of(project(up), texel),
            texel,
            static_cast<float32>(sun_map_side),
        };
    }
    return version;
}

auto sun_map_plane(
    const gpu_sun_map_version& version, vec3f at
) -> vec3f {
    const vec3f across{version.across.x, version.across.y, version.across.z};
    const vec3f up{version.up.x, version.up.y, version.up.z};
    const vec3f light{version.toward.x, version.toward.y, version.toward.z};
    return {math::dot(at, across), math::dot(at, up), math::dot(at, light)};
}

auto sun_map_models_rect(
    const gpu_sun_map_version& version, std::span<const model_ray_entry> models, vec3i base
) -> sun_map_rect {
    const vec4f grid = version.cascades[0];
    const vec3f shift{
        static_cast<float32>(base.x - version.anchor.x),
        static_cast<float32>(base.y - version.anchor.y),
        static_cast<float32>(base.z - version.anchor.z),
    };

    vec2f low{std::numeric_limits<float32>::max(), std::numeric_limits<float32>::max()};
    vec2f high{std::numeric_limits<float32>::lowest(), std::numeric_limits<float32>::lowest()};
    bool any = false;
    for (const model_ray_entry& model : models) {
        for (uint32 corner = 0; corner < 8; ++corner) {
            const vec3f at{
                (corner & 1U) != 0 ? model.high.x : model.low.x,
                (corner & 2U) != 0 ? model.high.y : model.low.y,
                (corner & 4U) != 0 ? model.high.z : model.low.z,
            };
            const vec3f plane = sun_map_plane(version, at + shift);
            low               = {std::min(low.x, plane.x), std::min(low.y, plane.y)};
            high              = {std::max(high.x, plane.x), std::max(high.y, plane.y)};
            any               = true;
        }
    }
    if (!any) {
        return {};
    }

    constexpr auto side = static_cast<int32>(sun_map_side);
    const auto texel_of = [&](float32 along, float32 corner) {
        return static_cast<int32>(std::floor((along - corner) / grid.z));
    };
    sun_map_rect rect{
        {std::clamp(texel_of(low.x, grid.x) - 1, 0, side),
         std::clamp(texel_of(low.y, grid.y) - 1, 0, side)},
        {std::clamp(texel_of(high.x, grid.x) + 2, 0, side),
         std::clamp(texel_of(high.y, grid.y) + 2, 0, side)},
    };
    return rect.empty() ? sun_map_rect{} : rect;
}

auto sun_map_union(
    sun_map_rect a, sun_map_rect b
) -> sun_map_rect {
    if (a.empty()) {
        return b;
    }
    if (b.empty()) {
        return a;
    }
    return {
        {std::min(a.low.x, b.low.x), std::min(a.low.y, b.low.y)},
        {std::max(a.high.x, b.high.x), std::max(a.high.y, b.high.y)},
    };
}

auto sun_map_moved(
    const gpu_sun_map_version& version, vec3i eye, float32 share
) -> bool {
    const float32 reach = static_cast<float32>(sun_map_side) * sun_map_move_texel * share;
    const vec3i apart{eye.x - version.anchor.x, eye.y - version.anchor.y, eye.z - version.anchor.z};
    return static_cast<float32>(std::abs(apart.x)) > reach ||
        static_cast<float32>(std::abs(apart.y)) > reach ||
        static_cast<float32>(std::abs(apart.z)) > reach;
}

auto sun_map_moved_far(
    const gpu_sun_map_version& version, vec3i eye
) -> bool {
    return sun_map_moved(version, eye, sun_map_far_move);
}

auto sun_map_drifted(
    const gpu_sun_map_version& version, vec3f toward
) -> bool {
    const vec3f light = math::length(toward) > 0.0F ? math::normalize(toward) : vec3f{0, 1, 0};
    const vec3f held{version.toward.x, version.toward.y, version.toward.z};
    return math::dot(light, held) < 0.0F || math::length(math::cross(light, held)) > sun_map_drift;
}

auto sun_map_reaches(
    vec3i eye, vec3i chunk, bool whole_column
) -> bool {
    const auto near = [](int32 at, int32 low) {
        return at + sun_map_reach >= low && at - sun_map_reach < low + sun_map_chunk;
    };
    return near(eye.x, chunk.x * sun_map_chunk) && near(eye.z, chunk.z * sun_map_chunk) &&
        (whole_column || near(eye.y, chunk.y * sun_map_chunk));
}

auto sun_map_schedule::plan(
    bool fresh, bool wanted, uint32 frames
) -> step {
    const uint32 building = 1 - shown_;
    if (fresh || !has_shown_) {
        shown_     = building;
        next_      = 0;
        fade_      = 0;
        has_shown_ = true;
        return {
            .first_row = 0, .rows = sun_map_side, .swaps = true, .starts = true, .slot = building
        };
    }

    if (next_ == 0 && fade_ > 0) {
        --fade_;
        return {.slot = building};
    }
    if (next_ == 0 && !wanted) {
        return {.slot = building};
    }

    const uint32 slice = (sun_map_side + std::max(frames, 1U) - 1) / std::max(frames, 1U);
    const step taken{
        .first_row = next_,
        .rows      = std::min(slice, sun_map_side - next_),
        .swaps     = next_ + slice >= sun_map_side,
        .starts    = next_ == 0,
        .slot      = building,
    };
    next_ = taken.swaps ? 0 : next_ + slice;
    if (taken.swaps) {
        shown_ = building;
        fade_  = sun_map_fade_frames;
    }
    return taken;
}

auto sun_map_schedule::forget() -> void {
    next_      = 0;
    fade_      = 0;
    has_shown_ = false;
}

sun_shadow_map::sun_shadow_map(
    vulkan_context& context, vk::DescriptorPool descriptor_pool, const sun_map_layouts& layouts
)
    : context_(&context)
    , descriptor_pool_(descriptor_pool)
    , build_shader_(context, "shaders/sun_map_build.comp.spv", shader_type::COMPUTE) {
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
        "create sun shadow map sampler"
    );

    const std::array bindings{
        vk::DescriptorSetLayoutBinding{
            .binding         = 0,
            .descriptorType  = vk::DescriptorType::eUniformBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        },
        vk::DescriptorSetLayoutBinding{
            .binding         = 1,
            .descriptorType  = vk::DescriptorType::eStorageImage,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        },
        vk::DescriptorSetLayoutBinding{
            .binding         = 2,
            .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        },
    };
    set_layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "create sun shadow map set layout"
    );

    const std::array set_layouts{layouts.uniform, set_layout_, layouts.occupancy, layouts.models};
    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset     = 0,
        .size       = sizeof(sun_map_job),
    };
    layout_ = vk_must(
        device.createPipelineLayout({
            .setLayoutCount         = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts            = set_layouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges    = &push_range,
        }),
        "create sun shadow map pipeline layout"
    );
    pipeline_ = vk_must(
        device.createComputePipeline(
            nullptr, {.stage = build_shader_.get_stage_info(), .layout = layout_}
        ),
        "create sun shadow map pipeline"
    );

    for (auto& params : params_) {
        params = std::make_unique<uniform_buffer>(*context_, sizeof(gpu_sun_map_params));
    }
    create_image_();
    create_sets_();
}

sun_shadow_map::~sun_shadow_map() {
    const vk::Device device = context_->get_device();
    std::ignore             = device.freeDescriptorSets(descriptor_pool_, sets_);
    device.destroyPipeline(pipeline_);
    device.destroyPipelineLayout(layout_);
    device.destroyDescriptorSetLayout(set_layout_);
    device.destroyImageView(view_);
    device.destroyImage(image_);
    device.freeMemory(memory_);
    device.destroySampler(sampler_);
}

auto sun_shadow_map::create_image_() -> void {
    const vk::Device device = context_->get_device();

    vk::ImageCreateInfo image_info{};
    image_info.imageType     = vk::ImageType::e2D;
    image_info.extent        = vk::Extent3D{sun_map_side, sun_map_side, 1};
    image_info.mipLevels     = 1;
    image_info.arrayLayers   = sun_map_layers;
    image_info.format        = format;
    image_info.tiling        = vk::ImageTiling::eOptimal;
    image_info.initialLayout = vk::ImageLayout::eUndefined;
    image_info.usage         = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled;
    image_info.samples       = vk::SampleCountFlagBits::e1;
    image_info.sharingMode   = vk::SharingMode::eExclusive;
    image_ = vk_must(device.createImage(image_info), "create sun shadow map image");

    const vk::MemoryRequirements needs = device.getImageMemoryRequirements(image_);
    vk::MemoryAllocateInfo alloc_info{};
    alloc_info.allocationSize  = needs.size;
    alloc_info.memoryTypeIndex = memory_type_for(
        context_->get_physical_device(),
        needs.memoryTypeBits,
        vk::MemoryPropertyFlagBits::eDeviceLocal
    );
    memory_ = vk_must(device.allocateMemory(alloc_info), "allocate sun shadow map");
    vk_must(device.bindImageMemory(image_, memory_, 0), "bind sun shadow map");

    vk::ImageViewCreateInfo view_info{};
    view_info.image    = image_;
    view_info.viewType = vk::ImageViewType::e2DArray;
    view_info.format   = format;
    view_info.subresourceRange =
        vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, sun_map_layers};
    view_ = vk_must(device.createImageView(view_info), "create sun shadow map view");
}

auto sun_shadow_map::create_sets_() -> void {
    const vk::Device device = context_->get_device();
    const std::array<vk::DescriptorSetLayout, frames_in_flight> layouts{set_layout_, set_layout_};
    const std::vector<vk::DescriptorSet> allocated = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = frames_in_flight,
            .pSetLayouts        = layouts.data(),
        }),
        "allocate sun shadow map sets"
    );
    std::ranges::copy(allocated, sets_.begin());

    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        const vk::DescriptorBufferInfo params{
            params_[frame]->get_buffer(), 0, sizeof(gpu_sun_map_params)
        };
        const vk::DescriptorImageInfo stored{nullptr, view_, vk::ImageLayout::eGeneral};
        const vk::DescriptorImageInfo sampled{sampler_, view_, vk::ImageLayout::eGeneral};
        const std::array writes{
            vk::WriteDescriptorSet{
                .dstSet          = sets_[frame],
                .dstBinding      = 0,
                .descriptorCount = 1,
                .descriptorType  = vk::DescriptorType::eUniformBuffer,
                .pBufferInfo     = &params,
            },
            vk::WriteDescriptorSet{
                .dstSet          = sets_[frame],
                .dstBinding      = 1,
                .descriptorCount = 1,
                .descriptorType  = vk::DescriptorType::eStorageImage,
                .pImageInfo      = &stored,
            },
            vk::WriteDescriptorSet{
                .dstSet          = sets_[frame],
                .dstBinding      = 2,
                .descriptorCount = 1,
                .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo      = &sampled,
            },
        };
        device.updateDescriptorSets(writes, nullptr);
    }
}

auto sun_shadow_map::plan(
    const sun_map_view& view, const sun_map_settings& settings, float32 spread, uint32 frame
) -> void {
    jobs_.clear();

    const bool far    = schedule_.has_shown() && sun_map_moved_far(mirror_.shown, view.eye);
    stale_            = stale_ || view.world_changed;
    const bool wanted = stale_ || sun_map_drifted(mirror_.building, view.toward) ||
        sun_map_moved(mirror_.building, view.eye, sun_map_near_move);
    const auto taken = schedule_.plan(view.fresh || far, wanted, settings.frames);

    if (taken.starts) {
        stale_           = false;
        mirror_.building = sun_map_version_of(view.toward, view.eye, taken.slot * sun_map_cascades);
    }
    if (taken.rows > 0) {
        for (uint32 cascade = 0; cascade < sun_map_cascades; ++cascade) {
            jobs_.push_back({
                .job  = vec4<uint32>{sun_map_jobs::world, cascade, 0, 0},
                .rect = vec4<int32>{
                    0,
                    static_cast<int32>(taken.first_row),
                    static_cast<int32>(sun_map_side),
                    static_cast<int32>(taken.rows),
                },
            });
        }
    }
    if (taken.swaps) {
        mirror_.previous   = mirror_.shown;
        mirror_.shown      = mirror_.building;
        mirror_.shown.up.w = 1.0F;
    }
    mirror_.previous.up.w = schedule_.fade_share();

    mirror_.models =
        sun_map_version_of(view.toward, view.eye, sun_map_models, sun_map_model_texels);
    const sun_map_rect covered = sun_map_models_rect(mirror_.models, view.models, view.base);
    const sun_map_rect cleared = sun_map_union(covered, models_written_);
    models_written_            = covered;
    mirror_.models.cascades[1] = vec4f{
        static_cast<float32>(covered.low.x),
        static_cast<float32>(covered.low.y),
        static_cast<float32>(covered.high.x),
        static_cast<float32>(covered.high.y),
    };
    if (!cleared.empty()) {
        jobs_.push_back({
            .job  = vec4<uint32>{sun_map_jobs::models, 0, 0, 0},
            .rect = vec4<int32>{
                cleared.low.x,
                cleared.low.y,
                cleared.high.x - cleared.low.x,
                cleared.high.y - cleared.low.y,
            },
        });
    }

    mirror_.filter = vec4f{
        spread,
        std::max(settings.search, 0.0F),
        std::max(settings.sharpest, 0.0F),
        static_cast<float32>(view.tick & 63U),
    };
    params_[frame % frames_in_flight]->copy_from_struct(mirror_);
}

auto sun_shadow_map::record(
    vk::CommandBuffer cmd, const sun_map_sets& sets, uint32 frame
) -> void {
    const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, sun_map_layers};
    if (!laid_out_) {
        const vk::ImageMemoryBarrier first{
            .srcAccessMask       = {},
            .dstAccessMask       = vk::AccessFlagBits::eShaderWrite,
            .oldLayout           = vk::ImageLayout::eUndefined,
            .newLayout           = vk::ImageLayout::eGeneral,
            .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
            .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
            .image               = image_,
            .subresourceRange    = range,
        };
        cmd.pipelineBarrier(
            vk::PipelineStageFlagBits::eTopOfPipe,
            vk::PipelineStageFlagBits::eComputeShader,
            {},
            nullptr,
            nullptr,
            first
        );
        laid_out_ = true;
    } else {
        cmd.pipelineBarrier(
            vk::PipelineStageFlagBits::eComputeShader,
            vk::PipelineStageFlagBits::eComputeShader,
            {},
            vk::MemoryBarrier{
                .srcAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite,
                .dstAccessMask = vk::AccessFlagBits::eShaderWrite,
            },
            nullptr,
            nullptr
        );
    }

    if (!jobs_.empty()) {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline_);
        cmd.bindDescriptorSets(
            vk::PipelineBindPoint::eCompute,
            layout_,
            0,
            {sets.uniform, sets_[frame % frames_in_flight], sets.occupancy, sets.models},
            nullptr
        );
        for (const sun_map_job& job : jobs_) {
            cmd.pushConstants(
                layout_, vk::ShaderStageFlagBits::eCompute, 0, sizeof(sun_map_job), &job
            );
            cmd.dispatch(groups_of(job.rect.z), groups_of(job.rect.w), 1);
        }
    }

    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eComputeShader,
        vk::PipelineStageFlagBits::eComputeShader,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead,
        },
        nullptr,
        nullptr
    );
}

auto sun_shadow_map::forget() -> void {
    schedule_.forget();
    models_written_ = whole_side();
}

}  // namespace vw::gfx
