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

constexpr std::size_t atlas_page_bytes =
    static_cast<std::size_t>(light_field::page_voxels) * light_window::atlas_texel_bytes;

constexpr uint32 unknown_table = light_window::shared_tables - 1;

constexpr auto shared_table_at(
    uint32 table
) -> vk::DeviceSize {
    return light_window::staged_size + (table * light_window::table_bytes);
}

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
        static_cast<int32>(page % light_window::atlas_pages_x) * light_window::page,
        static_cast<int32>((page / light_window::atlas_pages_x) % light_window::atlas_pages_y) *
            light_window::page,
        static_cast<int32>(page / (light_window::atlas_pages_x * light_window::atlas_pages_y)) *
            light_window::page,
    };
}

auto table_corner(
    vec3i chunk
) -> vec3i {
    constexpr int32 mask = light_window::window_chunks - 1;
    return {
        (chunk.x & mask) * light_window::chunk_pages,
        (chunk.y & mask) * light_window::chunk_pages,
        (chunk.z & mask) * light_window::chunk_pages,
    };
}

}  // namespace

auto air_level_around(
    vec3f voxels, const std::function<std::optional<uint8>(vec3i)>& level_in_air
) -> float32 {
    const vec3f at   = voxels - vec3f{0.5F};
    const vec3i low  = math::floor_to_int(at);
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
            if (!grid->absent_voxel(chunk).is_empty()) {
                return std::nullopt;
            }
            const auto* field = grid->sky_of(chunk);
            return field != nullptr ?
                field->level_at({voxel.x & 63, voxel.y & 63, voxel.z & 63}) :
                grid->absent_sky(chunk);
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
        const auto* field = volume->light();
        return field != nullptr ? field->level_at(local) : light_field::max_level;
    });
}

light_window::light_window() {
    slots_.resize(static_cast<std::size_t>(slot_count));
    free_pages_.reserve(atlas_pages);
    for (uint32 left = atlas_pages; left > 0; --left) {
        free_pages_.push_back(static_cast<uint16>(left - 1));
    }
    stats_.page_limit = atlas_pages;
}

auto light_window::write_shared(
    std::span<std::byte> target
) -> void {
    std::array<uint16, light_field::page_count> table{};
    static_assert(sizeof(table) == table_bytes);
    for (uint32 at = 0; at < shared_tables; ++at) {
        table.fill(at == unknown_table ? unknown_entry : static_cast<uint16>(at));
        std::memcpy(target.data() + shared_table_at(at), table.data(), table_bytes);
    }
}

auto light_window::slot_of(
    vec3i chunk
) -> int32 {
    constexpr int32 mask = window_chunks - 1;
    return (chunk.x & mask) + ((chunk.y & mask) * window_chunks) +
        ((chunk.z & mask) * window_chunks * window_chunks);
}

auto light_window::chunk_at(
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

auto light_window::stage_(
    std::size_t bytes
) -> vk::DeviceSize {
    const vk::DeviceSize at = staged_used_;
    staged_used_ += bytes;
    return at;
}

auto light_window::release_pages_(
    slot& held
) -> void {
    free_pages_.insert(free_pages_.end(), held.pages.begin(), held.pages.end());
    held.pages.clear();
}

auto light_window::share_(
    slot& held, vec3i chunk, uint16 entry
) -> void {
    release_pages_(held);
    held.chunk = chunk;
    table_copies_.push_back({
        .offset = shared_table_at(entry == unknown_entry ? unknown_table : entry),
        .at     = table_corner(chunk),
    });
}

auto light_window::refresh_(
    const ecs::world_grid* grid, int32 index
) -> bool {
    slot& held        = slots_[static_cast<std::size_t>(index)];
    const vec3i chunk = chunk_at(index, origin_);

    held_kind kind               = held_kind::unknown;
    std::optional<uint16> shared = unknown_entry;
    const light_field* field     = nullptr;
    if (grid != nullptr) {
        field = grid->sky_of(chunk);
        if (field != nullptr) {
            kind = held_kind::field;
            shared =
                field->is_uniform() ? std::optional<uint16>{field->uniform_level()} : std::nullopt;
        } else if (!grid->has_chunk(chunk) && grid->chunk_known(chunk)) {
            const bool dark = grid->absent_sky(chunk) == 0;
            kind            = dark ? held_kind::dark : held_kind::open;
            shared          = dark ? uint16{0} : uint16{light_field::max_level};
        }
    }

    const uint64 revision = field != nullptr ? field->revision() : 0;
    if (held.chunk == chunk && held.kind == kind && held.revision == revision) {
        return true;
    }

    if (shared) {
        share_(held, chunk, *shared);
    } else {
        const std::size_t bytes =
            table_bytes + (static_cast<std::size_t>(field->mixed_pages()) * atlas_page_bytes);
        if (staged_used_ > 0 && staged_used_ + bytes > upload_budget) {
            if (held.chunk != chunk) {
                share_(held, chunk, unknown_entry);
                held.kind     = held_kind::none;
                held.revision = 0;
            }
            return false;
        }
        held.chunk = chunk;
        upload_(held, *field);
    }
    held.kind     = kind;
    held.revision = revision;
    ++stats_.uploaded;
    return true;
}

auto light_window::upload_(
    slot& held, const light_field& field
) -> void {
    release_pages_(held);

    std::array<uint16, light_field::page_count> table{};
    const auto table_at = stage_(table_bytes);
    for (int32 page_index = 0; page_index < light_field::page_count; ++page_index) {
        const uint16 entry = field.page_entry(page_index);
        auto& written      = table[static_cast<std::size_t>(page_index)];
        if (!light_field::is_mixed(entry)) {
            written = static_cast<uint16>(entry >> 1);
            continue;
        }
        if (free_pages_.empty()) {
            written = unknown_entry;
            ++stats_.overflowed;
            continue;
        }

        const uint16 atlas_page = free_pages_.back();
        free_pages_.pop_back();
        held.pages.push_back(atlas_page);
        written = static_cast<uint16>(first_page + atlas_page);

        const auto at = stage_(atlas_page_bytes);
        pack_page(target_.data() + at, field.mixed_page(entry));
        atlas_copies_.push_back({.offset = at, .at = atlas_corner(atlas_page)});
    }

    std::memcpy(target_.data() + table_at, table.data(), table_bytes);
    table_copies_.push_back({.offset = table_at, .at = table_corner(held.chunk)});
}

auto light_window::update(
    const ecs::world_grid* grid, vec3i centre_voxel, std::span<std::byte> target
) -> void {
    target_      = target;
    staged_used_ = 0;
    table_copies_.clear();
    atlas_copies_.clear();
    stats_.uploaded = 0;

    const vec3i previous = origin_;
    origin_              = occupancy_window_origin(centre_voxel, 0);
    displaced_           = displaced_ || origin_ != previous;

    if (displaced_) {
        displaced_ = false;
        for (int32 index = 0; index < slot_count; ++index) {
            const slot& held = slots_[static_cast<std::size_t>(index)];
            if (held.kind == held_kind::none || held.chunk != chunk_at(index, origin_)) {
                displaced_ = !refresh_(grid, index) || displaced_;
            }
        }
    }

    for (uint32 checked = 0; checked < checks_per_frame && refresh_(grid, cursor_); ++checked) {
        cursor_ = (cursor_ + 1) % slot_count;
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

light_map::light_map(
    vulkan_context& context, vk::DescriptorPool descriptor_pool
)
    : context_{&context}, descriptor_pool_{descriptor_pool} {
    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        staging_[frame] = std::make_unique<buffer>(
            context,
            light_window::buffer_size,
            vk::BufferUsageFlagBits::eTransferSrc,
            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
        );
        staged_[frame] = static_cast<std::byte*>(staging_[frame]->map());
        light_window::write_shared({staged_[frame], light_window::buffer_size});
    }

    create_images_();
    create_set_();
}

light_map::~light_map() {
    const vk::Device device = context_->get_device();

    static_cast<void>(device.freeDescriptorSets(descriptor_pool_, set_));
    device.destroyDescriptorSetLayout(layout_);
    device.destroySampler(blend_sampler_);
    device.destroySampler(sampler_);

    device.destroyImageView(images_.atlas_view);
    device.destroyImage(images_.atlas);
    device.freeMemory(images_.atlas_memory);
    device.destroyImageView(images_.table_view);
    device.destroyImage(images_.table);
    device.freeMemory(images_.table_memory);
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

    const auto side = static_cast<uint32>(light_window::table_side);
    make(
        vk::Extent3D{side, side, side},
        vk::Format::eR16Uint,
        images_.table,
        images_.table_memory,
        images_.table_view
    );
    make(
        vk::Extent3D{
            light_window::atlas_pages_x * static_cast<uint32>(light_window::page),
            light_window::atlas_pages_y * static_cast<uint32>(light_window::page),
            light_window::atlas_pages_z * static_cast<uint32>(light_window::page)
        },
        vk::Format::eR8Unorm,
        images_.atlas,
        images_.atlas_memory,
        images_.atlas_view
    );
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
        bindings[binding].stageFlags      = vk::ShaderStageFlagBits::eCompute;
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

    constexpr auto read_only = vk::ImageLayout::eShaderReadOnlyOptimal;
    const std::array<vk::DescriptorImageInfo, sampled_bindings> views{{
        {sampler_, images_.table_view, read_only},
        {blend_sampler_, images_.atlas_view, read_only},
    }};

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

auto light_map::update(
    const ecs::world_grid* grid, vec3i centre_voxel, uint32 frame
) -> void {
    window_.update(grid, centre_voxel, {staged_[frame], light_window::buffer_size});
}

auto light_map::record_uploads(
    vk::CommandBuffer cmd, uint32 frame
) -> void {
    const vk::PipelineStageFlags readers = vk::PipelineStageFlagBits::eComputeShader;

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
        return std::array{make(images_.table), make(images_.atlas)};
    };

    const bool any_copies = !window_.table_copies().empty();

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
        unknown.uint32[0] = light_window::unknown_entry;
        cmd.clearColorImage(
            images_.table, vk::ImageLayout::eTransferDstOptimal, unknown, whole_image()
        );
        cmd.clearColorImage(
            images_.atlas,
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

    const auto region = [](const light_window::copy& copy) {
        vk::BufferImageCopy held{};
        held.bufferOffset                = copy.offset;
        held.imageSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
        held.imageSubresource.layerCount = 1;
        held.imageOffset                 = vk::Offset3D{copy.at.x, copy.at.y, copy.at.z};
        held.imageExtent                 = vk::Extent3D{
            static_cast<uint32>(light_window::page),
            static_cast<uint32>(light_window::page),
            static_cast<uint32>(light_window::page)
        };
        return held;
    };

    std::vector<vk::BufferImageCopy> copies;
    const auto copy_into = [&](vk::Image image, std::span<const light_window::copy> pending) {
        if (pending.empty()) {
            return;
        }
        copies.clear();
        for (const light_window::copy& copy : pending) {
            copies.push_back(region(copy));
        }
        cmd.copyBufferToImage(
            staging_[frame]->get_buffer(), image, vk::ImageLayout::eTransferDstOptimal, copies
        );
    };
    copy_into(images_.table, window_.table_copies());
    copy_into(images_.atlas, window_.atlas_copies());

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
