export module vw.gfx:resource.mirrored_array;

import std;

import vw.core;
import :frames_in_flight;
import :gpu_buffers;
import vulkan;

export namespace vw::gfx {

class vulkan_context;

template <typename Value>
class mirrored_array {
public:
    mirrored_array(
        vulkan_context& context, deletion_queue& deletion, uint32 first_capacity, uint32 staged
    )
        : context_{&context}
        , deletion_{&deletion}
        , first_capacity_{std::bit_ceil(std::max(first_capacity, 1U))}
        , staged_count_{staged} {
        for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
            staging_[frame] = std::make_unique<buffer>(
                context,
                vk::DeviceSize{staged} * sizeof(Value),
                vk::BufferUsageFlagBits::eTransferSrc,
                vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
            );
            staged_[frame] = static_cast<Value*>(staging_[frame]->map());
        }
        reserve(first_capacity_);
    }

    auto reserve(
        uint32 needed
    ) -> void {
        const auto old_capacity = static_cast<uint32>(mirror_.size());
        const uint32 capacity   = std::bit_ceil(std::max(needed, first_capacity_));
        if (capacity <= old_capacity) {
            return;
        }

        mirror_.resize(capacity);
        marks_.resize(capacity, 0);
        for (uint32 index = old_capacity; index < capacity; ++index) {
            marks_[index] = 1;
            dirty_.push_back(index);
        }

        auto fresh = std::make_unique<device_storage_buffer>(
            *context_, vk::DeviceSize{capacity} * sizeof(Value)
        );
        if (device_ != nullptr) {
            if (moved_from_ == nullptr) {
                moved_from_  = std::move(device_);
                moved_count_ = old_capacity;
            } else {
                deletion_->retire(std::move(device_));
            }
        }
        device_ = std::move(fresh);
    }

    auto write(
        uint32 index, const Value& value
    ) -> void {
        if (mirror_[index] == value) {
            return;
        }
        mirror_[index] = value;
        if (marks_[index] == 0) {
            marks_[index] = 1;
            dirty_.push_back(index);
        }
    }

    auto record_copies(
        vk::CommandBuffer cmd, uint32 frame
    ) -> uint32 {
        if (moved_from_ != nullptr) {
            cmd.copyBuffer(
                moved_from_->get_buffer(),
                device_->get_buffer(),
                vk::BufferCopy{.size = vk::DeviceSize{moved_count_} * sizeof(Value)}
            );
            cmd.pipelineBarrier(
                vk::PipelineStageFlagBits::eTransfer,
                vk::PipelineStageFlagBits::eTransfer,
                {},
                vk::MemoryBarrier{
                    .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
                    .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
                },
                nullptr,
                nullptr
            );
            deletion_->retire(std::move(moved_from_));
            moved_count_ = 0;
        }

        std::ranges::sort(dirty_);

        copies_.clear();
        uint32 staged     = 0;
        std::size_t taken = 0;
        for (; taken < dirty_.size() && staged < staged_count_; ++taken) {
            const uint32 index     = dirty_[taken];
            staged_[frame][staged] = mirror_[index];
            marks_[index]          = 0;

            const vk::DeviceSize from = vk::DeviceSize{staged} * sizeof(Value);
            const vk::DeviceSize to   = vk::DeviceSize{index} * sizeof(Value);
            if (!copies_.empty() && copies_.back().srcOffset + copies_.back().size == from &&
                copies_.back().dstOffset + copies_.back().size == to) {
                copies_.back().size += sizeof(Value);
            } else {
                copies_.push_back({.srcOffset = from, .dstOffset = to, .size = sizeof(Value)});
            }
            ++staged;
        }
        dirty_.erase(dirty_.begin(), dirty_.begin() + static_cast<std::ptrdiff_t>(taken));

        if (!copies_.empty()) {
            cmd.copyBuffer(staging_[frame]->get_buffer(), device_->get_buffer(), copies_);
        }
        return staged;
    }

    [[nodiscard]] auto get_buffer() const -> vk::Buffer {
        return device_->get_buffer();
    }

    [[nodiscard]] auto capacity() const -> uint32 {
        return static_cast<uint32>(mirror_.size());
    }

    [[nodiscard]] auto mirror() const -> std::span<const Value> {
        return mirror_;
    }

    [[nodiscard]] auto waiting() const -> uint32 {
        return static_cast<uint32>(dirty_.size());
    }

private:
    vulkan_context* context_;
    deletion_queue* deletion_;
    uint32 first_capacity_ = 1;
    uint32 staged_count_   = 0;

    std::unique_ptr<device_storage_buffer> device_;
    std::unique_ptr<device_storage_buffer> moved_from_;
    uint32 moved_count_ = 0;

    std::array<std::unique_ptr<buffer>, frames_in_flight> staging_;
    std::array<Value*, frames_in_flight> staged_{};

    std::vector<Value> mirror_;
    std::vector<uint32> dirty_;
    std::vector<uint8> marks_;
    std::vector<vk::BufferCopy> copies_;
};

}  // namespace vw::gfx
