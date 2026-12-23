module vw.gfx;

import std;

import vw.core;
import vulkan;

namespace vw::gfx {
namespace {

auto covers(
    const resource_state& state, const access& use
) -> bool {
    return (use.stages & state.read_by) == use.stages && (use.memory & state.read) == use.memory;
}

auto add_memory(
    vk::MemoryBarrier2& barrier, const resource_state& state, const access& use
) -> void {
    barrier.srcStageMask |=
        state.written_by | (use.writes() ? state.read_by : vk::PipelineStageFlags2{});
    barrier.srcAccessMask |= state.written;
    barrier.dstStageMask |= use.stages;
    barrier.dstAccessMask |= use.memory;
}

auto settle(
    resource_state& state, const access& use, bool transitioned
) -> void {
    if (use.writes()) {
        state.written_by = use.stages;
        state.written    = use.memory;
        state.read_by    = {};
        state.read       = {};
    } else if (transitioned) {
        state.written_by = use.stages;
        state.written    = {};
        state.read_by    = use.stages;
        state.read       = use.memory;
    } else {
        state.read_by |= use.stages;
        state.read |= use.memory;
    }
    state.layout = use.layout;
}

}  // namespace

auto frame_graph::add_image(
    vk::Image image, vk::ImageAspectFlags aspect
) -> image_handle {
    images_.push_back({.image = image, .aspect = aspect, .state = {}});
    return image_handle{static_cast<uint32>(images_.size() - 1)};
}

auto frame_graph::rebind_image(
    image_handle handle, vk::Image image
) -> void {
    images_[handle.index].image = image;
    images_[handle.index].state = {};
}

auto frame_graph::add_buffer() -> buffer_handle {
    buffers_.emplace_back();
    return buffer_handle{static_cast<uint32>(buffers_.size() - 1)};
}

auto frame_graph::assume(
    image_handle handle, const access& state
) -> void {
    images_[handle.index].state = resource_state{
        .written_by = state.stages,
        .written    = state.writes() ? state.memory : vk::AccessFlags2{},
        .read_by    = {},
        .read       = {},
        .layout     = state.layout,
    };
}

auto frame_graph::forget(
    image_handle handle
) -> void {
    images_[handle.index].state.layout = vk::ImageLayout::eUndefined;
}

auto frame_graph::plan(
    const frame_pass& pass
) -> const frame_barriers& {
    barriers_.images.clear();
    barriers_.memory = vk::MemoryBarrier2{};

    for (const image_use& use : pass.images) {
        tracked_image& tracked = images_[use.image.index];
        resource_state& state  = tracked.state;

        const vk::ImageLayout from = use.discards ? vk::ImageLayout::eUndefined : state.layout;
        const bool transitions     = use.discards || state.layout != use.how.layout;
        const bool hazard          = transitions || use.how.writes() ?
                     static_cast<bool>(state.written_by | state.read_by) :
                     static_cast<bool>(state.written_by) && !covers(state, use.how);

        if (transitions || hazard) {
            vk::ImageMemoryBarrier2 barrier{};
            barrier.srcStageMask        = state.written_by | state.read_by;
            barrier.srcAccessMask       = state.written;
            barrier.dstStageMask        = use.how.stages;
            barrier.dstAccessMask       = use.how.memory;
            barrier.oldLayout           = from;
            barrier.newLayout           = use.how.layout;
            barrier.srcQueueFamilyIndex = vk::QueueFamilyIgnored;
            barrier.dstQueueFamilyIndex = vk::QueueFamilyIgnored;
            barrier.image               = tracked.image;
            barrier.subresourceRange    = vk::ImageSubresourceRange{
                tracked.aspect, 0, vk::RemainingMipLevels, 0, vk::RemainingArrayLayers
            };
            barriers_.images.push_back(barrier);
        }

        settle(state, use.how, transitions);
    }

    for (const buffer_use& use : pass.buffers) {
        resource_state& state = buffers_[use.buffer.index];

        const bool hazard = use.how.writes() ?
            static_cast<bool>(state.written_by | state.read_by) :
            static_cast<bool>(state.written_by) && !covers(state, use.how);

        if (hazard) {
            add_memory(barriers_.memory, state, use.how);
        }

        settle(state, use.how, false);
    }

    return barriers_;
}

auto frame_graph::record(
    vk::CommandBuffer cmd, const frame_barriers& barriers
) const -> void {
    if (barriers.empty()) {
        return;
    }

    vk::DependencyInfo dependency{};
    dependency.memoryBarrierCount      = barriers.has_memory() ? 1U : 0U;
    dependency.pMemoryBarriers         = &barriers.memory;
    dependency.imageMemoryBarrierCount = static_cast<uint32>(barriers.images.size());
    dependency.pImageMemoryBarriers    = barriers.images.data();
    cmd.pipelineBarrier2(dependency);
}

auto frame_graph::begin_label(
    vk::CommandBuffer cmd, std::string_view name
) const -> void {
    if (!labels_) {
        return;
    }
    std::array<char, 64> text{};
    const std::size_t length = std::min(name.size(), text.size() - 1);
    std::copy_n(name.data(), length, text.data());
    cmd.beginDebugUtilsLabelEXT(vk::DebugUtilsLabelEXT{.pLabelName = text.data()});
}

auto frame_graph::end_label(
    vk::CommandBuffer cmd
) const -> void {
    if (labels_) {
        cmd.endDebugUtilsLabelEXT();
    }
}

auto frame_graph::state_of(
    image_handle handle
) const -> const resource_state& {
    return images_[handle.index].state;
}

auto frame_graph::state_of(
    buffer_handle handle
) const -> const resource_state& {
    return buffers_[handle.index];
}

}  // namespace vw::gfx
