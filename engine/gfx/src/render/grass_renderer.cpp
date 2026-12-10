module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world.content;
import vw.world;
import :vk;

namespace vw::gfx {

namespace {

constexpr uint32 max_tuft_quads     = 2048;
constexpr uint32 initial_chunks     = 64;
constexpr uint32 initial_instances  = 1024;
constexpr uint32 initial_quads      = 4096;
constexpr uint32 initial_commands   = 64;
constexpr int32 refreshes_per_frame = 3;
constexpr int32 column_side         = ecs::chunk::size;
constexpr float32 quarter_turn      = 1.5707963F;

auto cell_hash(
    vec3i cell
) -> uint64 {
    uint64 h = (static_cast<uint64>(static_cast<uint32>(cell.x)) * 0x9E3779B97F4A7C15ULL) ^
        (static_cast<uint64>(static_cast<uint32>(cell.y)) * 0xC2B2AE3D27D4EB4FULL) ^
        (static_cast<uint64>(static_cast<uint32>(cell.z)) * 0x165667B19E3779F9ULL);
    h ^= h >> 30U;
    h *= 0xBF58476D1CE4E5B9ULL;
    h ^= h >> 27U;
    h *= 0x94D049BB133111EBULL;
    h ^= h >> 31U;
    return h;
}

auto unit_of(
    uint64 h, uint32 lane
) -> float32 {
    return static_cast<float32>((h >> (lane * 16U)) & 0xFFFFU) / 65535.0F;
}

auto floor_div(
    float32 value, float32 step
) -> int32 {
    return static_cast<int32>(std::floor(value / step));
}

}  // namespace

grass_renderer::grass_renderer(
    vulkan_context& context,
    vk::DescriptorPool descriptor_pool,
    const target_formats& targets,
    const lit_pass_layouts& layouts,
    const vk::PipelineShaderStageCreateInfo& fragment_stage,
    vk::DescriptorSetLayout view_layout,
    model_occupancy_buffer& model_volumes,
    const voxel_catalog& catalog
)
    : context_(&context)
    , catalog_(&catalog)
    , model_volumes_(&model_volumes)
    , descriptor_pool_(descriptor_pool) {
    vertex_shader_ =
        std::make_unique<shader>(*context_, "shaders/grass.vert.spv", shader_type::VERTEX);

    std::array<vk::DescriptorSetLayoutBinding, 2> bindings{};
    for (uint32 i = 0; i < bindings.size(); ++i) {
        bindings[i] = {
            .binding         = i,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eVertex,
        };
    }
    set_layout_ = vk_must(
        context_->get_device().createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "create grass descriptor set layout"
    );

    create_pipeline_(targets, layouts, fragment_stage);
    create_cull_pipeline_(view_layout);

    std::vector<uint32> pattern;
    pattern.reserve(static_cast<std::size_t>(max_tuft_quads) * 6);
    for (uint32 q = 0; q < max_tuft_quads; ++q) {
        const uint32 base = q * 4;
        for (const uint32 corner : {0U, 1U, 2U, 2U, 3U, 0U}) {
            pattern.push_back(base + corner);
        }
    }
    indices_ = std::make_unique<index_buffer>(*context_, pattern);

    std::array<vk::DescriptorSetLayout, frames_in_flight * 2> set_layouts{};
    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        set_layouts[frame * 2]       = set_layout_;
        set_layouts[(frame * 2) + 1] = cull_set_layout_;
    }
    const auto sets = vk_must(
        context_->get_device().allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts        = set_layouts.data(),
        }),
        "allocate grass descriptor sets"
    );
    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        frames_[frame].set      = sets[frame * 2];
        frames_[frame].cull_set = sets[(frame * 2) + 1];
        ensure_frame_buffers_(frames_[frame], initial_chunks, initial_instances, initial_commands);
    }
}

grass_renderer::~grass_renderer() {
    const vk::Device device = context_->get_device();
    for (auto& frame : frames_) {
        if (frame.set != nullptr) {
            static_cast<void>(device.freeDescriptorSets(descriptor_pool_, frame.set));
        }
        if (frame.cull_set != nullptr) {
            static_cast<void>(device.freeDescriptorSets(descriptor_pool_, frame.cull_set));
        }
    }
    device.destroyPipeline(cull_pipeline_);
    device.destroyPipelineLayout(cull_pipeline_layout_);
    device.destroyDescriptorSetLayout(cull_set_layout_);
    device.destroyPipeline(pipeline_);
    device.destroyPipelineLayout(pipeline_layout_);
    device.destroyDescriptorSetLayout(set_layout_);
}

auto grass_renderer::create_pipeline_(
    const target_formats& targets,
    const lit_pass_layouts& layouts,
    const vk::PipelineShaderStageCreateInfo& fragment_stage
) -> void {
    const std::array<vk::DescriptorSetLayout, 7> set_layouts{
        layouts.uniform,
        set_layout_,
        layouts.vacant,
        layouts.lights,
        layouts.palette,
        layouts.occupancy,
        layouts.light_map
    };
    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eVertex,
        .offset     = 0,
        .size       = sizeof(grass_push_constants),
    };
    pipeline_layout_ = vk_must(
        context_->get_device().createPipelineLayout({
            .setLayoutCount         = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts            = set_layouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges    = &push_range,
        }),
        "create grass pipeline layout"
    );

    const std::array stages{vertex_shader_->get_stage_info(), fragment_stage};

    const vk::PipelineVertexInputStateCreateInfo vertex_input{};
    const vk::PipelineInputAssemblyStateCreateInfo input_assembly{
        .topology = vk::PrimitiveTopology::eTriangleList,
    };
    const vk::PipelineViewportStateCreateInfo viewport_state{
        .viewportCount = 1,
        .scissorCount  = 1,
    };
    const std::array dynamic_states{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic_state{
        .dynamicStateCount = static_cast<uint32>(dynamic_states.size()),
        .pDynamicStates    = dynamic_states.data(),
    };
    const vk::PipelineRasterizationStateCreateInfo rasterizer{
        .polygonMode = vk::PolygonMode::eFill,
        .cullMode    = vk::CullModeFlagBits::eBack,
        .frontFace   = vk::FrontFace::eCounterClockwise,
        .lineWidth   = 1.0F,
    };
    const vk::PipelineMultisampleStateCreateInfo multisampling{
        .rasterizationSamples = targets.samples,
    };
    const std::array blend_attachments = targets.opaque_blends();
    const vk::PipelineColorBlendStateCreateInfo color_blending{
        .attachmentCount = targets.color_count,
        .pAttachments    = blend_attachments.data(),
    };
    const vk::PipelineDepthStencilStateCreateInfo depth_stencil{
        .depthTestEnable  = vk::True,
        .depthWriteEnable = vk::True,
        .depthCompareOp   = vk::CompareOp::eGreater,
    };

    const vk::PipelineRenderingCreateInfo rendering = targets.rendering_info();
    pipeline_                                       = vk_must(
        context_->get_device().createGraphicsPipeline(
            nullptr,
            {
                                                      .pNext               = &rendering,
                                                      .stageCount          = static_cast<uint32>(stages.size()),
                                                      .pStages             = stages.data(),
                                                      .pVertexInputState   = &vertex_input,
                                                      .pInputAssemblyState = &input_assembly,
                                                      .pViewportState      = &viewport_state,
                                                      .pRasterizationState = &rasterizer,
                                                      .pMultisampleState   = &multisampling,
                                                      .pDepthStencilState  = &depth_stencil,
                                                      .pColorBlendState    = &color_blending,
                                                      .pDynamicState       = &dynamic_state,
                                                      .layout              = pipeline_layout_,
            }
        ),
        "create grass pipeline"
    );
}

auto grass_renderer::create_cull_pipeline_(
    vk::DescriptorSetLayout view_layout
) -> void {
    cull_shader_ =
        std::make_unique<shader>(*context_, "shaders/grass_cull.comp.spv", shader_type::COMPUTE);

    std::array<vk::DescriptorSetLayoutBinding, 4> bindings{};
    for (uint32 i = 0; i < bindings.size(); ++i) {
        bindings[i] = {
            .binding         = i,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        };
    }
    cull_set_layout_ = vk_must(
        context_->get_device().createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "create grass cull descriptor set layout"
    );

    const std::array set_layouts{view_layout, cull_set_layout_};
    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset     = 0,
        .size       = sizeof(uint32),
    };
    cull_pipeline_layout_ = vk_must(
        context_->get_device().createPipelineLayout({
            .setLayoutCount         = static_cast<uint32>(set_layouts.size()),
            .pSetLayouts            = set_layouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges    = &push_range,
        }),
        "create grass cull pipeline layout"
    );
    cull_pipeline_ = vk_must(
        context_->get_device().createComputePipeline(
            nullptr,
            {
                .stage  = cull_shader_->get_stage_info(),
                .layout = cull_pipeline_layout_,
            }
        ),
        "create grass cull pipeline"
    );
}

auto grass_renderer::ensure_frame_buffers_(
    frame_buffers& buffers, uint32 chunks, uint32 instances, uint32 commands
) -> void {
    const auto grown = [](uint32 held, uint32 initial, uint32 wanted) -> uint32 {
        uint32 capacity = std::max(held, initial);
        while (capacity < wanted) {
            capacity *= 2;
        }
        return capacity;
    };

    bool rebound = false;

    if (commands > buffers.command_capacity) {
        const uint32 capacity = grown(buffers.command_capacity, initial_commands, commands);
        const auto bytes =
            static_cast<vk::DeviceSize>(capacity) * sizeof(vk::DrawIndexedIndirectCommand);
        buffers.staged_commands = std::make_unique<storage_buffer>(*context_, bytes);
        buffers.commands        = std::make_unique<device_storage_buffer>(
            *context_, bytes, vk::BufferUsageFlagBits::eIndirectBuffer
        );
        buffers.command_chunks = std::make_unique<storage_buffer>(
            *context_, static_cast<vk::DeviceSize>(capacity) * sizeof(uint32)
        );
        buffers.command_capacity = capacity;
        rebound                  = true;
    }

    if (chunks > buffers.chunk_capacity) {
        const uint32 capacity = grown(buffers.chunk_capacity, initial_chunks, chunks);
        buffers.chunks        = std::make_unique<storage_buffer>(
            *context_, static_cast<vk::DeviceSize>(capacity) * sizeof(grass_cull_chunk)
        );
        buffers.chunk_capacity = capacity;
        rebound                = true;
    }

    if (instances > buffers.instance_capacity) {
        const uint32 capacity = grown(buffers.instance_capacity, initial_instances, instances);
        buffers.instances     = std::make_unique<storage_buffer>(
            *context_, static_cast<vk::DeviceSize>(capacity) * sizeof(grass_instance)
        );
        buffers.instance_capacity = capacity;
        rebound                   = true;
    }

    const auto wanted_quads = static_cast<uint32>(quads_.size());
    if (buffers.quads == nullptr || wanted_quads > buffers.quad_capacity) {
        const uint32 capacity = grown(buffers.quad_capacity, initial_quads, wanted_quads);
        buffers.quads         = std::make_unique<storage_buffer>(
            *context_, static_cast<vk::DeviceSize>(capacity) * sizeof(quad)
        );
        buffers.quad_capacity = capacity;
        buffers.quads_written = std::numeric_limits<uint64>::max();
        rebound               = true;
    }

    if (buffers.quads_written != quads_revision_) {
        buffers.quads->copy_from(quads_.data(), quads_.size() * sizeof(quad));
        buffers.quads_written = quads_revision_;
    }

    if (!rebound) {
        return;
    }

    const auto whole = [](const buffer& held) -> vk::DescriptorBufferInfo {
        return {.buffer = held.get_buffer(), .offset = 0, .range = vk::WholeSize};
    };
    const std::array drawn{whole(*buffers.instances), whole(*buffers.quads)};
    const std::array culled{
        whole(*buffers.chunks),
        whole(*buffers.command_chunks),
        whole(*buffers.staged_commands),
        whole(*buffers.commands),
    };
    std::array<vk::WriteDescriptorSet, drawn.size() + culled.size()> writes{};
    for (uint32 i = 0; i < drawn.size(); ++i) {
        writes[i] = {
            .dstSet          = buffers.set,
            .dstBinding      = i,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &drawn[i],
        };
    }
    for (uint32 i = 0; i < culled.size(); ++i) {
        writes[drawn.size() + i] = {
            .dstSet          = buffers.cull_set,
            .dstBinding      = i,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &culled[i],
        };
    }
    context_->get_device().updateDescriptorSets(writes, nullptr);
}

auto grass_renderer::mesh_for_(
    uint8 form, color_id look
) -> std::optional<uint16> {
    const auto kind = static_cast<uint16>((static_cast<uint32>(form) << 8U) | look.value);
    if (const auto it = mesh_by_kind_.find(kind); it != mesh_by_kind_.end()) {
        return it->second;
    }
    if (tufts_->exhausted()) {
        return std::nullopt;
    }
    tufts_->done_one();

    const auto tuft  = ecs::grow_grass_tuft(form, look);
    const mesh built = greedy_mesh_generator::generate_mesh_data(
        mesh_scratch_, mesh_source{.voxels = tuft.read(), .materials = &catalog_->materials}
    );

    const auto count =
        static_cast<uint32>(std::min<std::size_t>(built.quads.size(), max_tuft_quads));
    const tuft_mesh entry{
        .quad_offset = static_cast<uint32>(quads_.size()),
        .quad_count  = count,
        .corners     = model_volumes_->keep_copy(tuft.read()),
    };
    quads_.insert(quads_.end(), built.quads.begin(), built.quads.begin() + count);
    ++quads_revision_;

    const auto index = static_cast<uint16>(meshes_.size());
    meshes_.push_back(entry);
    mesh_by_kind_.emplace(kind, index);
    return index;
}

auto grass_renderer::refresh_chunk_(
    const ecs::world_grid& grid, vec3i coord, const ecs::chunk& c, chunk_grass& entry
) -> bool {
    const auto cover = grid.read_cover(coord);
    const auto vs    = static_cast<float32>(grid.world_units_per_voxel());
    const vec3i base = coord * column_side;

    bool complete = true;
    fresh_instances_.clear();
    cover.for_each([&](const ecs::cover_entry& e) {
        if (!complete) {
            return;
        }
        const color_id look = c.get_color(e.support);
        if (look.is_empty()) {
            return;
        }
        const auto found = mesh_for_(e.form, look);
        if (!found) {
            complete = false;
            return;
        }
        const uint16 mesh = *found;

        const vec3i cell    = base + e.support + vec3i{0, 1, 0};
        const uint64 h      = cell_hash(cell);
        const auto turns    = static_cast<float32>(h & 3U);
        const float32 angle = turns * quarter_turn;
        const float32 fit   = vs / static_cast<float32>(ecs::grass_tuft_footprint);

        const vec3f centre{
            (static_cast<float32>(cell.x) + 0.5F) * vs,
            0.0F,
            (static_cast<float32>(cell.z) + 0.5F) * vs
        };

        const instance_corners corners = meshes_[mesh].corners;

        fresh_instances_.emplace_back(
            mesh,
            grass_instance{
                .place = vec4f{centre.x, static_cast<float32>(cell.y) * vs, centre.z, angle},
                .light = vec4f{
                    corners.packed_size, corners.word_offset, unit_of(h, 1) * 6.2831853F, fit
                },
            }
        );
    });

    if (!complete) {
        return false;
    }

    std::ranges::sort(fresh_instances_, {}, &std::pair<uint16, grass_instance>::first);
    entry.instances.assign(fresh_instances_.begin(), fresh_instances_.end());

    constexpr float32 never = std::numeric_limits<float32>::max();
    entry.lowest            = vec3f{never, never, never};
    entry.highest           = vec3f{-never, -never, -never};
    for (const auto& [mesh, instance] : entry.instances) {
        const vec3f at{instance.place.x, instance.place.y, instance.place.z};
        entry.lowest  = math::min(entry.lowest, at);
        entry.highest = math::max(entry.highest, at);
    }

    entry.revision      = cover.revision();
    entry.look_revision = cover.look_revision();
    return true;
}

auto grass_renderer::prepare(
    ecs::world& world,
    const camera& camera,
    const grass_settings& settings,
    const wind_settings& wind,
    float32 wind_time,
    uint32 frame
) -> void {
    ++frame_number_;
    commands_.clear();
    stats_ = {};

    const ecs::world_grid* grid = world.system<ecs::world_grid_system>().grid();
    if (!settings.enabled || grid == nullptr || settings.radius_columns <= 0) {
        chunks_.clear();
        return;
    }

    const auto vs           = static_cast<float32>(grid->world_units_per_voxel());
    const float32 col_units = static_cast<float32>(column_side) * vs;
    const float32 fade_end  = static_cast<float32>(settings.radius_columns) * col_units;
    const float32 fade_from = fade_end * std::clamp(settings.fade_share, 0.0F, 0.99F);
    const float32 tuft_rise = vs * static_cast<float32>(ecs::grass_tuft_max_height) /
        static_cast<float32>(ecs::grass_tuft_footprint);
    const float32 tuft_side = (vs * 0.5F) + std::abs(wind.grass_bend);
    const vec3f tuft_below{tuft_side, 0.0F, tuft_side};
    const vec3f tuft_above{tuft_side, tuft_rise, tuft_side};

    const vec3f eye = camera.get_position();
    const int32 ex  = floor_div(eye.x, col_units);
    const int32 ez  = floor_div(eye.z, col_units);
    const int32 r   = settings.radius_columns;

    constexpr float32 refresh_ms = 0.1F;
    constexpr float32 tuft_ms    = 0.1F;

    auto& visible = visible_;
    visible.clear();
    int32 refreshes = 0;
    auto& budget    = world.resource<frame_budget>();
    budget_slice refresh_slice{budget, refresh_ms};
    tufts_.emplace(budget, tuft_ms);

    for (int32 dx = -r; dx <= r; ++dx) {
        for (int32 dz = -r; dz <= r; ++dz) {
            const vec2i column{ex + dx, ez + dz};
            const float32 x0 = static_cast<float32>(column.x) * col_units;
            const float32 z0 = static_cast<float32>(column.y) * col_units;
            const float32 nx = std::clamp(eye.x, x0, x0 + col_units) - eye.x;
            const float32 nz = std::clamp(eye.z, z0, z0 + col_units) - eye.z;
            if ((nx * nx) + (nz * nz) > fade_end * fade_end) {
                continue;
            }

            for (const int32 cy : grid->column_levels(column)) {
                const vec3i coord{column.x, cy, column.y};
                const ecs::chunk* c = grid->find_chunk(coord);
                if (c == nullptr) {
                    continue;
                }
                const auto cover = grid->read_cover(coord);
                if (cover.empty()) {
                    continue;
                }

                auto& entry      = chunks_[coord];
                const bool built = entry.seen != 0;
                const bool stale = !built || entry.revision != cover.revision() ||
                    entry.look_revision != cover.look_revision();
                bool refreshed = false;
                if (stale && refreshes < refreshes_per_frame && !refresh_slice.exhausted()) {
                    refreshed = refresh_chunk_(*grid, coord, *c, entry);
                    ++refreshes;
                    refresh_slice.done_one();
                }
                if (!built && !refreshed) {
                    chunks_.erase(coord);
                    continue;
                }
                entry.seen = frame_number_;

                if (entry.instances.empty()) {
                    continue;
                }
                const spatial::aabb bounds{entry.lowest - tuft_below, entry.highest + tuft_above};
                if (!camera.get_frustum().intersects(bounds)) {
                    continue;
                }
                visible.push_back({.grass = &entry, .bounds = bounds});
            }
        }
    }

    tufts_.reset();
    std::erase_if(chunks_, [this](const auto& item) { return item.second.seen != frame_number_; });

    uint32 total = 0;
    for (const visible_chunk& chunk : visible) {
        total += static_cast<uint32>(chunk.grass->instances.size());
    }

    chunk_records_.clear();
    command_chunks_.clear();
    auto& buffers = frames_[frame];
    ensure_frame_buffers_(buffers, 1, std::max(total, 1U), 1);
    auto* instances = static_cast<grass_instance*>(buffers.instances->map());
    uint32 written  = 0;
    for (const visible_chunk& chunk : visible) {
        const auto chunk_index = static_cast<uint32>(chunk_records_.size());
        const auto first_draw  = commands_.size();
        uint32 last_mesh       = std::numeric_limits<uint32>::max();
        for (const auto& [mesh, instance] : chunk.grass->instances) {
            const tuft_mesh& tuft = meshes_[mesh];
            if (tuft.quad_count == 0) {
                continue;
            }
            if (mesh != last_mesh) {
                last_mesh = mesh;
                commands_.push_back({
                    .indexCount    = tuft.quad_count * 6,
                    .instanceCount = 0,
                    .firstIndex    = 0,
                    .vertexOffset  = static_cast<int32>(tuft.quad_offset * 4),
                    .firstInstance = written,
                });
                command_chunks_.push_back(chunk_index);
            }
            ++commands_.back().instanceCount;
            instances[written++] = instance;
        }
        if (commands_.size() == first_draw) {
            continue;
        }
        const vec3f low  = chunk.bounds.min;
        const vec3f high = chunk.bounds.max;
        chunk_records_.push_back({
            .low  = vec4f{low.x, low.y, low.z, 0.0F},
            .high = vec4f{high.x, high.y, high.z, 0.0F},
        });
    }

    ensure_frame_buffers_(
        buffers,
        std::max(static_cast<uint32>(chunk_records_.size()), 1U),
        std::max(total, 1U),
        std::max(static_cast<uint32>(commands_.size()), 1U)
    );
    buffers.staged_commands->copy_from(
        commands_.data(), commands_.size() * sizeof(vk::DrawIndexedIndirectCommand)
    );
    buffers.command_chunks->copy_from(
        command_chunks_.data(), command_chunks_.size() * sizeof(uint32)
    );
    buffers.chunks->copy_from(
        chunk_records_.data(), chunk_records_.size() * sizeof(grass_cull_chunk)
    );

    const vec2f dir   = wind.direction;
    const float32 len = std::max(std::sqrt((dir.x * dir.x) + (dir.y * dir.y)), 0.0001F);

    const vec4f blowing = vec4f{dir.x / len, dir.y / len, wind.grass_bend, wind_time};
    push_.previous_wind = winded_ ? push_.wind : blowing;
    push_.wind          = blowing;
    winded_             = true;
    push_.eye           = vec4f{eye.x, eye.y, eye.z, fade_from};
    push_.shape         = vec4f{
        fade_end,
        static_cast<float32>(ecs::grass_tuft_footprint) * 0.5F,
        static_cast<float32>(ecs::grass_tuft_max_height),
        wind.speed
    };

    stats_.instances = written;
    stats_.meshes    = static_cast<uint32>(meshes_.size());
    stats_.draws     = static_cast<uint32>(commands_.size());
    stats_.chunks    = static_cast<uint32>(chunk_records_.size());
}

auto grass_renderer::cull(
    vk::CommandBuffer cmd, uint32 frame, vk::DescriptorSet view
) -> void {
    if (commands_.empty()) {
        return;
    }

    const auto count = static_cast<uint32>(commands_.size());
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, cull_pipeline_);
    const std::array bound{view, frames_[frame].cull_set};
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eCompute, cull_pipeline_layout_, 0, bound, nullptr
    );
    cmd.pushConstants<uint32>(cull_pipeline_layout_, vk::ShaderStageFlagBits::eCompute, 0, count);
    cmd.dispatch((count + 63) / 64, 1, 1);
}

auto grass_renderer::draw(
    vk::CommandBuffer cmd, uint32 frame, const lit_pass_sets& sets
) -> void {
    if (commands_.empty()) {
        return;
    }

    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline_);
    const std::array bound{
        sets.uniform,
        frames_[frame].set,
        sets.vacant,
        sets.lights,
        sets.palette,
        sets.occupancy,
        sets.light_map
    };
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline_layout_, 0, bound, nullptr);
    cmd.pushConstants(
        pipeline_layout_, vk::ShaderStageFlagBits::eVertex, 0, sizeof(grass_push_constants), &push_
    );
    cmd.bindIndexBuffer(indices_->get_buffer(), 0, vk::IndexType::eUint32);

    cmd.drawIndexedIndirect(
        frames_[frame].commands->get_buffer(),
        0,
        static_cast<uint32>(commands_.size()),
        sizeof(vk::DrawIndexedIndirectCommand)
    );
}

}  // namespace vw::gfx
