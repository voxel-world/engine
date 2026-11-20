module vw.gfx;

import std;
import vulkan;
import vw.core;
import :vk;

namespace vw::gfx {

namespace {
constexpr log::log_category lc_memory_{"memory"};
}

memory_blocks::memory_blocks(
    vulkan_context& context
)
    : context_(&context), properties_(context.get_physical_device().getMemoryProperties()) {}

memory_blocks::~memory_blocks() {
    const vk::Device device = context_->get_device();
    for (const auto& held : blocks_) {
        if (held.memory == nullptr) {
            continue;
        }
        if (held.mapped != nullptr) {
            device.unmapMemory(held.memory);
        }
        device.freeMemory(held.memory);
    }
}

auto memory_blocks::take(
    const vk::MemoryRequirements& needs, vk::MemoryPropertyFlags properties
) -> memory_piece {
    const std::scoped_lock lock{mutex_};

    const uint32 type              = type_for_(needs.memoryTypeBits, properties);
    const vk::DeviceSize alignment = std::max<vk::DeviceSize>(needs.alignment, 1);
    stats_.handed_out += needs.size;

    const auto piece_of = [&](uint32 index, vk::DeviceSize offset) -> memory_piece {
        const auto& owner = blocks_[index];
        return {
            .memory = owner.memory,
            .offset = offset,
            .size   = needs.size,
            .mapped = owner.mapped != nullptr ? owner.mapped + offset : nullptr,
            .block  = index,
        };
    };

    if (needs.size > block_bytes / 2) {
        return piece_of(make_block_(type, needs.size, true), 0);
    }

    for (uint32 index = 0; index < blocks_.size(); ++index) {
        auto& candidate = blocks_[index];
        if (candidate.memory == nullptr || candidate.single || candidate.type != type) {
            continue;
        }
        if (const auto offset = carve_(candidate, needs.size, alignment)) {
            return piece_of(index, *offset);
        }
    }

    const uint32 index = make_block_(type, block_bytes, false);
    return piece_of(index, carve_(blocks_[index], needs.size, alignment).value());
}

auto memory_blocks::give_back(
    const memory_piece& piece
) -> void {
    const std::scoped_lock lock{mutex_};

    auto& owner = blocks_[piece.block];
    stats_.handed_out -= piece.size;

    if (owner.single) {
        const vk::Device device = context_->get_device();
        if (owner.mapped != nullptr) {
            device.unmapMemory(owner.memory);
        }
        device.freeMemory(owner.memory);
        stats_.reserved -= owner.size;
        --stats_.blocks;
        owner = block{};
        empty_slots_.push_back(piece.block);
        return;
    }

    auto& gaps = owner.gaps;
    auto at    = gaps.insert(
        std::ranges::lower_bound(gaps, piece.offset, {}, &span_free::offset),
        span_free{.offset = piece.offset, .size = piece.size}
    );

    if (const auto next = std::next(at);
        next != gaps.end() && at->offset + at->size == next->offset) {
        at->size += next->size;
        gaps.erase(next);
    }
    if (at != gaps.begin()) {
        if (const auto before = std::prev(at); before->offset + before->size == at->offset) {
            before->size += at->size;
            gaps.erase(at);
        }
    }
}

auto memory_blocks::get_stats() const -> memory_blocks_stats {
    const std::scoped_lock lock{mutex_};
    return stats_;
}

auto memory_blocks::type_for_(
    uint32 allowed, vk::MemoryPropertyFlags properties
) const -> uint32 {
    for (uint32 i = 0; i < properties_.memoryTypeCount; ++i) {
        if ((allowed & (1U << i)) != 0 &&
            (properties_.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    throw std::runtime_error("failed to find suitable memory type");
}

auto memory_blocks::make_block_(
    uint32 type, vk::DeviceSize size, bool single
) -> uint32 {
    const auto started      = std::chrono::steady_clock::now();
    const vk::Device device = context_->get_device();

    block made{
        .memory = vk_must(
            device.allocateMemory({.allocationSize = size, .memoryTypeIndex = type}),
            "allocate memory block"
        ),
        .size   = size,
        .type   = type,
        .single = single,
    };
    if (properties_.memoryTypes[type].propertyFlags & vk::MemoryPropertyFlagBits::eHostVisible) {
        made.mapped = static_cast<std::byte*>(
            vk_must(device.mapMemory(made.memory, 0, size), "map memory block")
        );
    }
    if (!single) {
        made.gaps.push_back({.offset = 0, .size = size});
    }

    ++stats_.blocks;
    stats_.reserved += size;

    if (!single) {
        log::info(
            lc_memory_,
            "block {} of {} MB for memory type {} made in {:.2f} ms",
            stats_.blocks,
            size >> 20,
            type,
            std::chrono::duration<float32, std::milli>(std::chrono::steady_clock::now() - started)
                .count()
        );
    }

    if (!empty_slots_.empty()) {
        const uint32 index = empty_slots_.back();
        empty_slots_.pop_back();
        blocks_[index] = std::move(made);
        return index;
    }
    blocks_.push_back(std::move(made));
    return static_cast<uint32>(blocks_.size() - 1);
}

auto memory_blocks::carve_(
    block& from, vk::DeviceSize size, vk::DeviceSize alignment
) -> std::optional<vk::DeviceSize> {
    for (auto gap = from.gaps.begin(); gap != from.gaps.end(); ++gap) {
        const vk::DeviceSize start = (gap->offset + alignment - 1) / alignment * alignment;
        const vk::DeviceSize end   = gap->offset + gap->size;
        if (start + size > end) {
            continue;
        }

        const span_free before{.offset = gap->offset, .size = start - gap->offset};
        const span_free after{.offset = start + size, .size = end - (start + size)};

        if (before.size > 0 && after.size > 0) {
            *gap = before;
            from.gaps.insert(std::next(gap), after);
        } else if (before.size > 0) {
            *gap = before;
        } else if (after.size > 0) {
            *gap = after;
        } else {
            from.gaps.erase(gap);
        }
        return start;
    }
    return std::nullopt;
}

}  // namespace vw::gfx
