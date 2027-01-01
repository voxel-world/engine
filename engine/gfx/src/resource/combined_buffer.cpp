module vw.gfx;

import std;
import vulkan;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import :vk;

namespace vw::gfx {

namespace {

auto is_axis_aligned(
    const mat4f& transform_matrix
) -> bool {
    constexpr float32 epsilon = 1e-4f;

    for (int32 row = 0; row < 3; ++row) {
        for (int32 col = 0; col < 3; ++col) {
            const float32 value = transform_matrix[row, col];
            const bool aligned  = row == col ? value > 0.0f : std::abs(value) <= epsilon;
            if (!aligned) {
                return false;
            }
        }
    }

    return true;
}

auto reach_of(
    const mesh& mesh_data
) -> std::pair<vec3f, vec3f> {
    constexpr float32 sway_margin = 1.0f;

    const float32 margin = mesh_data.sways ? sway_margin : 0.0f;
    const vec3i lo       = mesh_data.reach_min;
    const vec3i hi       = mesh_data.reach_max;

    return {
        vec3f{
            static_cast<float32>(lo.x) - margin,
            static_cast<float32>(lo.y) - margin,
            static_cast<float32>(lo.z) - margin
        },
        vec3f{
            static_cast<float32>(hi.x) + margin,
            static_cast<float32>(hi.y) + margin,
            static_cast<float32>(hi.z) + margin
        },
    };
}

auto instance_shading_column(
    const instance_shading& shading
) -> std::array<float32, 4> {
    return {
        shading.flash,
        shading.separate_cells ? 1.0F : 0.0F,
        shading.corners.packed_size,
        shading.corners.word_offset
    };
}

auto normal_matrix_of(
    const mat4f& transform_matrix, const instance_shading& shading
) -> mat4f {
    const mat4f& m = transform_matrix;
    std::array<std::array<float32, 3>, 3> cofactor{};
    for (int32 row = 0; row < 3; ++row) {
        const int32 r1 = (row + 1) % 3;
        const int32 r2 = (row + 2) % 3;
        for (int32 col = 0; col < 3; ++col) {
            const int32 c1     = (col + 1) % 3;
            const int32 c2     = (col + 2) % 3;
            cofactor[row][col] = (m[r1, c1] * m[r2, c2]) - (m[r1, c2] * m[r2, c1]);
        }
    }
    const float32 det =
        (m[0, 0] * cofactor[0][0]) + (m[0, 1] * cofactor[0][1]) + (m[0, 2] * cofactor[0][2]);

    mat4f normal = math::transpose_matrix(transform_matrix);
    if (!math::is_safe_zero(det)) {
        const float32 inverse_det = 1.0f / det;
        for (int32 row = 0; row < 3; ++row) {
            for (int32 col = 0; col < 3; ++col) {
                normal[row, col] = cofactor[row][col] * inverse_det;
            }
        }
        for (int32 col = 0; col < 3; ++col) {
            normal[3, col] = -(
                (normal[0, col] * m[0, 3]) + (normal[1, col] * m[1, 3]) + (normal[2, col] * m[2, 3])
            );
        }
    }
    const auto column = instance_shading_column(shading);
    for (int32 row = 0; row < 4; ++row) {
        normal[row, 3] = column[static_cast<std::size_t>(row)];
    }
    return normal;
}

}  // namespace

combined_buffer::~combined_buffer() {
    if (descriptor_pool_ == nullptr) {
        return;
    }
    for (vk::DescriptorSet set : compute_descriptor_sets_) {
        if (set) {
            static_cast<void>(context_->get_device().freeDescriptorSets(descriptor_pool_, set));
        }
    }
    for (vk::DescriptorSet set : descriptor_sets_) {
        if (set) {
            static_cast<void>(context_->get_device().freeDescriptorSets(descriptor_pool_, set));
        }
    }
}

combined_buffer::combined_buffer(
    vulkan_context& context,
    const buffer_chunk_size& chunk_size,
    vk::DescriptorPool descriptor_pool,
    vk::DescriptorSetLayout descriptor_set_layout,
    vk::DescriptorSetLayout compute_descriptor_set_layout,
    staging_buffer& staging,
    deletion_queue& deletion
)
    : context_(&context)
    , staging_(&staging)
    , deletion_(&deletion)
    , chunk_size_(chunk_size)
    , descriptor_pool_(descriptor_pool)
    , descriptor_set_layout_(descriptor_set_layout)
    , compute_descriptor_set_layout_(compute_descriptor_set_layout) {
    constexpr uint32 initial_bytes = 256 * 1024;
    const auto slot_bytes          = chunk_size_.quad_count * static_cast<uint32>(sizeof(quad));
    mesh_capacity_ =
        std::clamp(initial_bytes / std::max(slot_bytes, 1u), 4u, default_mesh_capacity_);

    quad_buffer_ = std::make_unique<device_storage_buffer>(
        *context_, mesh_capacity_ * chunk_size_.quad_count * sizeof(quad)
    );
    instance_index_buffer_ = std::make_unique<device_storage_buffer>(
        *context_, instance_capacity_ * sizeof(uint32), vk::BufferUsageFlagBits::eVertexBuffer
    );
    model_matrix_buffer_ =
        std::make_unique<device_storage_buffer>(*context_, instance_capacity_ * sizeof(mat4f));
    normal_matrix_buffer_ =
        std::make_unique<device_storage_buffer>(*context_, instance_capacity_ * sizeof(mat4f));
    previous_matrix_buffer_ =
        std::make_unique<device_storage_buffer>(*context_, instance_capacity_ * sizeof(mat4f));
    indirect_draw_buffer_ = std::make_unique<device_storage_buffer>(
        *context_,
        instance_capacity_ * faces_per_mesh * sizeof(draw_command),
        vk::BufferUsageFlagBits::eIndirectBuffer
    );
    aabb_buffer_ =
        std::make_unique<device_storage_buffer>(*context_, instance_capacity_ * 2 * sizeof(vec4f));
    culled_indirect_buffer_ = std::make_unique<device_storage_buffer>(
        *context_,
        instance_capacity_ * faces_per_mesh * cull_region_count * sizeof(draw_command),
        vk::BufferUsageFlagBits::eIndirectBuffer
    );
    count_buffer_ = std::make_unique<device_storage_buffer>(
        *context_,
        cull_region_count * sizeof(uint32),
        vk::BufferUsageFlagBits::eIndirectBuffer | vk::BufferUsageFlagBits::eTransferDst
    );
    visibility_buffer_ =
        std::make_unique<device_storage_buffer>(*context_, instance_capacity_ * sizeof(uint32));

    std::array<vk::DescriptorSetLayout, frames_in_flight> layouts{};
    layouts.fill(descriptor_set_layout_);

    const auto sets = vk_must(
        context_->get_device().allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = frames_in_flight,
            .pSetLayouts        = layouts.data(),
        }),
        "allocate combined buffer descriptor sets"
    );
    std::ranges::copy(sets, descriptor_sets_.begin());

    if (compute_descriptor_set_layout_) {
        layouts.fill(compute_descriptor_set_layout_);

        const auto compute_sets = vk_must(
            context_->get_device().allocateDescriptorSets({
                .descriptorPool     = descriptor_pool_,
                .descriptorSetCount = frames_in_flight,
                .pSetLayouts        = layouts.data(),
            }),
            "allocate compute descriptor sets"
        );
        std::ranges::copy(compute_sets, compute_descriptor_sets_.begin());
    }

    invalidate_descriptor_sets_();
}

auto combined_buffer::allocate(
    instance_key instance,
    mesh_version version,
    const mesh& mesh_data,
    const mat4f& transform_matrix,
    const vw::spatial::aabb& bounds,
    const instance_corners& corners
) -> void {
    const auto key = mesh_key_of(version.id, mesh_data.lod_step);

    if (!mesh_allocations_.contains(key)) {
        allocate_mesh(version, mesh_data);
    } else {
        write_mesh(version, mesh_data);
    }

    auto& mesh_alloc = mesh_allocations_[key];

    const auto instance_index = static_cast<uint32>(allocations_.size());
    if (instance_index >= instance_capacity_) {
        expand_instance_buffers_();
    }
    ++layout_revision_;

    const auto instance_staged = staging_->stage_struct(instance_index);
    staging_->copy_to(
        instance_index_buffer_->get_buffer(),
        instance_index * sizeof(uint32),
        instance_staged,
        sizeof(uint32)
    );

    write_draw_command_(instance_index, mesh_alloc);

    const auto model_staged = staging_->stage_struct(transform_matrix);
    staging_->copy_to(
        model_matrix_buffer_->get_buffer(),
        instance_index * sizeof(mat4f),
        model_staged,
        sizeof(mat4f)
    );
    write_previous_(instance_index, transform_matrix);

    const auto normal_matrix =
        normal_matrix_of(transform_matrix, instance_shading{.corners = corners});
    const auto normal_staged = staging_->stage_struct(normal_matrix);
    staging_->copy_to(
        normal_matrix_buffer_->get_buffer(),
        instance_index * sizeof(mat4f),
        normal_staged,
        sizeof(mat4f)
    );

    write_bounds_(instance_index, transform_matrix, bounds, mesh_alloc);

    allocations_[instance] = instance_allocation{
        .instance_index = instance_index,
        .key            = key,
        .transform      = transform_matrix,
        .bounds         = bounds,
        .before         = transform_matrix,
    };

    instance_keys_[instance_index] = instance;

    mesh_alloc.ref_count++;
    mesh_alloc.users.push_back(instance);
}

auto mesh_instance_bounds(
    const mesh_allocation& mesh_alloc, const mat4f& transform_matrix, const spatial::aabb& fallback
) -> spatial::aabb {
    vec3f lo = fallback.min;
    vec3f hi = fallback.max;

    if (mesh_alloc.quad_count > 0) {
        const vec3f middle = (mesh_alloc.reach_min + mesh_alloc.reach_max) * 0.5f;
        const vec3f half   = (mesh_alloc.reach_max - mesh_alloc.reach_min) * 0.5f;
        const mat4f& m     = transform_matrix;
        const float32 sway_reach =
            mesh_alloc.sways ? math::length(vec3f{m[0, 0], m[1, 0], m[2, 0]}) : 0.0F;
        std::array<float32, 3> centre{};
        std::array<float32, 3> reach{};
        for (int32 row = 0; row < 3; ++row) {
            centre[static_cast<std::size_t>(row)] = (m[row, 0] * middle.x) +
                (m[row, 1] * middle.y) + (m[row, 2] * middle.z) + m[row, 3];
            reach[static_cast<std::size_t>(row)] = (std::abs(m[row, 0]) * half.x) +
                (std::abs(m[row, 1]) * half.y) + (std::abs(m[row, 2]) * half.z);
            if (mesh_alloc.sways) {
                const float32 local_padding =
                    std::abs(m[row, 0]) + std::abs(m[row, 1]) + std::abs(m[row, 2]);
                reach[static_cast<std::size_t>(row)] += std::max(0.0F, sway_reach - local_padding);
            }
        }
        lo = vec3f{centre[0] - reach[0], centre[1] - reach[1], centre[2] - reach[2]};
        hi = vec3f{centre[0] + reach[0], centre[1] + reach[1], centre[2] + reach[2]};
    }
    return {lo, hi};
}

auto combined_buffer::write_bounds_(
    uint32 instance_index,
    const mat4f& transform_matrix,
    const vw::spatial::aabb& bounds,
    const mesh_allocation& mesh_alloc
) -> void {
    const auto transformed = mesh_instance_bounds(mesh_alloc, transform_matrix, bounds);
    const vec3f lo         = transformed.min;
    const vec3f hi         = transformed.max;

    const std::array<vec4f, 2> aabb_data{
        vec4f{lo.x, lo.y, lo.z, is_axis_aligned(transform_matrix) ? 1.0f : 0.0f},
        vec4f{hi.x, hi.y, hi.z, 0.0f},
    };
    const auto aabb_staged = staging_->stage_struct(aabb_data);
    staging_->copy_to(
        aabb_buffer_->get_buffer(),
        instance_index * 2 * sizeof(vec4f),
        aabb_staged,
        2 * sizeof(vec4f)
    );
}

auto combined_buffer::write_draw_command_(
    uint32 instance_index, const mesh_allocation& mesh_alloc
) -> void {
    std::array<draw_command, faces_per_mesh> commands{};
    uint32 offset = mesh_alloc.quad_offset;

    for (uint32 face = 0; face < faces_per_mesh; ++face) {
        const auto count = mesh_alloc.face_counts[face];
        commands[face]   = draw_command{
              .index_count    = count * 6,
              .instance_count = 1,
              .first_index    = 0,
              .vertex_offset  = static_cast<int32>(offset * 4),
              .first_instance = instance_index,
        };
        offset += count;
    }

    const auto staged = staging_->stage_struct(commands);
    staging_->copy_to(
        indirect_draw_buffer_->get_buffer(),
        instance_index * faces_per_mesh * sizeof(draw_command),
        staged,
        sizeof(commands)
    );
}

auto combined_buffer::allocate_mesh(
    mesh_version version, const mesh& mesh_data
) -> void {
    const auto quad_count = static_cast<uint32>(mesh_data.quads.size());
    uint32 quad_offset    = quad_used_;

    if (!free_slots_.empty()) {
        quad_offset = free_slots_.back().quad_offset;
        free_slots_.pop_back();
    } else {
        quad_used_ += chunk_size_.quad_count;
    }

    mesh_peak_ = std::max(mesh_peak_, static_cast<uint32>(mesh_allocations_.size()) + 1);

    if (quad_used_ > mesh_capacity_ * chunk_size_.quad_count) {
        expand_mesh_buffers_();
    }

    const auto quads_staged = staging_->stage_vector(mesh_data.quads);
    staging_->copy_to(
        quad_buffer_->get_buffer(),
        quad_offset * sizeof(quad),
        quads_staged,
        quad_count * sizeof(quad)
    );

    mesh_allocation new_mesh_alloc{};
    new_mesh_alloc.quad_offset                                   = quad_offset;
    new_mesh_alloc.quad_count                                    = quad_count;
    new_mesh_alloc.revision                                      = version.revision;
    new_mesh_alloc.boundary_revision                             = mesh_data.boundary_revision;
    new_mesh_alloc.ref_count                                     = 0;
    new_mesh_alloc.face_counts                                   = mesh_data.face_counts;
    new_mesh_alloc.sways                                         = mesh_data.sways;
    std::tie(new_mesh_alloc.reach_min, new_mesh_alloc.reach_max) = reach_of(mesh_data);

    mesh_allocations_[mesh_key_of(version.id, mesh_data.lod_step)] = new_mesh_alloc;
}

auto combined_buffer::write_mesh(
    mesh_version version, const mesh& mesh_data
) -> void {
    const auto key   = mesh_key_of(version.id, mesh_data.lod_step);
    auto& mesh_alloc = mesh_allocations_[key];
    if (mesh_alloc.revision == version.revision &&
        mesh_alloc.boundary_revision == mesh_data.boundary_revision) {
        return;
    }

    const auto quad_count = static_cast<uint32>(mesh_data.quads.size());

    const auto quads_staged = staging_->stage_vector(mesh_data.quads);
    staging_->copy_to(
        quad_buffer_->get_buffer(),
        mesh_alloc.quad_offset * sizeof(quad),
        quads_staged,
        quad_count * sizeof(quad)
    );

    mesh_alloc.quad_count                                = quad_count;
    mesh_alloc.revision                                  = version.revision;
    mesh_alloc.boundary_revision                         = mesh_data.boundary_revision;
    mesh_alloc.face_counts                               = mesh_data.face_counts;
    mesh_alloc.sways                                     = mesh_data.sways;
    std::tie(mesh_alloc.reach_min, mesh_alloc.reach_max) = reach_of(mesh_data);

    for (const instance_key user : mesh_alloc.users) {
        const auto& allocation = allocations_.at(user);
        write_draw_command_(allocation.instance_index, mesh_alloc);
        write_bounds_(
            allocation.instance_index, allocation.transform, allocation.bounds, mesh_alloc
        );
    }
}

auto combined_buffer::write_transform(
    instance_key instance,
    const mat4f& transform_matrix,
    const vw::spatial::aabb& bounds,
    const instance_shading& shading
) -> void {
    auto& held                  = allocations_[instance];
    const uint32 instance_index = held.instance_index;
    if (motion_.moves(instance)) {
        held.before = held.transform;
        write_previous_(instance_index, held.before);
    }
    held.transform = transform_matrix;
    held.bounds    = bounds;

    const auto model_staged = staging_->stage_struct(transform_matrix);
    staging_->copy_to(
        model_matrix_buffer_->get_buffer(),
        instance_index * sizeof(mat4f),
        model_staged,
        sizeof(mat4f)
    );

    const auto normal_matrix = normal_matrix_of(transform_matrix, shading);
    const auto normal_staged = staging_->stage_struct(normal_matrix);
    staging_->copy_to(
        normal_matrix_buffer_->get_buffer(),
        instance_index * sizeof(mat4f),
        normal_staged,
        sizeof(mat4f)
    );

    write_bounds_(instance_index, transform_matrix, bounds, mesh_allocations_[held.key]);
}

auto combined_buffer::write_previous_(
    uint32 instance_index, const mat4f& transform_matrix
) -> void {
    const auto previous_staged = staging_->stage_struct(transform_matrix);
    staging_->copy_to(
        previous_matrix_buffer_->get_buffer(),
        instance_index * sizeof(mat4f),
        previous_staged,
        sizeof(mat4f)
    );
}

auto combined_buffer::settle_motion() -> void {
    const std::vector<instance_key> resting = motion_.settle();
    for (std::size_t i = 0; i < resting.size(); ++i) {
        if (staging_->available() < sizeof(mat4f)) {
            motion_.keep(std::span{resting}.subspan(i));
            return;
        }
        auto& held  = allocations_[resting[i]];
        held.before = held.transform;
        write_previous_(held.instance_index, held.before);
    }
}

auto combined_buffer::write_visibility(
    std::span<const uint32> flags
) -> void {
    if (flags.empty()) {
        return;
    }

    const auto bytes  = flags.size() * sizeof(uint32);
    const auto staged = staging_->stage(flags.data(), bytes);
    staging_->copy_to(visibility_buffer_->get_buffer(), 0, staged, bytes);
}

auto combined_buffer::free(
    instance_key instance
) -> std::optional<instance_key> {
    ++layout_revision_;
    auto& allocation = allocations_[instance];

    auto& mesh_alloc = mesh_allocations_[allocation.key];
    mesh_alloc.ref_count--;
    if (const auto user = std::ranges::find(mesh_alloc.users, instance);
        user != mesh_alloc.users.end()) {
        *user = mesh_alloc.users.back();
        mesh_alloc.users.pop_back();
    }

    if (mesh_alloc.ref_count <= 0) {
        free_slots_.push_back({.quad_offset = mesh_alloc.quad_offset});
        mesh_allocations_.erase(allocation.key);
    }

    std::optional<instance_key> swapped;

    const auto last_index = static_cast<uint32>(allocations_.size() - 1);
    bool need_swap = allocation.instance_index != last_index && last_index < allocations_.size();
    if (need_swap) {
        const instance_key last = instance_keys_[last_index];
        auto& last_allocation   = allocations_[last];

        const auto& last_mesh_alloc = mesh_allocations_[last_allocation.key];
        write_draw_command_(allocation.instance_index, last_mesh_alloc);
        write_previous_(allocation.instance_index, last_allocation.before);

        last_allocation.instance_index            = allocation.instance_index;
        instance_keys_[allocation.instance_index] = last;

        swapped = last;
    }

    motion_.forget(instance);
    allocations_.erase(instance);
    return swapped;
}

auto combined_buffer::get_allocation(
    instance_key instance
) -> const instance_allocation& {
    return allocations_[instance];
}

auto combined_buffer::get_quad_buffer() const -> vk::Buffer {
    return quad_buffer_->get_buffer();
}

auto combined_buffer::expand_mesh_buffers_() -> void {
    const auto old_bytes = (mesh_capacity_ * chunk_size_.quad_count) * sizeof(quad);

    const auto slot_bytes =
        std::max<std::size_t>(static_cast<std::size_t>(chunk_size_.quad_count) * sizeof(quad), 1);
    const auto capped_slots =
        static_cast<uint32>(std::max<std::size_t>(growth_cap_bytes_ / slot_bytes, 1));

    mesh_capacity_ += std::min((mesh_capacity_ + 1) / 2, capped_slots);

    auto new_quad_buffer = std::make_unique<device_storage_buffer>(
        *context_, mesh_capacity_ * chunk_size_.quad_count * sizeof(quad)
    );

    staging_->replace_buffer(quad_buffer_->get_buffer(), new_quad_buffer->get_buffer());

    staging_->copy_buffer(
        quad_buffer_->get_buffer(), 0, new_quad_buffer->get_buffer(), 0, old_bytes
    );

    deletion_->retire(std::exchange(quad_buffer_, std::move(new_quad_buffer)));

    invalidate_descriptor_sets_();
}

auto combined_buffer::expand_instance_buffers_() -> void {
    const auto instance_count = allocations_.size();

    instance_capacity_ *= 2;

    auto new_model_matrix_buffer =
        std::make_unique<device_storage_buffer>(*context_, instance_capacity_ * sizeof(mat4f));
    auto new_normal_matrix_buffer =
        std::make_unique<device_storage_buffer>(*context_, instance_capacity_ * sizeof(mat4f));
    auto new_previous_matrix_buffer =
        std::make_unique<device_storage_buffer>(*context_, instance_capacity_ * sizeof(mat4f));
    auto new_indirect_draw_buffer = std::make_unique<device_storage_buffer>(
        *context_,
        instance_capacity_ * faces_per_mesh * sizeof(draw_command),
        vk::BufferUsageFlagBits::eIndirectBuffer
    );
    auto new_instance_index_buffer = std::make_unique<device_storage_buffer>(
        *context_, instance_capacity_ * sizeof(uint32), vk::BufferUsageFlagBits::eVertexBuffer
    );
    auto new_aabb_buffer =
        std::make_unique<device_storage_buffer>(*context_, instance_capacity_ * 2 * sizeof(vec4f));

    staging_->replace_buffer(
        model_matrix_buffer_->get_buffer(), new_model_matrix_buffer->get_buffer()
    );
    staging_->replace_buffer(
        normal_matrix_buffer_->get_buffer(), new_normal_matrix_buffer->get_buffer()
    );
    staging_->replace_buffer(
        previous_matrix_buffer_->get_buffer(), new_previous_matrix_buffer->get_buffer()
    );
    staging_->replace_buffer(
        indirect_draw_buffer_->get_buffer(), new_indirect_draw_buffer->get_buffer()
    );
    staging_->replace_buffer(
        instance_index_buffer_->get_buffer(), new_instance_index_buffer->get_buffer()
    );
    staging_->replace_buffer(aabb_buffer_->get_buffer(), new_aabb_buffer->get_buffer());

    staging_->copy_buffer(
        model_matrix_buffer_->get_buffer(),
        0,
        new_model_matrix_buffer->get_buffer(),
        0,
        instance_count * sizeof(mat4f)
    );
    staging_->copy_buffer(
        normal_matrix_buffer_->get_buffer(),
        0,
        new_normal_matrix_buffer->get_buffer(),
        0,
        instance_count * sizeof(mat4f)
    );
    staging_->copy_buffer(
        previous_matrix_buffer_->get_buffer(),
        0,
        new_previous_matrix_buffer->get_buffer(),
        0,
        instance_count * sizeof(mat4f)
    );
    staging_->copy_buffer(
        indirect_draw_buffer_->get_buffer(),
        0,
        new_indirect_draw_buffer->get_buffer(),
        0,
        instance_count * faces_per_mesh * sizeof(draw_command)
    );
    staging_->copy_buffer(
        instance_index_buffer_->get_buffer(),
        0,
        new_instance_index_buffer->get_buffer(),
        0,
        instance_count * sizeof(uint32)
    );
    staging_->copy_buffer(
        aabb_buffer_->get_buffer(),
        0,
        new_aabb_buffer->get_buffer(),
        0,
        instance_count * 2 * sizeof(vec4f)
    );

    deletion_->retire(std::exchange(model_matrix_buffer_, std::move(new_model_matrix_buffer)));
    deletion_->retire(std::exchange(normal_matrix_buffer_, std::move(new_normal_matrix_buffer)));
    deletion_->retire(
        std::exchange(previous_matrix_buffer_, std::move(new_previous_matrix_buffer))
    );
    deletion_->retire(std::exchange(indirect_draw_buffer_, std::move(new_indirect_draw_buffer)));
    deletion_->retire(std::exchange(instance_index_buffer_, std::move(new_instance_index_buffer)));
    deletion_->retire(std::exchange(aabb_buffer_, std::move(new_aabb_buffer)));

    deletion_->retire(
        std::exchange(
            culled_indirect_buffer_,
            std::make_unique<device_storage_buffer>(
                *context_,
                instance_capacity_ * faces_per_mesh * cull_region_count * sizeof(draw_command),
                vk::BufferUsageFlagBits::eIndirectBuffer
            )
        )
    );
    deletion_->retire(
        std::exchange(
            count_buffer_,
            std::make_unique<device_storage_buffer>(
                *context_,
                cull_region_count * sizeof(uint32),
                vk::BufferUsageFlagBits::eIndirectBuffer | vk::BufferUsageFlagBits::eTransferDst
            )
        )
    );

    deletion_->retire(
        std::exchange(
            visibility_buffer_,
            std::make_unique<device_storage_buffer>(*context_, instance_capacity_ * sizeof(uint32))
        )
    );

    invalidate_descriptor_sets_();
}

auto combined_buffer::update_descriptor_set_(
    uint32 frame
) -> void {
    const vk::DescriptorBufferInfo model_buffer_info{
        .buffer = model_matrix_buffer_->get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };

    const vk::DescriptorBufferInfo normal_buffer_info{
        .buffer = normal_matrix_buffer_->get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };

    const vk::DescriptorBufferInfo quad_buffer_info{
        .buffer = quad_buffer_->get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };

    const vk::DescriptorBufferInfo previous_buffer_info{
        .buffer = previous_matrix_buffer_->get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };

    const std::array descriptor_writes{
        vk::WriteDescriptorSet{
            .dstSet          = descriptor_sets_[frame],
            .dstBinding      = 0,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &model_buffer_info,
        },
        vk::WriteDescriptorSet{
            .dstSet          = descriptor_sets_[frame],
            .dstBinding      = 1,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &normal_buffer_info,
        },
        vk::WriteDescriptorSet{
            .dstSet          = descriptor_sets_[frame],
            .dstBinding      = 2,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &quad_buffer_info,
        },
        vk::WriteDescriptorSet{
            .dstSet          = descriptor_sets_[frame],
            .dstBinding      = 3,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &previous_buffer_info,
        },
    };

    context_->get_device().updateDescriptorSets(descriptor_writes, nullptr);
}

auto combined_buffer::update_compute_descriptor_set_(
    uint32 frame
) -> void {
    const vk::DescriptorBufferInfo indirect_info{
        .buffer = indirect_draw_buffer_->get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };

    const vk::DescriptorBufferInfo aabb_info{
        .buffer = aabb_buffer_->get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };

    const vk::DescriptorBufferInfo culled_info{
        .buffer = culled_indirect_buffer_->get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };

    const vk::DescriptorBufferInfo count_info{
        .buffer = count_buffer_->get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };

    const vk::DescriptorBufferInfo visibility_info{
        .buffer = visibility_buffer_->get_buffer(),
        .offset = 0,
        .range  = vk::WholeSize,
    };

    const std::array writes{
        vk::WriteDescriptorSet{
            .dstSet          = compute_descriptor_sets_[frame],
            .dstBinding      = 0,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &indirect_info,
        },
        vk::WriteDescriptorSet{
            .dstSet          = compute_descriptor_sets_[frame],
            .dstBinding      = 1,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &aabb_info,
        },
        vk::WriteDescriptorSet{
            .dstSet          = compute_descriptor_sets_[frame],
            .dstBinding      = 2,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &culled_info,
        },
        vk::WriteDescriptorSet{
            .dstSet          = compute_descriptor_sets_[frame],
            .dstBinding      = 3,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &count_info,
        },
        vk::WriteDescriptorSet{
            .dstSet          = compute_descriptor_sets_[frame],
            .dstBinding      = 4,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo     = &visibility_info,
        },
    };

    context_->get_device().updateDescriptorSets(writes, nullptr);
}

auto combined_buffer::invalidate_descriptor_sets_() -> void {
    constexpr uint32 all_frames = (uint32{1} << frames_in_flight) - 1;

    stale_frames_ = all_frames;
    if (compute_descriptor_sets_.front()) {
        stale_compute_frames_ = all_frames;
    }
}

auto combined_buffer::get_descriptor_set(
    uint32 frame
) -> vk::DescriptorSet {
    const uint32 bit = uint32{1} << frame;
    if ((stale_frames_ & bit) != 0) {
        update_descriptor_set_(frame);
        stale_frames_ &= ~bit;
    }
    return descriptor_sets_[frame];
}

auto combined_buffer::get_compute_descriptor_set(
    uint32 frame
) -> vk::DescriptorSet {
    const uint32 bit = uint32{1} << frame;
    if ((stale_compute_frames_ & bit) != 0) {
        update_compute_descriptor_set_(frame);
        stale_compute_frames_ &= ~bit;
    }
    return compute_descriptor_sets_[frame];
}

auto combined_buffer::get_instance_count() const -> uint32 {
    return static_cast<uint32>(allocations_.size());
}

auto combined_buffer::get_draw_command_count() const -> uint32 {
    return static_cast<uint32>(allocations_.size()) * faces_per_mesh;
}

auto combined_buffer::get_instance_index_buffer() const -> vk::Buffer {
    return instance_index_buffer_->get_buffer();
}

auto combined_buffer::get_indirect_draw_buffer() const -> vk::Buffer {
    return indirect_draw_buffer_->get_buffer();
}

auto combined_buffer::get_aabb_buffer() const -> vk::Buffer {
    return aabb_buffer_->get_buffer();
}

auto combined_buffer::get_culled_indirect_buffer() const -> vk::Buffer {
    return culled_indirect_buffer_->get_buffer();
}

auto combined_buffer::get_count_buffer() const -> vk::Buffer {
    return count_buffer_->get_buffer();
}

auto combined_buffer::get_model_matrix_buffer() const -> vk::Buffer {
    return model_matrix_buffer_->get_buffer();
}

auto combined_buffer::get_previous_matrix_buffer() const -> vk::Buffer {
    return previous_matrix_buffer_->get_buffer();
}

auto combined_buffer::get_normal_matrix_buffer() const -> vk::Buffer {
    return normal_matrix_buffer_->get_buffer();
}

auto combined_buffer::is_empty() const -> bool {
    return allocations_.empty();
}

auto combined_buffer::get_stats() const -> const combined_buffer_stats& {
    stats_.chunk_size        = chunk_size_;
    stats_.mesh_capacity     = mesh_capacity_;
    stats_.mesh_count        = static_cast<uint32>(mesh_allocations_.size());
    stats_.mesh_peak         = mesh_peak_;
    stats_.mesh_high_water   = chunk_size_.quad_count > 0 ? quad_used_ / chunk_size_.quad_count : 0;
    stats_.instance_capacity = instance_capacity_;
    stats_.instance_count    = static_cast<uint32>(allocations_.size());
    stats_.quad_load_min     = 0.f;
    stats_.quad_load_max     = 0.f;
    stats_.quad_load_avg     = 0.f;

    if (mesh_allocations_.empty()) {
        return stats_;
    }

    float32 load_avg_sum = 0.0f;

    for (const auto& mesh_alloc : mesh_allocations_ | std::views::values) {
        float32 load = 0.0f;
        if (chunk_size_.quad_count > 0) {
            load = static_cast<float32>(mesh_alloc.quad_count) /
                static_cast<float32>(chunk_size_.quad_count);
        }
        if (load < stats_.quad_load_min || stats_.quad_load_min == 0.0f) {
            stats_.quad_load_min = load;
        }
        if (load > stats_.quad_load_max) {
            stats_.quad_load_max = load;
        }
        load_avg_sum += load;
    }

    stats_.quad_load_avg = load_avg_sum / static_cast<float32>(mesh_allocations_.size());

    return stats_;
}
}  // namespace vw::gfx
