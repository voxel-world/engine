module vw.gfx;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vulkan;
import :vk;

namespace vw::gfx {
namespace {

constexpr uint32 bindings     = 9;
constexpr uint32 group_pixels = 8;
constexpr uint32 group_cells  = 64;
constexpr std::array<uint32, 4> idle_work{0, 1, 1, 0};
constexpr uint32 mark_step            = 4;
constexpr uint32 resolve_step         = 2;
constexpr uint32 pick_row             = 1U << 12U;
constexpr vk::DeviceSize counter_size = 16;
constexpr int32 chunks_across         = 5;
constexpr int32 chunks_up             = 3;
constexpr int32 surface_body_most     = 64;

auto compute_barrier(
    vk::CommandBuffer cmd,
    vk::PipelineStageFlags before = vk::PipelineStageFlagBits::eComputeShader,
    vk::PipelineStageFlags after  = vk::PipelineStageFlagBits::eComputeShader
) -> void {
    cmd.pipelineBarrier(
        before,
        after,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eMemoryWrite,
            .dstAccessMask = vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite,
        },
        nullptr,
        nullptr
    );
}

auto share_bits(
    float32 share
) -> uint32 {
    return static_cast<uint32>(std::lround(std::clamp(share, 0.0F, 1.0F) * 65535.0F));
}

auto distance_to(
    const gpu_surface_emitter& emitter, vec3f eye
) -> float32 {
    const vec3f apart = emitter.position - eye;
    return math::dot(apart, apart);
}

auto mixed(
    uint64 held, uint64 next
) -> uint64 {
    uint64 value = (held ^ next) * 0x9E3779B97F4A7C15ULL;
    value ^= value >> 32U;
    value *= 0xD6E8FEB86659FD93ULL;
    return value ^ (value >> 32U);
}

auto revisions_around(
    const ecs::world_grid& grid, vec3i chunk
) -> uint64 {
    uint64 held = 1;
    for (int32 z = -1; z <= 1; ++z) {
        for (int32 y = -1; y <= 1; ++y) {
            for (int32 x = -1; x <= 1; ++x) {
                const auto* placed = grid.find_chunk(chunk + vec3i{x, y, z});
                uint64 revision    = 0;
                if (placed != nullptr && placed->get_volume() != nullptr) {
                    const auto view = placed->get_volume()->read_voxels();
                    revision        = view.valid() ? view.revision() + 1 : 0;
                }
                held = mixed(held, revision);
            }
        }
    }
    return held;
}

auto near_tile_of(
    vec3f voxel
) -> vec3i {
    constexpr auto side = static_cast<float32>(surface_near_lights::side);
    return {
        static_cast<int32>(std::floor(voxel.x / side)),
        static_cast<int32>(std::floor(voxel.y / side)),
        static_cast<int32>(std::floor(voxel.z / side)),
    };
}

auto near_window_low(
    vec3f eye
) -> vec3i {
    return near_tile_of(eye) - (surface_near_lights::across / 2);
}

}  // namespace

auto surface_emitter_seal(
    const gpu_surface_emitter& emitter, uint64 around
) -> uint32 {
    uint64 held = around;
    for (const float32 part :
         {emitter.position.x,
          emitter.position.y,
          emitter.position.z,
          emitter.half_size.x,
          emitter.half_size.y,
          emitter.half_size.z}) {
        held = mixed(held, std::bit_cast<uint32>(part));
    }
    return static_cast<uint32>(held % 0xFFFFU) + 1U;
}

auto surface_emitter_power(
    vec3i size
) -> float32 {
    const int32 faces = (size.x * size.y) + (size.y * size.z) + (size.z * size.x);
    return static_cast<float32>(faces) / 3.0F;
}

surface_lit_tiles::surface_lit_tiles()
    : words_(static_cast<std::size_t>(across.x / 32) * across.y * across.z) {}

auto surface_lit_tiles::build(
    std::span<const gpu_surface_emitter> emitters, vec3f eye, bool everywhere
) -> void {
    const auto tile_of = [](float32 at) -> int32 {
        return static_cast<int32>(std::floor(at / static_cast<float32>(side)));
    };
    low_        = tile_of_(eye) - (across / 2);
    everywhere_ = everywhere;
    std::ranges::fill(words_, everywhere ? ~0U : 0U);
    if (everywhere) {
        return;
    }
    const auto apart = [](int32 tile, float32 centre, float32 half) -> float32 {
        const auto low  = static_cast<float32>(tile * side);
        const auto high = low + static_cast<float32>(side);
        return std::max({low - (centre + half), (centre - half) - high, 0.0F});
    };
    for (const gpu_surface_emitter& each : emitters) {
        const float32 reach = each.range + margin;
        const vec3f whole   = each.half_size + vec3f{reach};
        const vec3f from    = each.position - whole;
        const vec3f to      = each.position + whole;
        for (int32 z = std::max(tile_of(from.z), low_.z);
             z <= std::min(tile_of(to.z), low_.z + across.z - 1);
             ++z) {
            const float32 off_z = apart(z, each.position.z, each.half_size.z);
            for (int32 y = std::max(tile_of(from.y), low_.y);
                 y <= std::min(tile_of(to.y), low_.y + across.y - 1);
                 ++y) {
                const float32 off_y = apart(y, each.position.y, each.half_size.y);
                const float32 left  = (reach * reach) - (off_y * off_y) - (off_z * off_z);
                if (left <= 0.0F) {
                    continue;
                }
                const float32 wide = each.half_size.x + std::sqrt(left);
                const int32 first  = std::max(tile_of(each.position.x - wide) - low_.x, 0);
                const int32 last = std::min(tile_of(each.position.x + wide) - low_.x, across.x - 1);
                const auto row = static_cast<std::size_t>(((z - low_.z) * across.y) + y - low_.y) *
                    static_cast<std::size_t>(across.x / 32);
                for (int32 x = first; x <= last; ++x) {
                    words_[row + static_cast<std::size_t>(x >> 5)] |= 1U << (x & 31);
                }
            }
        }
    }
}

auto surface_lit_tiles::tile_of_(
    vec3f voxel
) -> vec3i {
    const auto tile = [](float32 at) -> int32 {
        return static_cast<int32>(std::floor(at / static_cast<float32>(side)));
    };
    return {tile(voxel.x), tile(voxel.y), tile(voxel.z)};
}

auto surface_lit_tiles::holds(
    vec3f eye, bool everywhere
) const -> bool {
    return everywhere == everywhere_ && low_ == tile_of_(eye) - (across / 2);
}

auto surface_lit_tiles::lit(
    vec3f voxel
) const -> bool {
    const vec3i at = tile_of_(voxel) - low_;
    if (at.x < 0 || at.y < 0 || at.z < 0 || at.x >= across.x || at.y >= across.y ||
        at.z >= across.z) {
        return true;
    }
    const auto row = static_cast<std::size_t>((at.z * across.y) + at.y) *
        static_cast<std::size_t>(across.x / 32);
    return ((words_[row + static_cast<std::size_t>(at.x >> 5)] >> (at.x & 31)) & 1U) != 0U;
}

auto surface_lit_tiles::get_header() const -> header {
    return {.low = {low_.x, low_.y, low_.z, 0}, .across = {across.x, across.y, across.z, 0}};
}

surface_near_lights::surface_near_lights() : words_(starts) {}

auto surface_near_lights::holds(
    vec3f eye
) const -> bool {
    return low_ == near_window_low(eye);
}

auto surface_near_lights::get_header() const -> header {
    return {
        .low    = {low_.x, low_.y, low_.z, fits_ ? 1 : 0},
        .across = {across.x, across.y, across.z, static_cast<int32>(starts)},
    };
}

auto surface_near_lights::near(
    vec3f voxel
) const -> std::optional<std::span<const uint32>> {
    const vec3i at = near_tile_of(voxel) - low_;
    if (!fits_ || at.x < 0 || at.y < 0 || at.z < 0 || at.x >= across.x || at.y >= across.y ||
        at.z >= across.z) {
        return std::nullopt;
    }
    const auto tile = static_cast<std::size_t>((((at.z * across.y) + at.y) * across.x) + at.x);
    return std::span{words_}.subspan(starts + words_[tile], words_[tile + 1] - words_[tile]);
}

auto surface_near_lights::build(
    std::span<const gpu_surface_emitter> emitters, vec3f eye
) -> void {
    low_ = near_window_low(eye);
    words_.assign(starts, 0);
    const auto each_tile = [&](const gpu_surface_emitter& light, auto&& visit) -> void {
        const vec3f reach = light.half_size + vec3f{light.range + margin};
        const vec3i low   = near_tile_of(light.position - reach) - low_;
        const vec3i high  = near_tile_of(light.position + reach) - low_;
        const float32 far = (light.range + margin) * (light.range + margin);
        const auto apart  = [](int32 tile, float32 centre, float32 half) -> float32 {
            const auto from   = static_cast<float32>(tile * side);
            const float32 off = std::max(
                {from - (centre + half),
                 (centre - half) - (from + static_cast<float32>(side)),
                 0.0F}
            );
            return off * off;
        };
        for (int32 z = std::max(low.z, 0); z <= std::min(high.z, across.z - 1); ++z) {
            const float32 off_z = apart(z + low_.z, light.position.z, light.half_size.z);
            for (int32 y = std::max(low.y, 0); y <= std::min(high.y, across.y - 1); ++y) {
                const float32 off_y = apart(y + low_.y, light.position.y, light.half_size.y);
                for (int32 x = std::max(low.x, 0); x <= std::min(high.x, across.x - 1); ++x) {
                    if (off_z + off_y + apart(x + low_.x, light.position.x, light.half_size.x) >=
                        far) {
                        continue;
                    }
                    visit(static_cast<std::size_t>((((z * across.y) + y) * across.x) + x));
                }
            }
        }
    };

    uint64 total = 0;
    for (const gpu_surface_emitter& light : emitters) {
        each_tile(light, [&](std::size_t tile) {
            ++words_[tile];
            ++total;
        });
    }
    fits_ = total <= most;
    if (!fits_) {
        return;
    }
    uint32 past = 0;
    for (std::size_t tile = 0; tile < starts; ++tile) {
        past += words_[tile];
        words_[tile] = past;
    }
    words_.resize(starts + static_cast<std::size_t>(total));
    for (std::size_t index = emitters.size(); index-- > 0;) {
        each_tile(emitters[index], [&](std::size_t tile) {
            words_[starts + --words_[tile]] = static_cast<uint32>(index);
        });
    }
}

auto surface_light_changes(
    std::span<const gpu_surface_emitter> before, std::span<const gpu_surface_emitter> now
) -> surface_light_change {
    surface_light_change out;
    const auto cover = [&](const gpu_surface_emitter& each) -> void {
        const vec3f reach = each.half_size + vec3f{each.range + 1.0F};
        const vec3f low   = each.position - reach;
        const vec3f high  = each.position + reach;
        if (out.empty()) {
            out = {.low = low, .high = high};
            return;
        }
        out.low = {
            std::min(out.low.x, low.x), std::min(out.low.y, low.y), std::min(out.low.z, low.z)
        };
        out.high = {
            std::max(out.high.x, high.x), std::max(out.high.y, high.y), std::max(out.high.z, high.z)
        };
    };
    for (std::size_t i = 0; i < std::max(before.size(), now.size()); ++i) {
        if (i < before.size() && i < now.size() && before[i] == now[i]) {
            continue;
        }
        if (i < before.size()) {
            cover(before[i]);
        }
        if (i < now.size()) {
            cover(now[i]);
        }
    }
    return out;
}

auto join_touching_emitters(
    std::span<gpu_surface_emitter* const> emitters
) -> uint32 {
    struct placed {
        vec3i low;
        vec3i high;
    };
    const auto whole = [](vec3f at) -> vec3i {
        return {
            static_cast<int32>(std::lround(at.x)),
            static_cast<int32>(std::lround(at.y)),
            static_cast<int32>(std::lround(at.z)),
        };
    };
    constexpr int32 tile_shift = std::countr_zero(static_cast<uint32>(surface_emitter_side));
    const auto tile_of         = [](vec3i at) -> vec3i {
        return {at.x >> tile_shift, at.y >> tile_shift, at.z >> tile_shift};
    };
    std::vector<placed> boxes;
    std::vector<uint32> root(emitters.size());
    std::unordered_map<vec3i, std::vector<uint32>> tiles;
    boxes.reserve(emitters.size());
    for (uint32 i = 0; i < emitters.size(); ++i) {
        const gpu_surface_emitter& each = *emitters[i];
        boxes.push_back(
            {whole(each.position - each.half_size), whole(each.position + each.half_size)}
        );
        root[i] = i;
        tiles[tile_of(boxes[i].low)].push_back(i);
    }
    const auto root_of = [&](uint32 at) -> uint32 {
        while (root[at] != at) {
            root[at] = root[root[at]];
            at       = root[at];
        }
        return at;
    };
    const auto touch = [&](const placed& a, const placed& b) -> bool {
        const vec3i shared{
            std::min(a.high.x, b.high.x) - std::max(a.low.x, b.low.x),
            std::min(a.high.y, b.high.y) - std::max(a.low.y, b.low.y),
            std::min(a.high.z, b.high.z) - std::max(a.low.z, b.low.z),
        };
        const int32 open = (shared.x > 0 ? 1 : 0) + (shared.y > 0 ? 1 : 0) + (shared.z > 0 ? 1 : 0);
        return open >= 2 && shared.x >= 0 && shared.y >= 0 && shared.z >= 0;
    };
    constexpr std::array<vec3i, 4> beside{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    for (const auto& [tile, held] : tiles) {
        for (const vec3i& step : beside) {
            const auto other = tiles.find(tile + step);
            if (other == tiles.end()) {
                continue;
            }
            for (const uint32 a : held) {
                for (const uint32 b : other->second) {
                    if (a != b && touch(boxes[a], boxes[b])) {
                        root[root_of(a)] = root_of(b);
                    }
                }
            }
        }
    }

    std::unordered_map<uint32, uint32> numbers;
    std::vector<placed> spans;
    std::vector<uint32> number(emitters.size());
    for (uint32 i = 0; i < emitters.size(); ++i) {
        const auto [found, fresh] =
            numbers.try_emplace(root_of(i), static_cast<uint32>(spans.size()));
        number[i] = found->second;
        if (fresh) {
            spans.push_back(boxes[i]);
            continue;
        }
        placed& span = spans[number[i]];
        span.low     = {
            std::min(span.low.x, boxes[i].low.x),
            std::min(span.low.y, boxes[i].low.y),
            std::min(span.low.z, boxes[i].low.z),
        };
        span.high = {
            std::max(span.high.x, boxes[i].high.x),
            std::max(span.high.y, boxes[i].high.y),
            std::max(span.high.z, boxes[i].high.z),
        };
    }
    for (uint32 i = 0; i < emitters.size(); ++i) {
        const vec3i size   = spans[number[i]].high - spans[number[i]].low;
        const int32 beyond = std::min(size.x + size.y + size.z - 3, surface_body_most);
        emitters[i]->body  = ((number[i] % 0xFFFFU) + 1U) | (static_cast<uint32>(beyond) << 16U);
    }
    return static_cast<uint32>(spans.size());
}

auto merge_emitting_voxels(
    std::span<const ::vw::content::emitting_voxel> voxels,
    vec3i origin,
    std::vector<gpu_surface_emitter>& out
) -> void {
    constexpr int32 side = surface_emitter_side;
    std::unordered_map<vec3i, uint8> left;
    left.reserve(voxels.size());
    for (const auto& each : voxels) {
        left.emplace(vec3i{each.x, each.y, each.z}, each.level);
    }

    for (const auto& each : voxels) {
        const vec3i low{each.x, each.y, each.z};
        if (!left.contains(low)) {
            continue;
        }
        vec3i size{1, 1, 1};
        const auto filled = [&](vec3i from, vec3i extent) -> bool {
            for (int32 z = 0; z < extent.z; ++z) {
                for (int32 y = 0; y < extent.y; ++y) {
                    for (int32 x = 0; x < extent.x; ++x) {
                        const auto held = left.find(from + vec3i{x, y, z});
                        if (held == left.end() || held->second != each.level) {
                            return false;
                        }
                    }
                }
            }
            return true;
        };
        while (size.x < side - (low.x % side) &&
               filled(low + vec3i{size.x, 0, 0}, {1, size.y, size.z})) {
            ++size.x;
        }
        while (size.z < side - (low.z % side) &&
               filled(low + vec3i{0, 0, size.z}, {size.x, size.y, 1})) {
            ++size.z;
        }
        while (size.y < side - (low.y % side) &&
               filled(low + vec3i{0, size.y, 0}, {size.x, 1, size.z})) {
            ++size.y;
        }
        for (int32 z = 0; z < size.z; ++z) {
            for (int32 y = 0; y < size.y; ++y) {
                for (int32 x = 0; x < size.x; ++x) {
                    left.erase(low + vec3i{x, y, z});
                }
            }
        }
        const vec3f half = vec3f{size} * 0.5F;
        out.push_back({
            .position  = vec3f{origin + low} + half,
            .range     = static_cast<float32>(each.level),
            .half_size = half,
            .power     = surface_emitter_power(size),
        });
    }
}

surface_light::surface_light(
    vulkan_context& context,
    vk::DescriptorPool descriptor_pool,
    const surface_light_layouts& layouts,
    vk::Extent2D extent
)
    : context_(&context), descriptor_pool_(descriptor_pool) {
    resize(extent);
    const vk::Device device = context_->get_device();

    sampler_ = vk_must(
        device.createSampler({
            .magFilter    = vk::Filter::eNearest,
            .minFilter    = vk::Filter::eNearest,
            .mipmapMode   = vk::SamplerMipmapMode::eNearest,
            .addressModeU = vk::SamplerAddressMode::eClampToEdge,
            .addressModeV = vk::SamplerAddressMode::eClampToEdge,
            .addressModeW = vk::SamplerAddressMode::eClampToEdge,
        }),
        "create surface light sampler"
    );

    std::array<vk::DescriptorSetLayoutBinding, bindings> held{};
    for (uint32 binding = 0; binding < bindings; ++binding) {
        held[binding] = {
            .binding         = binding,
            .descriptorType  = binding < sampled_bindings ?
                 vk::DescriptorType::eCombinedImageSampler :
                 binding == sampled_bindings ?
                 vk::DescriptorType::eStorageImage :
                 vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        };
    }
    set_layout_ = vk_must(
        device.createDescriptorSetLayout({.bindingCount = bindings, .pBindings = held.data()}),
        "create surface light layout"
    );

    const std::array set_layouts{layouts.uniform, set_layout_, layouts.occupancy, layouts.models};
    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset     = 0,
        .size       = sizeof(surface_light_push),
    };
    layout_ = vk_must(
        device.createPipelineLayout({
            .setLayoutCount         = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts            = set_layouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges    = &push_range,
        }),
        "create surface light pipeline layout"
    );

    constexpr std::array paths{
        "shaders/surface_mark.comp.spv",
        "shaders/surface_pick.comp.spv",
        "shaders/surface_update.comp.spv",
        "shaders/surface_resolve.comp.spv",
    };
    for (std::size_t i = 0; i < paths.size(); ++i) {
        shaders_[i]   = std::make_unique<shader>(context, paths[i], shader_type::COMPUTE);
        pipelines_[i] = vk_must(
            device.createComputePipeline(
                nullptr, {.stage = shaders_[i]->get_stage_info(), .layout = layout_}
            ),
            "create surface light pipeline"
        );
    }

    const std::vector<vk::DescriptorSetLayout> wanted(frames_in_flight, set_layout_);
    const auto allocated = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = frames_in_flight,
            .pSetLayouts        = wanted.data(),
        }),
        "allocate surface light sets"
    );
    std::ranges::copy(allocated, sets_.begin());

    cells_ = std::make_unique<device_storage_buffer>(
        *context_, vk::DeviceSize{surface_cell_slots} * surface_cell_bytes
    );
    counters_ = std::make_unique<device_storage_buffer>(*context_, counter_size);
    work_     = std::make_unique<device_storage_buffer>(
        *context_,
        sizeof(idle_work) + (vk::DeviceSize{surface_cell_slots} * sizeof(uint32)),
        vk::BufferUsageFlagBits::eIndirectBuffer
    );
    constexpr auto host =
        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    for (uint32 i = 0; i < frames_in_flight; ++i) {
        emitters_[i] = std::make_unique<buffer>(
            *context_,
            vk::DeviceSize{surface_emitter_capacity} * sizeof(gpu_surface_emitter),
            vk::BufferUsageFlagBits::eStorageBuffer,
            host
        );
        tiles_[i] = std::make_unique<buffer>(
            *context_,
            sizeof(surface_lit_tiles::header) + lit_.get_words().size_bytes(),
            vk::BufferUsageFlagBits::eStorageBuffer,
            host
        );
        near_buffers_[i] = std::make_unique<buffer>(
            *context_,
            sizeof(surface_near_lights::header) + (surface_near_lights::capacity * sizeof(uint32)),
            vk::BufferUsageFlagBits::eStorageBuffer,
            host
        );
        readback_[i] = std::make_unique<buffer>(
            *context_, counter_size, vk::BufferUsageFlagBits::eTransferDst, host
        );
    }
}

surface_light::~surface_light() {
    const vk::Device device = context_->get_device();
    destroy_render_target(*context_, light_);
    std::ignore = device.freeDescriptorSets(descriptor_pool_, sets_);
    for (const vk::Pipeline pipeline : pipelines_) {
        device.destroyPipeline(pipeline);
    }
    device.destroyPipelineLayout(layout_);
    device.destroyDescriptorSetLayout(set_layout_);
    device.destroySampler(sampler_);
}

auto surface_light::resize(
    vk::Extent2D extent
) -> void {
    destroy_render_target(*context_, light_);
    light_ = make_render_target(
        *context_,
        extent,
        light_format,
        vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
        vk::ImageAspectFlagBits::eColor
    );
}

auto surface_light::bind_inputs(
    vk::ImageView depth, vk::ImageView normal
) -> void {
    constexpr auto read_only = vk::ImageLayout::eShaderReadOnlyOptimal;
    const std::array<vk::DescriptorImageInfo, sampled_bindings + 1> images{{
        {sampler_, depth, read_only},
        {sampler_, normal, read_only},
        {nullptr, light_.view, vk::ImageLayout::eGeneral},
    }};
    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        const std::array<vk::DescriptorBufferInfo, 6> buffers{{
            {cells_->get_buffer(), 0, vk::WholeSize},
            {emitters_[frame]->get_buffer(), 0, vk::WholeSize},
            {counters_->get_buffer(), 0, vk::WholeSize},
            {tiles_[frame]->get_buffer(), 0, vk::WholeSize},
            {near_buffers_[frame]->get_buffer(), 0, vk::WholeSize},
            {work_->get_buffer(), 0, vk::WholeSize},
        }};
        const std::array writes{
            vk::WriteDescriptorSet{
                .dstSet          = sets_[frame],
                .dstBinding      = 0,
                .descriptorCount = sampled_bindings,
                .descriptorType  = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo      = images.data(),
            },
            vk::WriteDescriptorSet{
                .dstSet          = sets_[frame],
                .dstBinding      = sampled_bindings,
                .descriptorCount = 1,
                .descriptorType  = vk::DescriptorType::eStorageImage,
                .pImageInfo      = &images[sampled_bindings],
            },
            vk::WriteDescriptorSet{
                .dstSet          = sets_[frame],
                .dstBinding      = sampled_bindings + 1,
                .descriptorCount = static_cast<uint32>(buffers.size()),
                .descriptorType  = vk::DescriptorType::eStorageBuffer,
                .pBufferInfo     = buffers.data(),
            },
        };
        context_->get_device().updateDescriptorSets(writes, nullptr);
    }
}

auto surface_light::gather(
    ecs::world& world,
    const material_levels& emission,
    std::span<const gpu_point_light> carried,
    vec3f eye_voxels,
    uint32 frame_slot
) -> void {
    auto& system                = world.system<ecs::world_grid_system>();
    const ecs::world_grid* grid = system.grid();
    gathered_.clear();
    ++turn_;
    bool reshaped = false;

    if (grid != nullptr) {
        constexpr int32 side = ::vw::content::voxel_occupancy::side;
        const vec3i centre{
            static_cast<int32>(std::floor(eye_voxels.x / static_cast<float32>(side))),
            static_cast<int32>(std::floor(eye_voxels.y / static_cast<float32>(side))),
            static_cast<int32>(std::floor(eye_voxels.z / static_cast<float32>(side))),
        };
        for (int32 z = -chunks_across; z <= chunks_across; ++z) {
            for (int32 x = -chunks_across; x <= chunks_across; ++x) {
                seeds_.clear();
                system.get_light_seeds().collect({centre.x + x, centre.z + z}, {}, seeds_);
                for (const ecs::light_seed& seed : seeds_) {
                    gathered_.push_back({
                        .position  = vec3f{seed.at} + vec3f{0.5F},
                        .range     = static_cast<float32>(seed.level),
                        .half_size = vec3f{0.5F},
                        .kind      = surface_emitter_kind::placed,
                    });
                }
                for (int32 y = -chunks_up; y <= chunks_up; ++y) {
                    const vec3i at     = centre + vec3i{x, y, z};
                    const auto* placed = grid->find_chunk(at);
                    if (placed == nullptr || placed->get_volume() == nullptr) {
                        continue;
                    }
                    const auto view = placed->get_volume()->read_voxels();
                    if (!view.valid()) {
                        continue;
                    }
                    held_chunk& held = chunks_[at];
                    held.seen        = turn_;
                    if (held.revision != view.revision() + 1) {
                        held.revision = view.revision() + 1;
                        reshaped      = true;
                        held.emitters.clear();
                        found_.clear();
                        ::vw::content::collect_emitters(view, emission, found_);
                        merge_emitting_voxels(found_, at * side, held.emitters);
                    }
                }
            }
        }
        reshaped |=
            std::erase_if(chunks_, [&](const auto& each) { return each.second.seen != turn_; }) > 0;
        if (reshaped) {
            joined_.clear();
            for (auto& [at, held] : chunks_) {
                for (gpu_surface_emitter& each : held.emitters) {
                    joined_.push_back(&each);
                }
            }
            join_touching_emitters(joined_);
        }
        for (const auto& [at, held] : chunks_) {
            gathered_.append_range(held.emitters);
        }
    }

    const std::size_t room = surface_emitter_capacity - carried.size();
    stats_.dropped = static_cast<uint32>(gathered_.size() - std::min(gathered_.size(), room));
    if (stats_.dropped > 0) {
        std::ranges::nth_element(
            gathered_,
            gathered_.begin() + static_cast<std::ptrdiff_t>(room),
            {},
            [&](const auto& e) { return distance_to(e, eye_voxels); }
        );
        gathered_.resize(room);
    }
    for (std::size_t i = 0; i < carried.size(); ++i) {
        gathered_.push_back({
            .position  = carried[i].position,
            .range     = carried[i].range,
            .half_size = carried[i].half_size,
            .power     = carried[i].weight,
            .kind      = surface_emitter_kind::carried,
            .light     = static_cast<uint32>(i),
        });
    }
    for (gpu_surface_emitter& each : gathered_) {
        each.power *= settings_.strength;
    }
    if (grid != nullptr) {
        around_.clear();
        constexpr auto side = static_cast<float32>(::vw::content::voxel_occupancy::side);
        for (gpu_surface_emitter& each : gathered_) {
            const vec3i chunk{
                static_cast<int32>(std::floor(each.position.x / side)),
                static_cast<int32>(std::floor(each.position.y / side)),
                static_cast<int32>(std::floor(each.position.z / side)),
            };
            const auto [known, fresh] = around_.try_emplace(chunk, 0);
            if (fresh) {
                known->second = revisions_around(*grid, chunk);
            }
            each.seal = surface_emitter_seal(each, known->second);
        }
    }
    changed_        = surface_light_changes(before_, gathered_);
    before_         = gathered_;
    count_          = static_cast<uint32>(gathered_.size());
    stats_.emitters = count_;
    if (count_ > 0) {
        emitters_[frame_slot]->copy_from_vector(gathered_);
        const bool everywhere = settings_.bounce > 0.0F;
        if (lit_turn_ == 0 || !changed_.empty() || !lit_.holds(eye_voxels, everywhere)) {
            lit_.build(gathered_, eye_voxels, everywhere);
            ++lit_turn_;
        }
        if (near_turn_ == 0 || !changed_.empty() || !near_.holds(eye_voxels)) {
            near_.build(gathered_, eye_voxels);
            ++near_turn_;
        }
    }
    if (count_ > 0 && lit_sent_[frame_slot] != lit_turn_) {
        lit_sent_[frame_slot] = lit_turn_;
        const auto header     = lit_.get_header();
        const auto words      = lit_.get_words();
        tiles_[frame_slot]->copy_from_struct(header);
        tiles_[frame_slot]->copy_from(words.data(), words.size_bytes(), sizeof(header));
    }
    if (count_ > 0 && near_sent_[frame_slot] != near_turn_) {
        near_sent_[frame_slot] = near_turn_;
        const auto header      = near_.get_header();
        const auto words       = near_.get_words();
        near_buffers_[frame_slot]->copy_from_struct(header);
        near_buffers_[frame_slot]->copy_from(words.data(), words.size_bytes(), sizeof(header));
    }
}

auto surface_light::record(
    vk::CommandBuffer cmd,
    const surface_light_sets& sets,
    vec2<uint32> extent,
    uint32 frame_slot,
    bool denoised,
    uint32 ray_frame
) -> void {
    if (written_[frame_slot]) {
        std::array<uint32, 4> held{};
        readback_[frame_slot]->copy_to(held.data(), sizeof(held));
        stats_.cells   = held[0];
        stats_.rays    = held[1];
        stats_.refused = held[2];
    }

    constexpr auto compute  = vk::PipelineStageFlagBits::eComputeShader;
    constexpr auto transfer = vk::PipelineStageFlagBits::eTransfer;
    compute_barrier(cmd, compute | transfer, transfer);
    if (!cleared_) {
        cmd.fillBuffer(cells_->get_buffer(), 0, vk::WholeSize, 0);
        cleared_ = true;
    }
    cmd.fillBuffer(counters_->get_buffer(), 0, vk::WholeSize, 0);
    cmd.updateBuffer(work_->get_buffer(), 0, sizeof(idle_work), idle_work.data());
    compute_barrier(cmd, transfer, compute);

    surface_light_push push{
        .extent = {extent.x, extent.y, ++frame_, count_},
        .tune =
            {
                settings_.bounce,
                std::clamp(settings_.memory, 1.0F, 255.0F),
                settings_.softness,
                settings_.bounce_reach,
            },
        .rays =
            {
                denoised ? 1U : 0U,
                ray_frame,
                share_bits(settings_.fill) | (share_bits(settings_.world_fill) << 16U),
                std::bit_cast<uint32>(std::clamp(settings_.field_shadow, 0.0F, 1.0F)),
            },
        .changed_low =
            {changed_.low.x, changed_.low.y, changed_.low.z, std::max(settings_.exact_reach, 1.0F)},
        .changed_high = {changed_.high.x, changed_.high.y, changed_.high.z, 0.0F},
    };
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eCompute,
        layout_,
        0,
        {sets.uniform, sets_[frame_slot], sets.occupancy, sets.models},
        nullptr
    );
    const auto start = [&](std::size_t stage) -> void {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipelines_[stage]);
        cmd.pushConstants(layout_, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push), &push);
    };
    const auto run = [&](std::size_t stage, uint32 x, uint32 y) -> void {
        start(stage);
        cmd.dispatch(x, y, 1);
        compute_barrier(cmd);
    };
    const auto groups = [](uint32 pixels, uint32 step) -> uint32 {
        const uint32 span = step * group_pixels;
        return (pixels + span - 1) / span;
    };
    run(0, groups(extent.x, mark_step), groups(extent.y, mark_step));
    run(1, pick_row / group_cells, surface_cell_slots / pick_row);
    compute_barrier(cmd, compute, compute | vk::PipelineStageFlagBits::eDrawIndirect);
    start(2);
    cmd.dispatchIndirect(work_->get_buffer(), 0);
    compute_barrier(cmd);
    run(3, groups(extent.x, resolve_step), groups(extent.y, resolve_step));

    compute_barrier(cmd, compute, transfer);
    cmd.copyBuffer(
        counters_->get_buffer(),
        readback_[frame_slot]->get_buffer(),
        vk::BufferCopy{.srcOffset = 0, .dstOffset = 0, .size = counter_size}
    );
    written_[frame_slot] = true;
}

}  // namespace vw::gfx
