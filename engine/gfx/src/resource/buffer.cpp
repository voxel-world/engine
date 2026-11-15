module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world;
import vw.gfx.window;
import :vk;

namespace vw::gfx {

buffer::buffer(
    vulkan_context& context,
    vk::DeviceSize size,
    vk::BufferUsageFlags usage,
    vk::MemoryPropertyFlags properties
)
    : size_(size), context_(&context) {
    const vk::Device device = context_->get_device();

    buffer_ = vk_must(
        device.createBuffer({
            .size        = size,
            .usage       = usage,
            .sharingMode = vk::SharingMode::eExclusive,
        }),
        "create buffer"
    );

    piece_ =
        context_->get_memory_blocks().take(device.getBufferMemoryRequirements(buffer_), properties);

    vk_must(device.bindBufferMemory(buffer_, piece_.memory, piece_.offset), "bind buffer memory");
}

buffer::~buffer() {
    cleanup();
}

buffer::buffer(
    buffer&& other
) noexcept
    : size_(std::exchange(other.size_, 0))
    , context_(std::exchange(other.context_, nullptr))
    , buffer_(std::exchange(other.buffer_, nullptr))
    , piece_(std::exchange(other.piece_, memory_piece{})) {}

auto buffer::operator=(
    buffer&& other
) noexcept -> buffer& {
    if (this != &other) {
        cleanup();

        size_    = std::exchange(other.size_, 0);
        context_ = std::exchange(other.context_, nullptr);
        buffer_  = std::exchange(other.buffer_, nullptr);
        piece_   = std::exchange(other.piece_, memory_piece{});
    }
    return *this;
}

auto buffer::map() -> void* {
    return piece_.mapped;
}

auto buffer::copy_from(
    const void* data, vk::DeviceSize size, vk::DeviceSize offset
) -> void {
    if (size == 0)
        return;
    void* mapped = map();
    std::memcpy(static_cast<char*>(mapped) + offset, data, size);
}

auto buffer::copy_to(
    void* data, vk::DeviceSize size, vk::DeviceSize offset
) -> void {
    void* mapped = map();
    std::memcpy(data, static_cast<char*>(mapped) + offset, size);
}

auto buffer::cleanup() -> void {
    if (buffer_) {
        context_->get_device().destroyBuffer(buffer_);
        buffer_ = nullptr;
    }
    if (piece_.memory) {
        context_->get_memory_blocks().give_back(piece_);
        piece_ = memory_piece{};
    }
}

}  // namespace vw::gfx
