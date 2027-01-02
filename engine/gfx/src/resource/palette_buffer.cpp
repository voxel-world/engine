module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world;
import vw.gfx.window;
import :vk;

namespace vw::gfx {

namespace {

constexpr float32 palette_gamma = 1.5f;

struct palette_entry {
    alignas(16) vec4f color;
};

static_assert(sizeof(palette_entry) == 16);

struct material_entry {
    alignas(16) vec4f look;
};

static_assert(sizeof(material_entry) == 16);

[[nodiscard]] auto decode(
    uint8 channel
) -> float32 {
    return std::pow(static_cast<float32>(channel) / 255.0f, palette_gamma);
}

}  // namespace

auto palette_color_of(
    color clr
) -> vec3f {
    return vec3f{decode(clr.r()), decode(clr.g()), decode(clr.b())};
}

auto palette_material_of(
    const voxel_catalog& catalog, material_id id
) -> vec4f {
    const uint8 glow     = std::min(catalog.materials.get(id).glow, glow_max);
    const auto simulated = catalog.materials.simulated()[id.value];
    return vec4f{
        static_cast<float32>(glow) / static_cast<float32>(glow_max),
        simulated ? 1.0F : 0.0F,
        0.0F,
        0.0F
    };
}

palette_buffer::palette_buffer(
    vulkan_context& context,
    vk::DescriptorPool descriptor_pool,
    vk::DescriptorSetLayout descriptor_set_layout,
    const voxel_catalog& catalog
)
    : context_(&context)
    , descriptor_pool_(descriptor_pool)
    , descriptor_set_layout_(descriptor_set_layout) {
    const std::span<const color_def> types = catalog.colors.all();

    std::vector<palette_entry> palette_data;
    palette_data.reserve(types.size());
    for (const color_def& type : types) {
        const color clr = type.value;

        palette_data.push_back(
            palette_entry{
                .color = vec4f{decode(clr.r()), decode(clr.g()), decode(clr.b()), 1.0f},
            }
        );
    }

    const material_catalog& materials = catalog.materials;

    std::vector<material_entry> material_data;
    material_data.reserve(materials.all().size());
    for (const material_def& row : materials.all()) {
        material_data.push_back(
            material_entry{
                .look = palette_material_of(catalog, row.id),
            }
        );
    }

    const std::size_t material_bytes = material_data.size() * sizeof(material_entry);

    materials_ = std::make_unique<storage_buffer>(*context_, material_bytes);
    materials_->copy_from(material_data.data(), material_bytes);

    const std::size_t palette_bytes = palette_data.size() * sizeof(palette_entry);

    buffer_ = std::make_unique<storage_buffer>(*context_, palette_bytes);
    buffer_->copy_from(palette_data.data(), palette_bytes);

    descriptor_set_ =
        vk_must(
            context_->get_device().allocateDescriptorSets({
                .descriptorPool     = descriptor_pool_,
                .descriptorSetCount = 1,
                .pSetLayouts        = &descriptor_set_layout_,
            }),
            "allocate palette descriptor set"
        )
            .front();

    const vk::DescriptorBufferInfo buffer_info{
        .buffer = buffer_->get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };

    const vk::DescriptorBufferInfo materials_info{
        .buffer = materials_->get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };

    context_->get_device().updateDescriptorSets(
        {
            vk::WriteDescriptorSet{
                .dstSet          = descriptor_set_,
                .dstBinding      = 0,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType  = vk::DescriptorType::eStorageBuffer,
                .pBufferInfo     = &buffer_info,
            },
            vk::WriteDescriptorSet{
                .dstSet          = descriptor_set_,
                .dstBinding      = 1,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType  = vk::DescriptorType::eStorageBuffer,
                .pBufferInfo     = &materials_info,
            },
        },
        nullptr
    );
}

palette_buffer::~palette_buffer() {
    if (descriptor_set_ && descriptor_pool_) {
        static_cast<void>(
            context_->get_device().freeDescriptorSets(descriptor_pool_, descriptor_set_)
        );
    }
}

auto palette_buffer::get_descriptor_set() const -> vk::DescriptorSet {
    return descriptor_set_;
}

}  // namespace vw::gfx
