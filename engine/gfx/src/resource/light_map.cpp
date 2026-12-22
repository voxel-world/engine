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
        light_map::chunk_pages * light_map::chunk_pages * light_map::chunk_pages
    ) *
    sizeof(uint16);
constexpr std::size_t atlas_page_bytes =
    static_cast<std::size_t>(light_field::page_voxels) * light_map::atlas_texel_bytes;

constexpr auto to_byte(
    uint8 level
) -> uint8 {
    constexpr uint32 top = light_field::max_level;
    return static_cast<uint8>(((static_cast<uint32>(level) * 255U) + (top / 2U)) / top);
}

static_assert(to_byte(light_field::max_level) == 255);

auto pack_page(
    std::byte* out, const light_field::page_type& levels
) -> void {
    for (int32 at = 0; at < light_field::page_voxels; ++at) {
        out[static_cast<std::size_t>(at)] = std::byte{to_byte(light_field::unpack(levels, at))};
    }
}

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

    throw std::runtime_error("no memory type fits the light map");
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
        static_cast<int32>(page % light_map::atlas_pages_x) * light_map::page,
        static_cast<int32>((page / light_map::atlas_pages_x) % light_map::atlas_pages_y) *
            light_map::page,
        static_cast<int32>(page / (light_map::atlas_pages_x * light_map::atlas_pages_y)) *
            light_map::page,
    };
}

}  // namespace

auto air_level_around(
    vec3f voxels, const std::function<std::optional<uint8>(vec3i)>& level_in_air
) -> float32 {
    const vec3f at = voxels - vec3f{0.5F};
    const vec3i low{
        static_cast<int32>(std::floor(at.x)),
        static_cast<int32>(std::floor(at.y)),
        static_cast<int32>(std::floor(at.z)),
    };
    const vec3f part = at - vec3f{low};

    float32 sum  = 0.0F;
    float32 mass = 0.0F;
    for (int32 corner = 0; corner < 8; ++corner) {
        const vec3i step{corner & 1, (corner >> 1) & 1, corner >> 2};
        const float32 weight = (step.x != 0 ? part.x : 1.0F - part.x) *
            (step.y != 0 ? part.y : 1.0F - part.y) * (step.z != 0 ? part.z : 1.0F - part.z);
        if (weight <= 0.0F) {
            continue;
        }
        if (const auto level = level_in_air(low + step)) {
            sum += weight * static_cast<float32>(*level);
            mass += weight;
        }
    }
    return mass > 0.0F ? sum / (mass * static_cast<float32>(light_field::max_level)) : 1.0F;
}

auto sky_level_around(
    const ecs::world_grid* grid, vec3f voxels
) -> float32 {
    if (grid == nullptr) {
        return 1.0F;
    }
    return air_level_around(voxels, [grid](vec3i voxel) -> std::optional<uint8> {
        const vec3i chunk{voxel.x >> 6, voxel.y >> 6, voxel.z >> 6};
        const auto* placed = grid->find_chunk(chunk);
        if (placed == nullptr) {
            return light_field::max_level;
        }
        const auto& volume = placed->get_volume();
        if (volume == nullptr || !volume->is_lit()) {
            return light_field::max_level;
        }
        const vec3i local{voxel.x & 63, voxel.y & 63, voxel.z & 63};
        const auto held = volume->read_voxels();
        if (held.valid() && !held.voxel_at(local).is_empty()) {
            return std::nullopt;
        }
        const auto* field = volume->light(::vw::content::light_channel::sky);
        return field != nullptr ? field->level_at(local) : light_field::max_level;
    });
}

light_map::light_map(
    vulkan_context& context, vk::DescriptorPool descriptor_pool
)
    : context_{&context}, descriptor_pool_{descriptor_pool} {
    slots_.resize(static_cast<std::size_t>(slot_count));
    for (images& held : images_of_) {
        held.free_pages.reserve(atlas_pages);
        for (uint32 page = atlas_pages; page > 0; --page) {
            held.free_pages.push_back(static_cast<uint16>(page - 1));
        }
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

    stats_.page_limit = atlas_pages * static_cast<uint32>(channels);

    create_images_();
    create_set_();
}

light_map::~light_map() {
    const vk::Device device = context_->get_device();

    static_cast<void>(device.freeDescriptorSets(descriptor_pool_, set_));
    device.destroyDescriptorSetLayout(layout_);
    device.destroySampler(blend_sampler_);
    device.destroySampler(sampler_);

    for (images& held : images_of_) {
        device.destroyImageView(held.atlas_view);
        device.destroyImage(held.atlas);
        device.freeMemory(held.atlas_memory);
        device.destroyImageView(held.table_view);
        device.destroyImage(held.table);
        device.freeMemory(held.table_memory);
    }
}

auto light_map::open_level(
    channel lit
) -> uint8 {
    return lit == channel::sky ? ::vw::content::light_field::max_level : uint8{0};
}

auto light_map::create_images_() -> void {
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

            image = vk_must(device.createImage(image_info), "create light map image");

            const vk::MemoryRequirements needs = device.getImageMemoryRequirements(image);

            vk::MemoryAllocateInfo alloc_info{};
            alloc_info.allocationSize  = needs.size;
            alloc_info.memoryTypeIndex = memory_type_for(
                context_->get_physical_device(),
                needs.memoryTypeBits,
                vk::MemoryPropertyFlagBits::eDeviceLocal
            );

            memory = vk_must(device.allocateMemory(alloc_info), "allocate light map image");
            vk_must(device.bindImageMemory(image, memory, 0), "bind light map image");

            vk::ImageViewCreateInfo view_info{};
            view_info.image            = image;
            view_info.viewType         = vk::ImageViewType::e3D;
            view_info.format           = format;
            view_info.subresourceRange = whole_image();

            view = vk_must(device.createImageView(view_info), "create light map view");
        };

    const auto side = static_cast<uint32>(table_side);
    for (images& held : images_of_) {
        make(
            vk::Extent3D{side, side, side},
            vk::Format::eR16Uint,
            held.table,
            held.table_memory,
            held.table_view
        );
        make(
            vk::Extent3D{
                atlas_pages_x * static_cast<uint32>(page),
                atlas_pages_y * static_cast<uint32>(page),
                atlas_pages_z * static_cast<uint32>(page)
            },
            vk::Format::eR8Unorm,
            held.atlas,
            held.atlas_memory,
            held.atlas_view
        );
    }
}

auto light_map::create_set_() -> void {
    const vk::Device device = context_->get_device();

    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter     = vk::Filter::eNearest;
    sampler_info.minFilter     = vk::Filter::eNearest;
    sampler_info.mipmapMode    = vk::SamplerMipmapMode::eNearest;
    sampler_info.addressModeU  = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeV  = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.addressModeW  = vk::SamplerAddressMode::eClampToEdge;
    sampler_info.maxAnisotropy = 1.0F;
    sampler_ = vk_must(device.createSampler(sampler_info), "create light map sampler");
    sampler_info.magFilter = vk::Filter::eLinear;
    sampler_info.minFilter = vk::Filter::eLinear;
    blend_sampler_ = vk_must(device.createSampler(sampler_info), "create light map blend sampler");

    std::array<vk::DescriptorSetLayoutBinding, sampled_bindings> bindings{};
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
        "create light map layout"
    );

    set_ = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = 1,
            .pSetLayouts        = &layout_,
        }),
        "allocate light map set"
    )[0];

    std::array<vk::DescriptorImageInfo, sampled_bindings> views{};
    for (std::size_t lit = 0; lit < channels; ++lit) {
        const images& held = images_of_[lit];
        views[2 * lit]     = vk::DescriptorImageInfo{
                .sampler     = sampler_,
                .imageView   = held.table_view,
                .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal
        };
        views[(2 * lit) + 1] = vk::DescriptorImageInfo{
            .sampler     = blend_sampler_,
            .imageView   = held.atlas_view,
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal
        };
    }

    std::array<vk::WriteDescriptorSet, sampled_bindings> writes{};
    for (uint32 binding = 0; binding < writes.size(); ++binding) {
        writes[binding].dstSet          = set_;
        writes[binding].dstBinding      = binding;
        writes[binding].descriptorCount = 1;
        writes[binding].descriptorType  = vk::DescriptorType::eCombinedImageSampler;
        writes[binding].pImageInfo      = &views[binding];
    }
    device.updateDescriptorSets(writes, nullptr);
}

auto light_map::slot_of(
    vec3i chunk
) -> int32 {
    constexpr int32 mask = window_chunks - 1;
    return (chunk.x & mask) + ((chunk.y & mask) * window_chunks) +
        ((chunk.z & mask) * window_chunks * window_chunks);
}

auto light_map::chunk_at(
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

auto light_map::stage_(
    std::size_t bytes
) -> std::optional<vk::DeviceSize> {
    if (staged_used_ + bytes > staged_size) {
        return std::nullopt;
    }
    const vk::DeviceSize at = staged_used_;
    staged_used_ += bytes;
    return at;
}

auto light_map::refresh_(
    const ecs::world_grid* grid, int32 index
) -> bool {
    using ::vw::content::light_field;

    slot& held        = slots_[static_cast<std::size_t>(index)];
    const vec3i chunk = chunk_at(index, origin_);

    held_kind kind = held_kind::unknown;
    std::array<const light_field*, channels> fields{};
    if (grid != nullptr) {
        if (const auto* placed = grid->find_chunk(chunk); placed != nullptr) {
            const auto& volume = placed->get_volume();
            if (volume != nullptr && volume->is_lit()) {
                for (std::size_t lit = 0; lit < channels; ++lit) {
                    fields[lit] = volume->light(static_cast<channel>(lit));
                }
                kind = held_kind::field;
            }
        } else if (const auto levels = grid->column_levels({chunk.x, chunk.z});
                   !levels.empty() && chunk.y > levels.back()) {
            kind = held_kind::open;
        }
    }

    std::array<uint64, channels> revisions{};
    for (std::size_t lit = 0; lit < channels; ++lit) {
        revisions[lit] = fields[lit] != nullptr ? fields[lit]->revision() : 0;
    }

    const bool moved  = held.chunk != chunk || held.kind != kind;
    std::size_t bytes = 0;
    for (std::size_t lit = 0; lit < channels; ++lit) {
        if (!moved && held.lit[lit].revision == revisions[lit]) {
            continue;
        }
        const std::size_t mixed =
            fields[lit] != nullptr ? static_cast<std::size_t>(fields[lit]->mixed_pages()) : 0;
        bytes += table_bytes + (mixed * atlas_page_bytes);
    }
    if (bytes == 0) {
        return true;
    }
    if (staged_used_ + bytes > staged_size ||
        (staged_used_ > 0 && staged_used_ + bytes > upload_budget)) {
        return false;
    }

    held.chunk = chunk;
    held.kind  = kind;
    for (std::size_t lit = 0; lit < channels; ++lit) {
        if (!moved && held.lit[lit].revision == revisions[lit]) {
            continue;
        }
        held.lit[lit].revision = revisions[lit];
        upload_channel_(static_cast<channel>(lit), kind, fields[lit], chunk, held.lit[lit]);
    }
    ++stats_.uploaded;
    return true;
}

auto light_map::upload_channel_(
    channel lit,
    held_kind kind,
    const ::vw::content::light_field* field,
    vec3i chunk,
    held_channel& held
) -> void {
    using ::vw::content::light_field;

    images& target = images_(lit);
    target.free_pages.insert(target.free_pages.end(), held.pages.begin(), held.pages.end());
    held.pages.clear();

    const auto table_at = *stage_(table_bytes);

    scratch_.resize(table_bytes);
    auto* table = reinterpret_cast<uint16*>(scratch_.data());

    const auto uniform = [&](uint16 entry) { std::fill_n(table, light_field::page_count, entry); };

    if (kind == held_kind::unknown) {
        uniform(unknown_entry);
    } else if (kind == held_kind::open) {
        uniform(open_level(lit));
    } else {
        for (int32 page_index = 0; page_index < light_field::page_count; ++page_index) {
            const uint16 entry = field->page_entry(page_index);
            if (!light_field::is_mixed(entry)) {
                table[page_index] = static_cast<uint16>(entry >> 1);
                continue;
            }
            if (target.free_pages.empty()) {
                table[page_index] = unknown_entry;
                ++stats_.overflowed;
                continue;
            }

            const uint16 atlas_page = target.free_pages.back();
            target.free_pages.pop_back();
            held.pages.push_back(atlas_page);
            table[page_index] = static_cast<uint16>(first_page + atlas_page);

            const auto at = *stage_(atlas_page_bytes);
            pack_page(pending_target_ + at, field->mixed_page(entry));
            target.atlas_copies.push_back({.offset = at, .at = atlas_corner(atlas_page)});
        }
    }

    std::memcpy(pending_target_ + table_at, table, table_bytes);
    constexpr int32 mask = window_chunks - 1;
    target.table_copies.push_back({
        .offset = table_at,
        .at     = vec3i{
            (chunk.x & mask) * chunk_pages,
            (chunk.y & mask) * chunk_pages,
            (chunk.z & mask) * chunk_pages
        },
    });
}

auto light_map::update(
    const ecs::world_grid* grid, vec3i centre_voxel, uint32 frame
) -> void {
    staged_used_    = 0;
    pending_target_ = staged_[frame];
    for (images& held : images_of_) {
        held.table_copies.clear();
        held.atlas_copies.clear();
    }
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
    stats_.pages      = 0;
    for (const images& held : images_of_) {
        stats_.pages += atlas_pages - static_cast<uint32>(held.free_pages.size());
    }
    stats_.uploaded_all += stats_.uploaded;
}

auto light_map::record_uploads(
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

    const auto each_image = [&](auto&& make) {
        std::vector<vk::ImageMemoryBarrier> barriers;
        barriers.reserve(2 * channels);
        for (const images& held : images_of_) {
            barriers.push_back(make(held.table));
            barriers.push_back(make(held.atlas));
        }
        return barriers;
    };

    const bool any_copies = std::ranges::any_of(images_of_, [](const images& held) -> bool {
        return !held.table_copies.empty();
    });

    if (!cleared_) {
        cleared_            = true;
        const auto to_clear = each_image([&](vk::Image image) {
            return barrier(
                image,
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eTransferDstOptimal,
                {},
                vk::AccessFlagBits::eTransferWrite
            );
        });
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
        for (const images& held : images_of_) {
            cmd.clearColorImage(
                held.table, vk::ImageLayout::eTransferDstOptimal, unknown, whole_image()
            );
            cmd.clearColorImage(
                held.atlas,
                vk::ImageLayout::eTransferDstOptimal,
                vk::ClearColorValue{std::array<float32, 4>{0.0F, 0.0F, 0.0F, 0.0F}},
                whole_image()
            );
        }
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
    } else if (any_copies) {
        const auto to_write = each_image([&](vk::Image image) {
            return barrier(
                image,
                vk::ImageLayout::eShaderReadOnlyOptimal,
                vk::ImageLayout::eTransferDstOptimal,
                vk::AccessFlagBits::eShaderRead,
                vk::AccessFlagBits::eTransferWrite
            );
        });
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
    const auto copy_into = [&](vk::Image image, const std::vector<pending_copy>& pending) {
        if (pending.empty()) {
            return;
        }
        copies.clear();
        for (const pending_copy& copy : pending) {
            copies.push_back(region(copy));
        }
        cmd.copyBufferToImage(
            staging_[frame]->get_buffer(), image, vk::ImageLayout::eTransferDstOptimal, copies
        );
    };
    for (const images& held : images_of_) {
        copy_into(held.table, held.table_copies);
        copy_into(held.atlas, held.atlas_copies);
    }

    const auto to_read = each_image([&](vk::Image image) {
        return barrier(
            image,
            vk::ImageLayout::eTransferDstOptimal,
            vk::ImageLayout::eShaderReadOnlyOptimal,
            vk::AccessFlagBits::eTransferWrite,
            vk::AccessFlagBits::eShaderRead
        );
    });
    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer, readers, {}, nullptr, nullptr, to_read
    );
}

}  // namespace vw::gfx
