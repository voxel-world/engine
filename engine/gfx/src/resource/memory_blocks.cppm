export module vw.gfx:resource.memory_blocks;

import std;

import vw.core;
import vulkan;

export namespace vw::gfx {
class vulkan_context;

struct memory_piece {
    vk::DeviceMemory memory = nullptr;
    vk::DeviceSize offset   = 0;
    vk::DeviceSize size     = 0;
    std::byte* mapped       = nullptr;
    uint32 block            = 0;
};

struct memory_blocks_stats {
    uint32 blocks             = 0;
    vk::DeviceSize reserved   = 0;
    vk::DeviceSize handed_out = 0;
};

// см. docs/architecture/render-scene.md#камера-свет-и-ресурсы-кадра
class memory_blocks final {
public:
    static constexpr vk::DeviceSize block_bytes = vk::DeviceSize{32} << 20;

    explicit memory_blocks(vulkan_context& context);
    ~memory_blocks();

    memory_blocks(const memory_blocks&)                    = delete;
    auto operator=(const memory_blocks&) -> memory_blocks& = delete;

    [[nodiscard]] auto take(const vk::MemoryRequirements& needs, vk::MemoryPropertyFlags properties)
        -> memory_piece;
    auto give_back(const memory_piece& piece) -> void;

    [[nodiscard]] auto get_stats() const -> memory_blocks_stats;

private:
    struct span_free {
        vk::DeviceSize offset = 0;
        vk::DeviceSize size   = 0;
    };

    struct block {
        vk::DeviceMemory memory = nullptr;
        vk::DeviceSize size     = 0;
        std::byte* mapped       = nullptr;
        uint32 type             = 0;
        bool single             = false;
        std::vector<span_free> gaps;
    };

    [[nodiscard]] auto type_for_(uint32 allowed, vk::MemoryPropertyFlags properties) const -> uint32;
    [[nodiscard]] auto make_block_(uint32 type, vk::DeviceSize size, bool single) -> uint32;
    [[nodiscard]] static auto carve_(block& from, vk::DeviceSize size, vk::DeviceSize alignment)
        -> std::optional<vk::DeviceSize>;

    vulkan_context* context_;
    vk::PhysicalDeviceMemoryProperties properties_;

    mutable std::mutex mutex_;
    std::vector<block> blocks_;
    std::vector<uint32> empty_slots_;
    memory_blocks_stats stats_;
};

}  // namespace vw::gfx
