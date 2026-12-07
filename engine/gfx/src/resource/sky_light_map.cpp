module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world.content;
import vw.world;
import :vk;

namespace vw::gfx {
namespace {

using ::vw::content::light_field;

constexpr std::size_t table_bytes =
    static_cast<std::size_t>(
        sky_light_map::chunk_pages * sky_light_map::chunk_pages * sky_light_map::chunk_pages
    ) *
    sizeof(uint16);
constexpr std::size_t atlas_page_bytes = light_field::page_voxels;
constexpr uint8 level_scale            = 17;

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

    throw std::runtime_error("no memory type fits the sky light map");
}

auto whole_image() -> vk::ImageSubresourceRange {
    vk::ImageSubresourceRange range{};
    range.aspectMask = vk::ImageAspectFlagBits::eColor;
    range.levelCount = 1;
    range.layerCount = 1;
    return range;
}

auto atlas_corner(
    uint16 page
) -> vec3i {
    return {
        static_cast<int32>(page % sky_light_map::atlas_pages_x) * sky_light_map::page,
        static_cast<int32>((page / sky_light_map::atlas_pages_x) % sky_light_map::atlas_pages_y) *
            sky_light_map::page,
        static_cast<int32>(page / (sky_light_map::atlas_pages_x * sky_light_map::atlas_pages_y)) *
            sky_light_map::page,
    };
}

}  // namespace

sky_light_map::sky_light_map(
    vulkan_context& context, vk::DescriptorPool descriptor_pool
)
    : context_{&context}, descriptor_pool_{descriptor_pool} {
    slots_.resize(static_cast<std::size_t>(slot_count));
    free_pages_.reserve(atlas_pages);
    for (uint32 page = atlas_pages; page > 0; --page) {
        free_pages_.push_back(static_cast<uint16>(page - 1));
    }

    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        staging_[frame] = std::make_unique<buffer>(
            context,
            staged_size,
            vk::BufferUsageFlagBits::eTransferSrc,
            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
        );
        staged_[frame] = static_cast<std::byte*>(staging_[frame]->map());
    }

    stats_.page_limit = atlas_pages;

    create_images_();
    create_set_();
}

sky_light_map::~sky_light_map() {
    const vk::Device device = context_->get_device();

    static_cast<void>(device.freeDescriptorSets(descriptor_pool_, set_));
    device.destroyDescriptorSetLayout(layout_);
    device.destroySampler(sampler_);

    device.destroyImageView(atlas_view_);
    device.destroyImage(atlas_);
    device.freeMemory(atlas_memory_);
    device.destroyImageView(table_view_);
    device.destroyImage(table_);
    device.freeMemory(table_memory_);
}

auto sky_light_map::create_images_() -> void {
    const vk::Device device = context_->get_device();

    const auto make =
        [&](vk::Extent3D extent,
            vk::Format format,
            vk::Image& image,
            vk::DeviceMemory& memory,
            vk::ImageView& view) {
            vk::ImageCreateInfo image_info{};
            image_info.imageType     = vk::ImageType::e3D;
            image_info.extent        = extent;
            image_info.mipLevels     = 1;
            image_info.arrayLayers   = 1;
            image_info.format        = format;
            image_info.tiling        = vk::ImageTiling::eOptimal;
            image_info.initialLayout = vk::ImageLayout::eUndefined;
            image_info.usage =
                vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
            image_info.samples     = vk::SampleCountFlagBits::e1;
            image_info.sharingMode = vk::SharingMode::eExclusive;

            image = vk_must(device.createImage(image_info), "create sky light image");

            const vk::MemoryRequirements needs = device.getImageMemoryRequirements(image);

            vk::MemoryAllocateInfo alloc_info{};
            alloc_info.allocationSize  = needs.size;
            alloc_info.memoryTypeIndex = memory_type_for(
                context_->get_physical_device(),
                needs.memoryTypeBits,
                vk::MemoryPropertyFlagBits::eDeviceLocal
            );

            memory = vk_must(device.allocateMemory(alloc_info), "allocate sky light image");
            vk_must(device.bindImageMemory(image, memory, 0), "bind sky light image");

            vk::ImageViewCreateInfo view_info{};
            view_info.image            = image;
            view_info.viewType         = vk::ImageViewType::e3D;
            view_info.format           = format;
            view_info.subresourceRange = whole_image();

            view = vk_must(device.createImageView(view_info), "create sky light view");
        };

    const auto side = static_cast<uint32>(table_side);
    make(vk::Extent3D{side, side, side}, vk::Format::eR16Uint, table_, table_memory_, table_view_);
    make(
        vk::Extent3D{
            atlas_pages_x * static_cast<uint32>(page),
            atlas_pages_y * static_cast<uint32>(page),
            atlas_pages_z * static_cast<uint32>(page)
        },
        vk::Format::eR8Unorm,
        atlas_,
        atlas_memory_,
        atlas_view_
    );
}

auto sky_light_map::create_set_() -> void {
    const vk::Device device = context_->get_device();

    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter     = vk::Filter::eNearest;
    sampler_info.minFilter     = vk::Filter::eNearest;
    sampler_info.mipmapMode    = vk::SamplerMipmapMode::eNearest;
    sampler_info.addressModeU  = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeV  = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeW  = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.maxAnisotropy = 1.0F;
    sampler_ = vk_must(device.createSampler(sampler_info), "create sky light sampler");

    std::array<vk::DescriptorSetLayoutBinding, 2> bindings{};
    for (uint32 binding = 0; binding < bindings.size(); ++binding) {
        bindings[binding].binding         = binding;
        bindings[binding].descriptorType  = vk::DescriptorType::eCombinedImageSampler;
        bindings[binding].descriptorCount = 1;
        bindings[binding].stageFlags =
            vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute;
    }

    layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "create sky light layout"
    );

    set_ = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = 1,
            .pSetLayouts        = &layout_,
        }),
        "allocate sky light set"
    )[0];

    const std::array images{
        vk::DescriptorImageInfo{
            .sampler     = sampler_,
            .imageView   = table_view_,
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal
        },
        vk::DescriptorImageInfo{
            .sampler     = sampler_,
            .imageView   = atlas_view_,
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal
        },
    };

    std::array<vk::WriteDescriptorSet, 2> writes{};
    for (uint32 binding = 0; binding < writes.size(); ++binding) {
        writes[binding].dstSet          = set_;
        writes[binding].dstBinding      = binding;
        writes[binding].descriptorCount = 1;
        writes[binding].descriptorType  = vk::DescriptorType::eCombinedImageSampler;
        writes[binding].pImageInfo      = &images[binding];
    }
    device.updateDescriptorSets(writes, nullptr);
}

auto sky_light_map::slot_of(
    vec3i chunk
) -> int32 {
    constexpr int32 mask = window_chunks - 1;
    return (chunk.x & mask) + ((chunk.y & mask) * window_chunks) +
        ((chunk.z & mask) * window_chunks * window_chunks);
}

auto sky_light_map::chunk_at(
    int32 index, vec3i origin
) -> vec3i {
    constexpr int32 mask = window_chunks - 1;
    const vec3i wrapped{
        index & mask, (index / window_chunks) & mask, index / (window_chunks * window_chunks)
    };
    return {
        origin.x + ((wrapped.x - origin.x) & mask),
        origin.y + ((wrapped.y - origin.y) & mask),
        origin.z + ((wrapped.z - origin.z) & mask),
    };
}

auto sky_light_map::stage_(
    std::size_t bytes
) -> std::optional<vk::DeviceSize> {
    if (staged_used_ + bytes > staged_size) {
        return std::nullopt;
    }
    const vk::DeviceSize at = staged_used_;
    staged_used_ += bytes;
    return at;
}

auto sky_light_map::release_pages_(
    slot& held
) -> void {
    free_pages_.insert(free_pages_.end(), held.pages.begin(), held.pages.end());
    held.pages.clear();
}

auto sky_light_map::refresh_(
    const ecs::world_grid* grid, int32 index
) -> bool {
    slot& held        = slots_[static_cast<std::size_t>(index)];
    const vec3i chunk = chunk_at(index, origin_);

    held_kind kind           = held_kind::unknown;
    const light_field* field = nullptr;
    if (grid != nullptr) {
        if (const auto* placed = grid->find_chunk(chunk); placed != nullptr) {
            field = placed->get_volume() ? placed->get_volume()->sky() : nullptr;
            kind  = field != nullptr ? held_kind::field : held_kind::unknown;
        } else if (const auto levels = grid->column_levels({chunk.x, chunk.z});
                   !levels.empty() && chunk.y > levels.back()) {
            kind = held_kind::open;
        }
    }

    const uint64 revision = field != nullptr ? field->revision() : 0;
    if (held.chunk == chunk && held.kind == kind && held.revision == revision) {
        return true;
    }

    const std::size_t mixed = field != nullptr ? static_cast<std::size_t>(field->mixed_pages()) : 0;
    if (staged_used_ + table_bytes + (mixed * atlas_page_bytes) > staged_size) {
        return false;
    }

    release_pages_(held);
    held.chunk    = chunk;
    held.kind     = kind;
    held.revision = revision;

    const auto table_at = *stage_(table_bytes);

    scratch_.resize(table_bytes);
    auto* table = reinterpret_cast<uint16*>(scratch_.data());

    const auto uniform = [&](uint16 entry) { std::fill_n(table, light_field::page_count, entry); };

    if (kind == held_kind::unknown) {
        uniform(unknown_entry);
    } else if (kind == held_kind::open) {
        uniform(light_field::max_level);
    } else {
        for (int32 page_index = 0; page_index < light_field::page_count; ++page_index) {
            const uint16 entry = field->page_entry(page_index);
            if (!light_field::is_mixed(entry)) {
                table[page_index] = static_cast<uint16>(entry >> 1);
                continue;
            }
            if (free_pages_.empty()) {
                table[page_index] = unknown_entry;
                ++stats_.overflowed;
                continue;
            }

            const uint16 atlas_page = free_pages_.back();
            free_pages_.pop_back();
            held.pages.push_back(atlas_page);
            table[page_index] = static_cast<uint16>(first_page + atlas_page);

            const auto at      = *stage_(atlas_page_bytes);
            auto* bytes        = reinterpret_cast<uint8*>(pending_target_ + at);
            const auto& packed = field->mixed_page(entry);
            for (int32 voxel = 0; voxel < light_field::page_voxels; ++voxel) {
                bytes[voxel] = static_cast<uint8>(light_field::unpack(packed, voxel) * level_scale);
            }
            atlas_copies_.push_back({.offset = at, .at = atlas_corner(atlas_page)});
        }
    }

    std::memcpy(pending_target_ + table_at, table, table_bytes);
    constexpr int32 mask = window_chunks - 1;
    table_copies_.push_back({
        .offset = table_at,
        .at     = vec3i{
            (chunk.x & mask) * chunk_pages,
            (chunk.y & mask) * chunk_pages,
            (chunk.z & mask) * chunk_pages
        },
    });
    ++stats_.uploaded;
    return true;
}

auto sky_light_map::update(
    const ecs::world_grid* grid, vec3i centre_voxel, uint32 frame
) -> void {
    staged_used_    = 0;
    pending_target_ = staged_[frame];
    table_copies_.clear();
    atlas_copies_.clear();
    stats_.uploaded = 0;

    const vec3i previous = origin_;
    origin_              = occupancy_window_origin(centre_voxel, 0);
    displaced_           = displaced_ || (primed_ && origin_ != previous);

    if (displaced_) {
        displaced_ = false;
        for (int32 index = 0; index < slot_count; ++index) {
            if (slots_[static_cast<std::size_t>(index)].chunk != chunk_at(index, origin_) &&
                !refresh_(grid, index)) {
                displaced_ = true;
                break;
            }
        }
    }

    const int32 checks = primed_ ? static_cast<int32>(checks_per_frame) : slot_count;
    int32 checked      = 0;
    for (; checked < checks; ++checked) {
        if (!refresh_(grid, cursor_)) {
            break;
        }
        cursor_ = (cursor_ + 1) % slot_count;
    }
    if (checked == slot_count) {
        primed_ = true;
    }

    uint32 lit = 0;
    for (const slot& held : slots_) {
        lit += held.kind == held_kind::field ? 1U : 0U;
    }
    stats_.chunks     = static_cast<uint32>(slot_count);
    stats_.lit_chunks = lit;
    stats_.pages      = atlas_pages - static_cast<uint32>(free_pages_.size());
    stats_.uploaded_all += stats_.uploaded;
}

auto sky_light_map::record_uploads(
    vk::CommandBuffer cmd, uint32 frame
) -> void {
    const vk::PipelineStageFlags readers =
        vk::PipelineStageFlagBits::eFragmentShader | vk::PipelineStageFlagBits::eComputeShader;

    const auto barrier =
        [&](vk::Image image,
            vk::ImageLayout from,
            vk::ImageLayout to,
            vk::AccessFlags src,
            vk::AccessFlags dst) {
            vk::ImageMemoryBarrier held{};
            held.srcAccessMask       = src;
            held.dstAccessMask       = dst;
            held.oldLayout           = from;
            held.newLayout           = to;
            held.srcQueueFamilyIndex = vk::QueueFamilyIgnored;
            held.dstQueueFamilyIndex = vk::QueueFamilyIgnored;
            held.image               = image;
            held.subresourceRange    = whole_image();
            return held;
        };

    if (!cleared_) {
        cleared_ = true;
        const std::array to_clear{
            barrier(
                table_,
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eTransferDstOptimal,
                {},
                vk::AccessFlagBits::eTransferWrite
            ),
            barrier(
                atlas_,
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eTransferDstOptimal,
                {},
                vk::AccessFlagBits::eTransferWrite
            ),
        };
        cmd.pipelineBarrier(
            vk::PipelineStageFlagBits::eTopOfPipe,
            vk::PipelineStageFlagBits::eTransfer,
            {},
            nullptr,
            nullptr,
            to_clear
        );
        vk::ClearColorValue unknown{};
        unknown.uint32[0] = unknown_entry;
        cmd.clearColorImage(table_, vk::ImageLayout::eTransferDstOptimal, unknown, whole_image());
        cmd.clearColorImage(
            atlas_,
            vk::ImageLayout::eTransferDstOptimal,
            vk::ClearColorValue{std::array<float32, 4>{0.0F, 0.0F, 0.0F, 0.0F}},
            whole_image()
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
    } else if (!table_copies_.empty()) {
        const std::array to_write{
            barrier(
                table_,
                vk::ImageLayout::eShaderReadOnlyOptimal,
                vk::ImageLayout::eTransferDstOptimal,
                vk::AccessFlagBits::eShaderRead,
                vk::AccessFlagBits::eTransferWrite
            ),
            barrier(
                atlas_,
                vk::ImageLayout::eShaderReadOnlyOptimal,
                vk::ImageLayout::eTransferDstOptimal,
                vk::AccessFlagBits::eShaderRead,
                vk::AccessFlagBits::eTransferWrite
            ),
        };
        cmd.pipelineBarrier(
            readers, vk::PipelineStageFlagBits::eTransfer, {}, nullptr, nullptr, to_write
        );
    } else {
        return;
    }

    const auto region = [](const pending_copy& copy) {
        vk::BufferImageCopy held{};
        held.bufferOffset                = copy.offset;
        held.imageSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
        held.imageSubresource.layerCount = 1;
        held.imageOffset                 = vk::Offset3D{copy.at.x, copy.at.y, copy.at.z};
        held.imageExtent                 = vk::Extent3D{
            static_cast<uint32>(page), static_cast<uint32>(page), static_cast<uint32>(page)
        };
        return held;
    };

    std::vector<vk::BufferImageCopy> copies;
    copies.reserve(std::max(table_copies_.size(), atlas_copies_.size()));
    for (const pending_copy& copy : table_copies_) {
        copies.push_back(region(copy));
    }
    if (!copies.empty()) {
        cmd.copyBufferToImage(
            staging_[frame]->get_buffer(), table_, vk::ImageLayout::eTransferDstOptimal, copies
        );
    }

    copies.clear();
    for (const pending_copy& copy : atlas_copies_) {
        copies.push_back(region(copy));
    }
    if (!copies.empty()) {
        cmd.copyBufferToImage(
            staging_[frame]->get_buffer(), atlas_, vk::ImageLayout::eTransferDstOptimal, copies
        );
    }

    const std::array to_read{
        barrier(
            table_,
            vk::ImageLayout::eTransferDstOptimal,
            vk::ImageLayout::eShaderReadOnlyOptimal,
            vk::AccessFlagBits::eTransferWrite,
            vk::AccessFlagBits::eShaderRead
        ),
        barrier(
            atlas_,
            vk::ImageLayout::eTransferDstOptimal,
            vk::ImageLayout::eShaderReadOnlyOptimal,
            vk::AccessFlagBits::eTransferWrite,
            vk::AccessFlagBits::eShaderRead
        ),
    };
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer, readers, {}, nullptr, nullptr, to_read
    );
}

}  // namespace vw::gfx
