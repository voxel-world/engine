module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world.content;
import vw.world;
import :vk;

namespace vw::gfx {
namespace {

constexpr int32 cube_side  = (static_emitter_set::radius_chunks * 2) + 1;
constexpr int32 cube_cells = cube_side * cube_side * cube_side;

constexpr auto falloff = static_cast<float32>(ecs::light_column::block_falloff);

static_assert(ecs::light_column::block_falloff == light_level_step);

auto cube_cell(
    int32 index
) -> vec3i {
    constexpr int32 reach = static_emitter_set::radius_chunks;
    return vec3i{
               index % cube_side, (index / cube_side) % cube_side, index / (cube_side * cube_side)
           } -
        vec3i{reach, reach, reach};
}

}  // namespace

auto emitter_range_allocator::capacity_for(
    uint32 count
) -> uint32 {
    return std::bit_ceil(std::max(count, 2U));
}

auto emitter_range_allocator::class_of_(
    uint32 capacity
) -> uint32 {
    return static_cast<uint32>(std::countr_zero(capacity)) - 1U;
}

auto emitter_range_allocator::take(
    uint32 count
) -> emitter_range {
    if (count == 0) {
        return {};
    }

    const uint32 capacity = capacity_for(count);
    auto& spare           = free_[class_of_(capacity)];
    if (!spare.empty()) {
        const uint32 offset = spare.back();
        spare.pop_back();
        return {.offset = offset, .capacity = capacity};
    }

    const uint32 offset = span_;
    span_ += capacity;
    return {.offset = offset, .capacity = capacity};
}

auto emitter_range_allocator::give_back(
    emitter_range range
) -> void {
    if (range.capacity == 0) {
        return;
    }
    free_[class_of_(range.capacity)].push_back(range.offset);
}

static_emitter_set::static_emitter_set(
    vulkan_context& context,
    deletion_queue& deletion,
    vw::task_executor& jobs,
    const voxel_catalog& voxels,
    vk::DescriptorPool descriptor_pool
)
    : context_{&context}
    , voxels_{&voxels}
    , descriptor_pool_{descriptor_pool}
    , table_(
          context,
          deletion,
          light_tree_header_words + light_tree_table_cells,
          light_tree_header_words + light_tree_table_cells
      )
    , nodes_(context, deletion, first_nodes, staged_nodes)
    , faces_(context, deletion, first_faces, staged_faces)
    , jobs_(jobs, [this](uint32, build_job& job) { build_(job); }) {
    create_set_();
}

static_emitter_set::~static_emitter_set() {
    stop();
    const vk::Device device = context_->get_device();
    if (descriptor_pool_) {
        static_cast<void>(device.freeDescriptorSets(descriptor_pool_, sets_));
    }
    device.destroyDescriptorSetLayout(layout_);
}

auto static_emitter_set::create_set_() -> void {
    const vk::Device device = context_->get_device();

    constexpr vk::ShaderStageFlags readers =
        vk::ShaderStageFlagBits::eCompute | vk::ShaderStageFlagBits::eFragment;
    std::array<vk::DescriptorSetLayoutBinding, 3> bindings{};
    for (uint32 binding = 0; binding < bindings.size(); ++binding) {
        bindings[binding] = vk::DescriptorSetLayoutBinding{
            .binding         = binding,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = readers,
        };
    }
    layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = static_cast<uint32>(bindings.size()),
            .pBindings    = bindings.data(),
        }),
        "create static emitter set layout"
    );

    const std::vector<vk::DescriptorSetLayout> layouts(frames_in_flight, layout_);
    const auto sets = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = frames_in_flight,
            .pSetLayouts        = layouts.data(),
        }),
        "allocate static emitter sets"
    );
    std::ranges::copy(sets, sets_.begin());
    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        bind_(frame);
    }
}

auto static_emitter_set::bind_(
    uint32 frame
) -> void {
    const std::array<vk::Buffer, 3> now{
        table_.get_buffer(), nodes_.get_buffer(), faces_.get_buffer()
    };
    if (bound_[frame] == now) {
        return;
    }
    bound_[frame] = now;

    std::array<vk::DescriptorBufferInfo, 3> infos{};
    std::array<vk::WriteDescriptorSet, 3> writes{};
    for (uint32 binding = 0; binding < 3; ++binding) {
        infos[binding]  = {.buffer = now[binding], .offset = 0, .range = vk::WholeSize};
        writes[binding] = vk::WriteDescriptorSet{
            .dstSet          = sets_[frame],
            .dstBinding      = binding,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &infos[binding],
        };
    }
    context_->get_device().updateDescriptorSets(writes, nullptr);
}

auto static_emitter_set::stop() -> void {
    jobs_.close();
    pending_.clear();
    for (auto& [key, slot] : slots_) {
        slot.building = false;
    }
}

auto static_emitter_set::wait() -> void {
    jobs_.wait();
}

auto static_emitter_set::key_of_(
    vec3i chunk
) -> uint64 {
    constexpr uint64 mask = (uint64{1} << 21U) - 1U;
    return (static_cast<uint64>(chunk.x) & mask) | ((static_cast<uint64>(chunk.y) & mask) << 21U) |
        ((static_cast<uint64>(chunk.z) & mask) << 42U);
}

auto static_emitter_set::chunk_of_(
    uint64 key
) -> vec3i {
    return {
        static_cast<int32>(static_cast<int64>(key << 43U) >> 43U),
        static_cast<int32>(static_cast<int64>(key << 22U) >> 43U),
        static_cast<int32>(static_cast<int64>(key << 1U) >> 43U),
    };
}

auto static_emitter_set::in_reach_(
    vec3i chunk
) const -> bool {
    const vec3i apart = chunk - eye_chunk_;
    return focused_ &&
        std::max({std::abs(apart.x), std::abs(apart.y), std::abs(apart.z)}) <= radius_chunks;
}

auto static_emitter_set::view() const -> light_tree_view {
    return {
        .eye_chunk = eye_chunk_,
        .radius    = radius_chunks,
        .roots     = table_.mirror().subspan(light_tree_header_words, light_tree_table_cells),
        .nodes     = nodes_.mirror(),
        .faces     = faces_.mirror(),
    };
}

auto static_emitter_set::build_(
    build_job& job
) -> void {
    emitter_neighbours beside{};
    if (job.boundary != nullptr) {
        for (const spatial::cube::face face : spatial::cube::faces) {
            if ((job.boundary->valid & spatial::cube::face_mask(face)) != 0) {
                beside[face] = &job.boundary->faces[face];
            }
        }
    }

    emitter_page_mask pages;
    std::shared_ptr<emitter_tree> tree;
    if (job.previous == nullptr) {
        pages.set();
        tree = std::make_shared<emitter_tree>();
    } else {
        pages = emitter_changed_pages(job.basis, job.voxels);
        if (job.bordered) {
            pages |= emitter_border_pages();
        }
        tree = std::make_shared<emitter_tree>(*job.previous);
    }
    const uint32 scanned = tree->rebuild(job.voxels, voxels_->materials.emission(), beside, pages);

    shared_tree kept = tree->empty() ? nullptr : shared_tree{std::move(tree)};
    job.promise.set_value({std::move(kept), scanned});
}

auto static_emitter_set::update(
    world_type& world, vec3i centre_voxel, std::span<const packed_change> changes
) -> void {
    const ecs::world_grid* grid = world.system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return;
    }

    const vec3i eye_chunk = occupancy_chunk_of(centre_voxel);
    if (!focused_ || eye_chunk != eye_chunk_) {
        refocus_(*grid, eye_chunk);
    }

    for (const packed_change& packed : changes) {
        const ecs::occupancy_change& change = packed.change;
        if (change.whole_column) {
            for (int32 y = eye_chunk_.y - radius_chunks; y <= eye_chunk_.y + radius_chunks; ++y) {
                note_(*grid, {change.chunk.x, y, change.chunk.z});
            }
            continue;
        }

        note_(*grid, change.chunk);
        for (const spatial::cube::face face : spatial::cube::faces) {
            note_(*grid, change.chunk + spatial::cube::normal_offset(face));
        }
    }

    sweep_(*grid);
    collect_builds_(*grid);
    start_builds_(*grid);

    stats_.chunks    = static_cast<uint32>(slots_.size());
    stats_.building  = static_cast<uint32>(pending_.size());
    stats_.waiting   = static_cast<uint32>(waiting_.size());
    stats_.node_span = node_ranges_.span();
    stats_.face_span = face_ranges_.span();
}

auto static_emitter_set::write_header_() -> void {
    table_.write(0, std::bit_cast<uint32>(eye_chunk_.x));
    table_.write(1, std::bit_cast<uint32>(eye_chunk_.y));
    table_.write(2, std::bit_cast<uint32>(eye_chunk_.z));
    table_.write(3, static_cast<uint32>(radius_chunks));
}

auto static_emitter_set::refocus_(
    const ecs::world_grid& grid, vec3i eye_chunk
) -> void {
    eye_chunk_ = eye_chunk;
    focused_   = true;
    write_header_();

    for (auto it = slots_.begin(); it != slots_.end();) {
        const vec3i chunk = chunk_of_(it->first);
        if (in_reach_(chunk)) {
            ++it;
        } else if (it->second.building) {
            hide_(chunk, it->second);
            ++it;
        } else {
            release_(chunk, it->second);
            it = slots_.erase(it);
        }
    }

    for (int32 index = 0; index < cube_cells; ++index) {
        note_(grid, eye_chunk_ + cube_cell(index));
    }
}

auto static_emitter_set::note_(
    const ecs::world_grid& grid, vec3i chunk
) -> void {
    if (!in_reach_(chunk)) {
        return;
    }

    const ecs::chunk* held = grid.find_chunk(chunk);
    const auto found       = slots_.find(key_of_(chunk));

    if (held == nullptr) {
        if (found != slots_.end() && !found->second.building) {
            release_(chunk, found->second);
            slots_.erase(found);
        }
        return;
    }

    chunk_slot& slot = found != slots_.end() ? found->second : slots_[key_of_(chunk)];
    if (slot.queued || slot.building) {
        return;
    }

    const auto view       = held->get_model().read();
    const uint64 revision = view ? view->revision() : 0;
    const auto& volume    = held->get_volume();
    const uint64 boundary = volume ? volume->boundary_revision() : 0;
    if (slot.built && slot.revision == revision && slot.boundary == boundary) {
        return;
    }

    slot.queued = true;
    waiting_.push_back(chunk);
}

auto static_emitter_set::sweep_(
    const ecs::world_grid& grid
) -> void {
    for (uint32 step = 0; step < checks_per_frame; ++step) {
        note_(grid, eye_chunk_ + cube_cell(sweep_cursor_));
        sweep_cursor_ = (sweep_cursor_ + 1) % cube_cells;
    }
}

auto static_emitter_set::start_builds_(
    const ecs::world_grid& grid
) -> void {
    while (!waiting_.empty() && pending_.size() < builds_in_flight) {
        const vec3i chunk = waiting_.front();
        waiting_.pop_front();

        const auto found = slots_.find(key_of_(chunk));
        if (found == slots_.end()) {
            continue;
        }
        chunk_slot& slot = found->second;
        slot.queued      = false;

        const ecs::chunk* held = grid.find_chunk(chunk);
        if (held == nullptr || !in_reach_(chunk)) {
            continue;
        }

        auto snapshot = held->get_model().snapshot();
        if (!snapshot) {
            continue;
        }

        const auto& volume = held->get_volume();

        build_job job;
        job.voxels   = snapshot->read();
        job.boundary = volume ? volume->share_boundary() : nullptr;

        const uint64 boundary = volume ? volume->boundary_revision() : 0;
        if (slot.built && slot.basis.has_value()) {
            job.previous = slot.tree;
            job.basis    = slot.basis->read();
            job.bordered = boundary != slot.boundary;
        }

        pending_build pending;
        pending.chunk    = chunk;
        pending.revision = job.voxels.revision();
        pending.boundary = boundary;
        pending.result   = job.promise.get_future();
        pending.snapshot = std::move(*snapshot);

        if (!jobs_.submit(std::move(job))) {
            continue;
        }

        slot.building = true;
        pending_.push_back(std::move(pending));
    }
}

auto static_emitter_set::collect_builds_(
    const ecs::world_grid& grid
) -> void {
    for (std::size_t index = 0; index < pending_.size();) {
        pending_build& pending = pending_[index];
        if (pending.result.wait_for(std::chrono::seconds{0}) != std::future_status::ready) {
            ++index;
            continue;
        }

        auto [tree, scanned] = pending.result.get();
        const auto found     = slots_.find(key_of_(pending.chunk));
        if (found != slots_.end()) {
            chunk_slot& slot = found->second;
            slot.building    = false;
            if (in_reach_(pending.chunk)) {
                slot.revision = pending.revision;
                slot.boundary = pending.boundary;
                slot.built    = true;
                slot.tree     = std::move(tree);
                slot.basis.reset();
                if (slot.tree != nullptr) {
                    slot.basis = std::move(pending.snapshot);
                }
                show_(pending.chunk, slot);
                ++stats_.built;
                stats_.pages_scanned += scanned;
                note_(grid, pending.chunk);
            } else {
                release_(pending.chunk, slot);
                slots_.erase(found);
            }
        }

        if (index + 1 != pending_.size()) {
            pending_[index] = std::move(pending_.back());
        }
        pending_.pop_back();
    }
}

auto static_emitter_set::show_(
    vec3i chunk, chunk_slot& slot
) -> void {
    hide_(chunk, slot);

    const uint32 node_count = slot.tree != nullptr ? emitter_tree_node_count(*slot.tree) : 0;
    const uint32 face_count = slot.tree != nullptr ? slot.tree->face_count() : 0;
    if (node_count == 0) {
        node_ranges_.give_back(std::exchange(slot.nodes, {}));
        face_ranges_.give_back(std::exchange(slot.faces, {}));
        return;
    }

    if (emitter_range_allocator::capacity_for(node_count) != slot.nodes.capacity) {
        node_ranges_.give_back(slot.nodes);
        slot.nodes = node_ranges_.take(node_count);
        nodes_.reserve(node_ranges_.span());
    }
    if (emitter_range_allocator::capacity_for(face_count) != slot.faces.capacity) {
        face_ranges_.give_back(slot.faces);
        slot.faces = face_ranges_.take(face_count);
        faces_.reserve(face_ranges_.span());
    }

    flatten_emitter_tree(
        *slot.tree, chunk, falloff, slot.nodes.offset, slot.faces.offset, layout_scratch_
    );
    for (uint32 index = 0; index < layout_scratch_.nodes.size(); ++index) {
        nodes_.write(slot.nodes.offset + index, layout_scratch_.nodes[index]);
    }
    for (uint32 index = 0; index < layout_scratch_.faces.size(); ++index) {
        faces_.write(slot.faces.offset + index, layout_scratch_.faces[index]);
    }
    table_.write(light_tree_header_words + light_tree_cell(chunk), slot.nodes.offset + 1);

    slot.shown_nodes = node_count;
    slot.shown_faces = face_count;
    ++stats_.lit_chunks;
    stats_.nodes += node_count;
    stats_.faces += face_count;
}

auto static_emitter_set::hide_(
    vec3i chunk, chunk_slot& slot
) -> void {
    if (slot.shown_nodes == 0) {
        return;
    }
    const uint32 cell = light_tree_header_words + light_tree_cell(chunk);
    if (table_.mirror()[cell] == slot.nodes.offset + 1) {
        table_.write(cell, 0);
    }
    --stats_.lit_chunks;
    stats_.nodes -= std::exchange(slot.shown_nodes, 0);
    stats_.faces -= std::exchange(slot.shown_faces, 0);
}

auto static_emitter_set::release_(
    vec3i chunk, chunk_slot& slot
) -> void {
    hide_(chunk, slot);
    node_ranges_.give_back(std::exchange(slot.nodes, {}));
    face_ranges_.give_back(std::exchange(slot.faces, {}));
    slot.tree.reset();
    slot.basis.reset();
}

auto static_emitter_set::record_uploads(
    vk::CommandBuffer cmd, uint32 frame
) -> void {
    constexpr vk::PipelineStageFlags readers =
        vk::PipelineStageFlagBits::eComputeShader | vk::PipelineStageFlagBits::eFragmentShader;

    cmd.pipelineBarrier(
        readers,
        vk::PipelineStageFlagBits::eTransfer,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderRead,
            .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        },
        nullptr,
        nullptr
    );

    stats_.uploaded = table_.record_copies(cmd, frame) + nodes_.record_copies(cmd, frame) +
        faces_.record_copies(cmd, frame);

    cmd.pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer,
        readers,
        {},
        vk::MemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead,
        },
        nullptr,
        nullptr
    );

    bind_(frame);
}

}  // namespace vw::gfx
