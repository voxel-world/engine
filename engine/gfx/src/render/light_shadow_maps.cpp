module vw.gfx;

import std;

import vw.core;
import vulkan;
import :vk;

namespace vw::gfx {
namespace {

constexpr vk::DeviceSize first_bytes = vk::DeviceSize{1} << 20U;
constexpr vk::DeviceSize table_bytes =
    (light_shadow_lights * sizeof(uint32)) + (light_shadow_lights * sizeof(vec2<uint32>));

struct model_key {
    uint32 id = 0;
    const model_ray_entry* entry = nullptr;
};

auto keyed_models(std::span<const model_ray_entry> entries, std::vector<model_key>& out) -> void {
    out.clear();
    for (const model_ray_entry& entry : entries) {
        out.push_back({.id = entry.ray.volume.z, .entry = &entry});
    }
    std::ranges::sort(out, {}, &model_key::id);
}

auto same_model(const model_ray_entry& a, const model_ray_entry& b) -> bool {
    return a.ray.volume == b.ray.volume && a.low == b.low && a.high == b.high &&
        std::memcmp(&a.ray.to_model, &b.ray.to_model, sizeof(a.ray.to_model)) == 0;
}

}  // namespace

auto light_shadow_side(
    float32 range, const light_shadow_settings& settings
) -> uint32 {
    const float32 texel  = std::max(settings.texel, 1.0e-3F);
    const float32 wanted = std::numbers::pi_v<float32> * 0.5F * std::max(range, 0.0F) / texel;
    const auto rounded   = static_cast<uint32>(std::ceil(wanted / light_shadow_group)) * light_shadow_group;
    const uint32 least   = std::max(settings.least_side, light_shadow_group);
    return std::clamp(rounded, least, std::max(settings.most_side, least));
}

auto light_shadow_bytes(
    uint32 lights, uint32 side
) -> vk::DeviceSize {
    return vk::DeviceSize{lights} * light_shadow_faces * side * side * sizeof(gpu_shadow_texel);
}

auto light_shadow_block(
    vec3i low, uint32 level
) -> uint32 {
    const auto biased = [&](int32 axis) {
        return static_cast<uint32>(low[axis] + light_shadow_block_bias);
    };
    return biased(0) | (biased(1) << 9U) | (biased(2) << 18U) | (level << 27U);
}

auto light_shadow_index(
    uint32 light, uint32 side, uint32 face, vec2<uint32> at
) -> uint32 {
    return ((((light * light_shadow_faces) + face) * side) + at.y) * side + at.x;
}

auto light_shadow_touched(
    const light_shadow_key& light, const light_shadow_box& box
) -> bool {
    const float32 reach = light.range + light_shadow_reach;
    float32 apart       = 0.0F;
    for (int32 axis = 0; axis < 3; ++axis) {
        const float32 at   = light.position[axis];
        const float32 near = std::clamp(at, box.low[axis], box.high[axis]);
        apart += (at - near) * (at - near);
    }
    return apart <= reach * reach;
}

auto light_shadow_moved_models(
    std::span<const model_ray_entry> before,
    std::span<const model_ray_entry> after,
    vec3f offset,
    std::vector<light_shadow_box>& out
) -> void {
    thread_local std::vector<model_key> old_keys;
    thread_local std::vector<model_key> new_keys;
    keyed_models(before, old_keys);
    keyed_models(after, new_keys);
    const auto boxed = [&](const model_ray_entry& entry) {
        out.push_back({.low = entry.low + offset, .high = entry.high + offset});
    };
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < old_keys.size() || j < new_keys.size()) {
        if (j == new_keys.size() || (i < old_keys.size() && old_keys[i].id < new_keys[j].id)) {
            boxed(*old_keys[i++].entry);
        } else if (i == old_keys.size() || new_keys[j].id < old_keys[i].id) {
            boxed(*new_keys[j++].entry);
        } else {
            const model_ray_entry& was = *old_keys[i++].entry;
            const model_ray_entry& now = *new_keys[j++].entry;
            if (!same_model(was, now)) {
                boxed(was);
                boxed(now);
            }
        }
    }
}

auto light_shadow_cache::forget() -> void {
    slots_.clear();
    side_ = 0;
}

auto light_shadow_cache::plan(
    std::span<const light_shadow_key> lights,
    uint32 side,
    vec3i base,
    std::span<const light_shadow_box> dirty
) -> const light_shadow_plan& {
    if (side != side_ || base != base_) {
        slots_.clear();
        side_ = side;
        base_ = base;
    }
    for (std::optional<light_shadow_key>& held : slots_) {
        if (held && std::ranges::any_of(dirty, [&](const light_shadow_box& box) {
                return light_shadow_touched(*held, box);
            })) {
            held.reset();
        }
    }

    constexpr uint32 none = std::numeric_limits<uint32>::max();
    plan_.slots.assign(lights.size(), none);
    plan_.builds.clear();
    claimed_.assign(slots_.size(), false);
    for (std::size_t light = 0; light < lights.size(); ++light) {
        for (std::size_t slot = 0; slot < slots_.size(); ++slot) {
            if (!claimed_[slot] && slots_[slot] == lights[light]) {
                claimed_[slot]     = true;
                plan_.slots[light] = static_cast<uint32>(slot);
                break;
            }
        }
    }
    const auto unclaimed = [&](bool empty) {
        for (std::size_t slot = 0; slot < slots_.size(); ++slot) {
            if (!claimed_[slot] && (!empty || !slots_[slot].has_value())) {
                return slot;
            }
        }
        return slots_.size();
    };
    for (std::size_t light = 0; light < lights.size(); ++light) {
        if (plan_.slots[light] != none) {
            continue;
        }
        std::size_t slot = unclaimed(true);
        if (slot == slots_.size()) {
            slot = unclaimed(false);
        }
        if (slot == slots_.size()) {
            slots_.emplace_back();
            claimed_.push_back(false);
        }
        slots_[slot]       = lights[light];
        claimed_[slot]     = true;
        plan_.slots[light] = static_cast<uint32>(slot);
        plan_.builds.push_back({static_cast<uint32>(light), static_cast<uint32>(slot)});
    }
    plan_.capacity = static_cast<uint32>(slots_.size());
    return plan_;
}

light_shadow_maps::light_shadow_maps(
    vulkan_context& context,
    deletion_queue& deletion,
    vk::DescriptorPool descriptor_pool,
    const light_shadow_layouts& layouts
)
    : context_(&context)
    , deletion_(&deletion)
    , descriptor_pool_(descriptor_pool)
    , shader_(context, "shaders/light_shadow_maps.comp.spv", shader_type::COMPUTE) {
    const vk::Device device = context_->get_device();

    const std::array bindings{
        vk::DescriptorSetLayoutBinding{
            .binding         = 0,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        },
        vk::DescriptorSetLayoutBinding{
            .binding         = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        },
    };
    set_layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "create light shadow layout"
    );

    const std::array set_layouts{
        layouts.uniform, layouts.tiles, set_layout_, layouts.occupancy, layouts.models
    };
    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset     = 0,
        .size       = sizeof(light_shadow_push),
    };
    layout_ = vk_must(
        device.createPipelineLayout({
            .setLayoutCount         = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts            = set_layouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges    = &push_range,
        }),
        "create light shadow pipeline layout"
    );
    pipeline_ = vk_must(
        device.createComputePipeline(
            nullptr, {.stage = shader_.get_stage_info(), .layout = layout_}
        ),
        "create light shadow pipeline"
    );

    std::array<vk::DescriptorSetLayout, frames_in_flight> own{};
    own.fill(set_layout_);
    const std::vector<vk::DescriptorSet> allocated = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = frames_in_flight,
            .pSetLayouts        = own.data(),
        }),
        "allocate light shadow sets"
    );
    std::ranges::copy(allocated, sets_.begin());
    for (std::unique_ptr<storage_buffer>& table : tables_) {
        table = std::make_unique<storage_buffer>(*context_, table_bytes);
    }
    reserve_(first_bytes);
}

light_shadow_maps::~light_shadow_maps() {
    const vk::Device device = context_->get_device();
    std::ignore             = device.freeDescriptorSets(descriptor_pool_, sets_);
    device.destroyPipeline(pipeline_);
    device.destroyPipelineLayout(layout_);
    device.destroyDescriptorSetLayout(set_layout_);
}

auto light_shadow_maps::get_bytes() const -> vk::DeviceSize {
    return capacity_ + (table_bytes * frames_in_flight);
}

auto light_shadow_maps::grow(
    uint32 slots, uint32 side
) -> bool {
    const vk::DeviceSize wanted = light_shadow_bytes(slots, side);
    if (texels_ != nullptr && wanted <= capacity_) {
        return false;
    }
    reserve_(wanted);
    return true;
}

auto light_shadow_maps::reserve_(
    vk::DeviceSize bytes
) -> void {
    if (texels_ != nullptr && bytes <= capacity_) {
        return;
    }
    vk::DeviceSize capacity = std::max(capacity_, first_bytes);
    while (capacity < bytes) {
        capacity *= 2;
    }
    auto fresh = std::make_unique<device_storage_buffer>(*context_, capacity);
    if (texels_ != nullptr) {
        deletion_->retire(std::exchange(texels_, std::move(fresh)));
    } else {
        texels_ = std::move(fresh);
    }
    capacity_ = capacity;
    write_sets_();
}

auto light_shadow_maps::write_sets_() -> void {
    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        const vk::DescriptorBufferInfo texels{texels_->get_buffer(), 0, vk::WholeSize};
        const vk::DescriptorBufferInfo table{tables_[frame]->get_buffer(), 0, vk::WholeSize};
        context_->get_device().updateDescriptorSets(
            std::array{
                vk::WriteDescriptorSet{
                    .dstSet          = sets_[frame],
                    .dstBinding      = 0,
                    .descriptorCount = 1,
                    .descriptorType  = vk::DescriptorType::eStorageBuffer,
                    .pBufferInfo     = &texels,
                },
                vk::WriteDescriptorSet{
                    .dstSet          = sets_[frame],
                    .dstBinding      = 1,
                    .descriptorCount = 1,
                    .descriptorType  = vk::DescriptorType::eStorageBuffer,
                    .pBufferInfo     = &table,
                },
            },
            nullptr
        );
    }
}

auto light_shadow_maps::record(
    vk::CommandBuffer cmd,
    const light_shadow_sets& sets,
    const light_shadow_plan& plan,
    uint32 side,
    uint32 frame
) -> void {
    const auto lights = static_cast<uint32>(std::min<std::size_t>(plan.slots.size(), light_shadow_lights));
    const auto builds = static_cast<uint32>(std::min<std::size_t>(plan.builds.size(), light_shadow_lights));
    tables_[frame]->copy_from(plan.slots.data(), lights * sizeof(uint32));
    if (builds > 0) {
        tables_[frame]->copy_from(
            plan.builds.data(),
            builds * sizeof(vec2<uint32>),
            light_shadow_lights * sizeof(uint32)
        );
    }
    if (builds == 0 || side == 0) {
        return;
    }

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
        vk::PipelineBindPoint::eCompute,
        layout_,
        0,
        {sets.uniform, sets.tiles, sets_[frame], sets.occupancy, sets.models},
        nullptr
    );
    const light_shadow_push push{.shape = {builds, side, 0, 0}};
    cmd.pushConstants(
        layout_, vk::ShaderStageFlagBits::eCompute, 0, sizeof(light_shadow_push), &push
    );
    const uint32 groups = (side + light_shadow_group - 1) / light_shadow_group;
    cmd.dispatch(groups, groups, builds * light_shadow_faces);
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

}  // namespace vw::gfx
