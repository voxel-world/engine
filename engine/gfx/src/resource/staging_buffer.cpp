module;

#include <cassert>

module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.ecs;
import vw.world;
import vw.platform;
import :vk;

namespace vw::gfx {

staging_buffer::staging_buffer(
    vulkan_context& context, vk::DeviceSize frame_capacity
)
    : context_(&context)
    , frame_capacity_(frame_capacity)
    , current_frame_index_(frames_in_flight - 1) {
    const vk::DeviceSize total_capacity = frame_capacity_ * frames_in_flight;

    const vk::Device device = context_->get_device();

    buffer_ = vk_must(
        device.createBuffer({
            .size        = total_capacity,
            .usage       = vk::BufferUsageFlagBits::eTransferSrc,
            .sharingMode = vk::SharingMode::eExclusive,
        }),
        "create staging buffer"
    );

    const vk::MemoryRequirements mem_requirements = device.getBufferMemoryRequirements(buffer_);
    const vk::PhysicalDeviceMemoryProperties mem_properties =
        context_->get_physical_device().getMemoryProperties();

    uint32 memory_type_index = 0;
    bool found               = false;
    for (uint32 i = 0; i < mem_properties.memoryTypeCount; i++) {
        auto required = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
        if ((mem_requirements.memoryTypeBits & (1 << i)) &&
            (mem_properties.memoryTypes[i].propertyFlags & required) == required) {
            memory_type_index = i;
            found             = true;
            break;
        }
    }
    if (!found) {
        throw std::runtime_error("failed to find suitable memory type for staging buffer");
    }

    memory_ = vk_must(
        device.allocateMemory({
            .allocationSize  = mem_requirements.size,
            .memoryTypeIndex = memory_type_index,
        }),
        "allocate staging buffer memory"
    );

    vk_must(device.bindBufferMemory(buffer_, memory_, 0), "bind staging buffer memory");
    mapped_ = vk_must(device.mapMemory(memory_, 0, total_capacity), "map staging buffer");
}

staging_buffer::~staging_buffer() {
    const vk::Device device = context_->get_device();
    if (mapped_ != nullptr) {
        device.unmapMemory(memory_);
    }
    if (buffer_) {
        device.destroyBuffer(buffer_);
    }
    if (memory_) {
        device.freeMemory(memory_);
    }
}

auto staging_buffer::begin_frame() -> void {
    current_frame_index_ = (current_frame_index_ + 1) % frames_in_flight;
    write_offset_        = current_frame_index_ * frame_capacity_;
    frame_end_offset_    = write_offset_ + frame_capacity_;
}

auto staging_buffer::stage(
    const void* data, vk::DeviceSize size
) -> vk::DeviceSize {
    assert(write_offset_ + size <= frame_end_offset_);
    const auto offset = write_offset_;
    std::memcpy(static_cast<std::byte*>(mapped_) + offset, data, size);
    write_offset_ += size;
    return offset;
}

auto staging_buffer::copy_to(
    vk::Buffer dst, vk::DeviceSize dst_offset, vk::DeviceSize staging_offset, vk::DeviceSize size
) -> void {
    pending_copies_.push_back({buffer_, dst, {staging_offset, dst_offset, size}});
}

auto staging_buffer::copy_buffer(
    vk::Buffer src, vk::DeviceSize src_offset,
    vk::Buffer dst, vk::DeviceSize dst_offset,
    vk::DeviceSize size
) -> void {
    if (size == 0) {
        return;
    }
    // см. docs/architecture/render-scene.md#камера-свет-и-ресурсы-кадра
    if (std::ranges::contains(born_this_frame_, src)) {
        return;
    }
    pending_copies_.push_back({src, dst, {src_offset, dst_offset, size}});
}

auto staging_buffer::replace_buffer(vk::Buffer old_buf, vk::Buffer new_buf) -> void {
    born_this_frame_.push_back(new_buf);
    for (auto& copy : pending_copies_) {
        if (copy.src == old_buf) copy.src = new_buf;
        if (copy.dst == old_buf) copy.dst = new_buf;
    }
}

auto staging_buffer::flush(
    vk::CommandBuffer cmd
) -> void {
    born_this_frame_.clear();

    if (pending_copies_.empty()) {
        return;
    }

    // см. docs/architecture/render-scene.md#камера-свет-и-ресурсы-кадра
    constexpr uint32 no_pair = std::numeric_limits<uint32>::max();
    flush_pairs_.clear();
    flush_keys_.clear();
    uint32 last = no_pair;
    for (std::size_t at = 0; at < pending_copies_.size(); ++at) {
        const pending_copy& copy = pending_copies_[at];
        if (last == no_pair || flush_pairs_[last].src != copy.src || flush_pairs_[last].dst != copy.dst) {
            const auto found = std::ranges::find_if(flush_pairs_, [&](const buffer_pair& pair) {
                return pair.src == copy.src && pair.dst == copy.dst;
            });
            last = static_cast<uint32>(found - flush_pairs_.begin());
            if (found == flush_pairs_.end()) {
                flush_pairs_.push_back({.src = copy.src, .dst = copy.dst});
            }
        }
        flush_keys_.push_back({
            .pair   = last,
            .order  = static_cast<uint32>(at),
            .offset = copy.region.dstOffset,
            .size   = copy.region.size,
        });
    }

    pair_order_.resize(flush_pairs_.size());
    std::iota(pair_order_.begin(), pair_order_.end(), 0U);
    std::ranges::sort(pair_order_, [this](uint32 a, uint32 b) {
        const buffer_pair& left  = flush_pairs_[a];
        const buffer_pair& right = flush_pairs_[b];
        const bool left_staged   = left.src == buffer_;
        const bool right_staged  = right.src == buffer_;
        if (left_staged != right_staged) return !left_staged;
        if (left.src != right.src) return left.src < right.src;
        return left.dst < right.dst;
    });
    pair_ranks_.resize(flush_pairs_.size());
    for (uint32 rank = 0; rank < pair_order_.size(); ++rank) {
        pair_ranks_[pair_order_[rank]] = rank;
    }
    for (flush_key& key : flush_keys_) {
        key.pair = pair_ranks_[key.pair];
    }
    std::ranges::sort(flush_keys_, [](const flush_key& a, const flush_key& b) {
        if (a.pair != b.pair) return a.pair < b.pair;
        if (a.offset != b.offset) return a.offset < b.offset;
        if (a.size != b.size) return a.size < b.size;
        return a.order < b.order;
    });
    sorted_copies_.clear();
    for (const flush_key& key : flush_keys_) {
        sorted_copies_.push_back(pending_copies_[key.order]);
    }

    bool saw_device_copy = false;
    bool barrier_emitted = false;

    for (auto it = sorted_copies_.begin(); it != sorted_copies_.end();) {
        auto batch_end = std::find_if(it + 1, sorted_copies_.end(), [&](const pending_copy& c) {
            return c.src != it->src || c.dst != it->dst;
        });

        if (it->src == buffer_) {
            if (saw_device_copy && !barrier_emitted) {
                const vk::MemoryBarrier barrier{
                    .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
                    .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
                };
                cmd.pipelineBarrier(
                    vk::PipelineStageFlagBits::eTransfer,
                    vk::PipelineStageFlagBits::eTransfer,
                    {},
                    barrier,
                    {},
                    {}
                );
                barrier_emitted = true;
            }
        } else {
            saw_device_copy = true;
        }

        flush_regions_.clear();
        for (auto r = it; r != batch_end; ++r) {
            const auto next = r + 1;

            const bool superseded = next != batch_end &&
                next->region.dstOffset == r->region.dstOffset &&
                next->region.size == r->region.size;

            if (!superseded) {
                flush_regions_.push_back(r->region);
            }
        }

        cmd.copyBuffer(it->src, it->dst, flush_regions_);

        it = batch_end;
    }

    pending_copies_.clear();
}

}  // namespace vw::gfx
