module vw.gfx;

import std;
import vulkan;
import vw.core;
import :vk;

namespace vw::gfx {
namespace {

constexpr float32 far_away         = 1.0e30F;
constexpr float32 still_eps        = 1.0e-12F;
constexpr std::size_t header_bytes = sizeof(vec4<uint32>);

auto axis_of(
    const vec3f& v, int32 axis
) -> float32 {
    return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
}

auto set_axis(
    vec3f& v, int32 axis, float32 value
) -> void {
    (axis == 0 ? v.x : (axis == 1 ? v.y : v.z)) = value;
}

auto axis_of(
    const vec3i& v, int32 axis
) -> int32 {
    return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
}

auto point_of(
    const mat4f& m, vec3f p
) -> vec3f {
    const vec4f out = m * vec4f{p.x, p.y, p.z, 1.0F};
    return {out.x, out.y, out.z};
}

auto direction_of(
    const mat4f& m, vec3f d
) -> vec3f {
    const vec4f out = m * vec4f{d.x, d.y, d.z, 0.0F};
    return {out.x, out.y, out.z};
}

auto solid_at(
    std::span<const uint32> words, const vec4<uint32>& volume, vec3i size, vec3i cell
) -> bool {
    const uint32 row_words = ::vw::content::bit_row_words(size.x);
    const auto row         = static_cast<std::size_t>(cell.y + (size.y * cell.z)) * row_words;
    const std::size_t at =
        static_cast<std::size_t>(volume.y) + row + (static_cast<uint32>(cell.x) >> 5U);
    if (at >= words.size()) {
        return false;
    }
    return ((words[at] >> (static_cast<uint32>(cell.x) & 31U)) & 1U) != 0;
}

auto box_entry(
    vec3f low, vec3f high, vec3f origin, vec3f inverse, float32 reach
) -> std::optional<float32> {
    float32 enter = 0.0F;
    float32 leave = reach;
    for (int32 axis = 0; axis < 3; ++axis) {
        const float32 o  = axis_of(origin, axis);
        const float32 iv = axis_of(inverse, axis);
        const float32 a  = (axis_of(low, axis) - o) * iv;
        const float32 b  = (axis_of(high, axis) - o) * iv;
        enter            = std::max(enter, std::min(a, b));
        leave            = std::min(leave, std::max(a, b));
    }
    if (enter > leave) {
        return std::nullopt;
    }
    return enter;
}

auto safe_inverse(
    vec3f d
) -> vec3f {
    const auto one = [](float32 v) -> float32 {
        if (std::abs(v) < still_eps) {
            return v < 0.0F ? -far_away : far_away;
        }
        return 1.0F / v;
    };
    return {one(d.x), one(d.y), one(d.z)};
}

auto sphere_meets_box(
    vec3f centre, float32 radius, vec3f low, vec3f high
) -> bool {
    const vec3f nearest = math::min(math::max(centre, low), high);
    const vec3f apart   = nearest - centre;
    return math::dot(apart, apart) <= radius * radius;
}

struct light_tree_builder {
    std::vector<gpu_model_node> leaves;
    std::vector<gpu_model_node>* out = nullptr;

    auto build(
        uint32 node, uint32 first, uint32 count, uint32 skip
    ) -> void {
        if (count == 1) {
            gpu_model_node& leaf = (*out)[node];
            leaf                 = leaves[first];
            leaf.count           = 1U | (skip << model_ray_skip_shift);
            return;
        }

        const uint32 half   = count / 2;
        const auto children = static_cast<uint32>(out->size());
        out->resize(out->size() + 2);
        build(children, first, half, children + 1);
        build(children + 1, first + half, count - half, skip);

        const gpu_model_node& left  = (*out)[children];
        const gpu_model_node& right = (*out)[children + 1];
        gpu_model_node& inner       = (*out)[node];
        inner.low                   = math::min(left.low, right.low);
        inner.high                  = math::max(left.high, right.high);
        inner.first                 = children;
        inner.count                 = skip << model_ray_skip_shift;
    }
};

struct builder {
    std::span<const model_ray_entry> entries;
    std::vector<uint32> order;
    model_ray_scene* out = nullptr;
    uint32 depth         = 0;

    auto centre_(
        uint32 index
    ) const -> vec3f {
        const model_ray_entry& entry = entries[index];
        return (entry.low + entry.high) * 0.5F;
    }

    auto build(
        uint32 node, uint32 first, uint32 count, uint32 level, uint32 skip
    ) -> void {
        depth = std::max(depth, level + 1);

        vec3f low{far_away};
        vec3f high{-far_away};
        vec3f centre_low{far_away};
        vec3f centre_high{-far_away};
        for (uint32 i = first; i < first + count; ++i) {
            const model_ray_entry& entry = entries[order[i]];
            low                          = math::min(low, entry.low);
            high                         = math::max(high, entry.high);
            const vec3f centre           = centre_(order[i]);
            centre_low                   = math::min(centre_low, centre);
            centre_high                  = math::max(centre_high, centre);
        }

        gpu_model_node& held = out->nodes[node];
        held.low             = low;
        held.high            = high;

        if (count <= model_ray_leaf_models) {
            held.first = first;
            held.count = count | (skip << model_ray_skip_shift);
            return;
        }

        const vec3f spread = centre_high - centre_low;
        const int32 axis =
            spread.x >= spread.y ? (spread.x >= spread.z ? 0 : 2) : (spread.y >= spread.z ? 1 : 2);
        const uint32 half = count / 2;
        const auto begin  = order.begin() + first;
        std::nth_element(begin, begin + half, begin + count, [&](uint32 a, uint32 b) {
            const float32 ca = axis_of(centre_(a), axis);
            const float32 cb = axis_of(centre_(b), axis);
            return ca < cb || (ca == cb && a < b);
        });

        const auto children = static_cast<uint32>(out->nodes.size());
        out->nodes.resize(out->nodes.size() + 2);
        out->nodes[node].first = children;
        out->nodes[node].count = skip << model_ray_skip_shift;

        build(children, first, half, level + 1, children + 1);
        build(children + 1, first + half, count - half, level + 1, skip);
    }
};

}  // namespace

auto pack_model_volume(
    vec3i size, uint32 word_offset
) -> vec4<uint32> {
    return {
        static_cast<uint32>(size.x) | (static_cast<uint32>(size.y) << 8U) |
            (static_cast<uint32>(size.z) << 16U),
        word_offset,
        0,
        0,
    };
}

auto model_volume_size(
    const vec4<uint32>& volume
) -> vec3i {
    return {
        static_cast<int32>(volume.x & 255U),
        static_cast<int32>((volume.x >> 8U) & 255U),
        static_cast<int32>((volume.x >> 16U) & 255U),
    };
}

auto cell_ray_entry(
    vec3f center, vec4f grid
) -> model_ray_entry {
    const vec3f low = (center - vec3f{grid.x, grid.y, grid.z}) * grid.w - vec3f{0.5F};
    auto volume     = pack_model_volume({1, 1, 1}, 0);
    volume.w        = 1;
    return {
        .ray  = {.to_model = math::translation_matrix(-low), .volume = volume},
        .low  = low,
        .high = low + vec3f{1.0F}
    };
}

auto model_ray_entry_of(
    const model_volume_instance& source, vec4f grid
) -> std::optional<model_ray_entry> {
    if (!source.corners.has_volume() || grid.w <= 0.0F) {
        return std::nullopt;
    }

    const auto packed = static_cast<uint32>(source.corners.packed_size + 0.5F);
    const auto offset = static_cast<uint32>(source.corners.word_offset + 0.5F);
    const vec4<uint32> volume{packed, offset, source.tag, 0};
    const vec3i size = model_volume_size(volume);
    if (size.x <= 0 || size.y <= 0 || size.z <= 0) {
        return std::nullopt;
    }

    const auto from_model = math::inverse_matrix(source.transform);
    if (!from_model) {
        return std::nullopt;
    }

    const vec3f base{grid.x, grid.y, grid.z};
    const mat4f world_of_grid =
        math::translation_matrix(base) * math::scale_matrix(vec3f{1.0F / grid.w});
    const mat4f grid_of_world = math::scale_matrix(vec3f{grid.w}) * math::translation_matrix(-base);
    const mat4f grid_of_model = grid_of_world * source.transform;

    model_ray_entry entry{
        .ray  = gpu_model_ray{.to_model = *from_model * world_of_grid, .volume = volume},
        .low  = vec3f{far_away},
        .high = vec3f{-far_away},
    };
    for (int32 corner = 0; corner < 8; ++corner) {
        const vec3f at{
            (corner & 1) != 0 ? static_cast<float32>(size.x) : 0.0F,
            (corner & 2) != 0 ? static_cast<float32>(size.y) : 0.0F,
            (corner & 4) != 0 ? static_cast<float32>(size.z) : 0.0F,
        };
        const vec3f placed = point_of(grid_of_model, at);
        entry.low          = math::min(entry.low, placed);
        entry.high         = math::max(entry.high, placed);
    }
    return entry;
}

auto build_model_ray_scene(
    std::span<const model_ray_entry> entries, model_ray_scene& out
) -> uint32 {
    out.nodes.clear();
    out.models.clear();
    out.boxes.clear();
    if (entries.empty()) {
        return 0;
    }

    builder build{.entries = entries, .out = &out};
    build.order.resize(entries.size());
    std::iota(build.order.begin(), build.order.end(), 0U);

    out.nodes.reserve((entries.size() * 2) + 1);
    out.nodes.resize(1);
    build.build(0, 0, static_cast<uint32>(entries.size()), 0, model_ray_skip_end);

    out.models.reserve(entries.size());
    out.boxes.reserve(entries.size());
    for (const uint32 index : build.order) {
        const model_ray_entry& entry = entries[index];
        out.boxes.push_back({
            .low   = entry.low,
            .first = static_cast<uint32>(out.models.size()),
            .high  = entry.high,
        });
        out.models.push_back(entry.ray);
    }
    return build.depth;
}

auto build_model_ray_light_lists(
    const model_ray_scene& scene,
    std::span<const model_ray_light> lights,
    model_ray_light_lists& out
) -> void {
    out.spans.clear();
    out.boxes.clear();
    out.spans.reserve(lights.size());
    light_tree_builder tree{.out = &out.boxes};
    for (const model_ray_light& light : lights) {
        tree.leaves.clear();
        uint32 at = scene.nodes.empty() ? model_ray_skip_end : 0;
        while (at != model_ray_skip_end) {
            const gpu_model_node& node = scene.nodes[at];
            const uint32 models        = model_ray_node_models(node);
            if (!sphere_meets_box(light.centre, light.radius, node.low, node.high)) {
                at = model_ray_node_skip(node);
                continue;
            }
            if (models == 0) {
                at = node.first;
                continue;
            }
            at = model_ray_node_skip(node);
            for (uint32 i = node.first; i < node.first + models; ++i) {
                const gpu_model_node& box = scene.boxes[i];
                const bool skipped =
                    light.skip_model != 0 && scene.models[i].volume.z == light.skip_model;
                if (!skipped && sphere_meets_box(light.centre, light.radius, box.low, box.high)) {
                    tree.leaves.push_back(box);
                }
            }
        }
        const auto first = static_cast<uint32>(out.boxes.size());
        if (!tree.leaves.empty()) {
            out.boxes.resize(out.boxes.size() + 1);
            tree.build(first, 0, static_cast<uint32>(tree.leaves.size()), model_ray_skip_end);
        }
        out.spans.push_back({first, static_cast<uint32>(out.boxes.size()) - first});
    }
}

auto trace_model_light_list(
    const model_ray_scene& scene,
    const model_ray_light_lists& lists,
    std::span<const uint32> words,
    uint32 light,
    vec3f origin,
    vec3f direction,
    float32 reach
) -> bool {
    if (light >= lists.spans.size()) {
        return false;
    }
    const vec3f inv          = safe_inverse(direction);
    const vec2<uint32>& span = lists.spans[light];
    uint32 at                = span.y == 0 ? model_ray_skip_end : span.x;
    while (at != model_ray_skip_end) {
        const gpu_model_node& node = lists.boxes[at];
        if (!box_entry(node.low, node.high, origin, inv, reach)) {
            at = model_ray_node_skip(node);
            continue;
        }
        if (model_ray_node_models(node) == 0) {
            at = node.first;
            continue;
        }
        at = model_ray_node_skip(node);
        if (trace_model_volume(words, scene.models[node.first], origin, direction, reach)) {
            return true;
        }
    }
    return false;
}

auto trace_model_volume(
    std::span<const uint32> words,
    const gpu_model_ray& model,
    vec3f origin,
    vec3f direction,
    float32 reach
) -> std::optional<float32> {
    const vec3i size = model_volume_size(model.volume);
    const vec3f o    = point_of(model.to_model, origin);
    const vec3f d    = direction_of(model.to_model, direction);
    const vec3f inv  = safe_inverse(d);

    const auto entered = box_entry(
        vec3f{0.0F},
        vec3f{
            static_cast<float32>(size.x), static_cast<float32>(size.y), static_cast<float32>(size.z)
        },
        o,
        inv,
        reach
    );
    if (!entered || model.volume.w == 1) {
        return entered;
    }

    float32 t       = *entered;
    const vec3f at  = o + (d * t);
    vec3i cell      = {};
    vec3i step      = {};
    vec3f next      = {};
    vec3f delta     = {};
    int32* cells[3] = {&cell.x, &cell.y, &cell.z};
    int32* steps[3] = {&step.x, &step.y, &step.z};
    for (int32 axis = 0; axis < 3; ++axis) {
        const float32 di = axis_of(d, axis);
        const int32 last = axis_of(size, axis) - 1;
        *cells[axis]     = std::clamp(static_cast<int32>(std::floor(axis_of(at, axis))), 0, last);
        *steps[axis]     = std::abs(di) < still_eps ? 0 : (di > 0.0F ? 1 : -1);
        if (*steps[axis] == 0) {
            set_axis(next, axis, far_away);
            set_axis(delta, axis, far_away);
            continue;
        }
        const float32 edge = static_cast<float32>(*cells[axis] + (*steps[axis] > 0 ? 1 : 0));
        set_axis(next, axis, (edge - axis_of(o, axis)) * axis_of(inv, axis));
        set_axis(delta, axis, std::abs(axis_of(inv, axis)));
    }

    const int32 limit = size.x + size.y + size.z + 3;
    for (int32 walked = 0; walked < limit; ++walked) {
        if (solid_at(words, model.volume, size, cell)) {
            return t;
        }

        const int32 axis =
            next.x <= next.y ? (next.x <= next.z ? 0 : 2) : (next.y <= next.z ? 1 : 2);
        t = axis_of(next, axis);
        if (t > reach) {
            return std::nullopt;
        }
        *cells[axis] += *steps[axis];
        if (*cells[axis] < 0 || *cells[axis] >= axis_of(size, axis)) {
            return std::nullopt;
        }
        set_axis(next, axis, t + axis_of(delta, axis));
    }
    return std::nullopt;
}

auto trace_model_scene(
    const model_ray_scene& scene,
    std::span<const uint32> words,
    vec3f origin,
    vec3f direction,
    float32 reach
) -> std::optional<float32> {
    if (scene.nodes.empty()) {
        return std::nullopt;
    }

    const vec3f inv = safe_inverse(direction);
    float32 best    = reach;
    bool found      = false;

    uint32 at = 0;
    while (at != model_ray_skip_end) {
        const gpu_model_node& node = scene.nodes[at];
        const uint32 models        = model_ray_node_models(node);
        if (!box_entry(node.low, node.high, origin, inv, best)) {
            at = model_ray_node_skip(node);
            continue;
        }
        if (models == 0) {
            at = node.first;
            continue;
        }
        at = model_ray_node_skip(node);
        for (uint32 i = node.first; i < node.first + models; ++i) {
            if (const auto hit =
                    trace_model_volume(words, scene.models[i], origin, direction, best);
                hit && *hit < best) {
                best  = *hit;
                found = true;
            }
        }
    }
    return found ? std::optional{best} : std::nullopt;
}

model_ray_set::model_ray_set(
    vulkan_context& context, deletion_queue& deletion, vk::DescriptorPool descriptor_pool
)
    : context_{&context}, deletion_{&deletion}, descriptor_pool_{descriptor_pool} {
    const vk::Device device = context_->get_device();

    std::array<vk::DescriptorSetLayoutBinding, bindings> layout_bindings{};
    for (uint32 binding = 0; binding < bindings; ++binding) {
        layout_bindings[binding] = {
            .binding         = binding,
            .descriptorType  = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags      = vk::ShaderStageFlagBits::eCompute,
        };
    }
    layout_ = vk_must(
        device.createDescriptorSetLayout({
            .bindingCount = bindings,
            .pBindings    = layout_bindings.data(),
        }),
        "create model ray layout"
    );

    const std::array<vk::DescriptorSetLayout, frames_in_flight> layouts = [&] {
        std::array<vk::DescriptorSetLayout, frames_in_flight> filled{};
        filled.fill(layout_);
        return filled;
    }();
    const std::vector<vk::DescriptorSet> allocated = vk_must(
        device.allocateDescriptorSets({
            .descriptorPool     = descriptor_pool_,
            .descriptorSetCount = frames_in_flight,
            .pSetLayouts        = layouts.data(),
        }),
        "allocate model ray sets"
    );
    std::ranges::copy(allocated, sets_.begin());

    for (uint32 frame = 0; frame < frames_in_flight; ++frame) {
        reserve_lights_(frame, first_capacity, first_capacity);
        reserve_(frame, first_capacity * 2, first_capacity);
        const vec4<uint32> empty{};
        buffers_[frame].nodes->copy_from(&empty, sizeof(empty));
    }
}

model_ray_set::~model_ray_set() {
    const vk::Device device = context_->get_device();
    std::ignore             = device.freeDescriptorSets(descriptor_pool_, sets_);
    device.destroyDescriptorSetLayout(layout_);
}

auto model_ray_set::reserve_(
    uint32 frame, uint32 nodes, uint32 models
) -> void {
    frame_buffers& held = buffers_[frame];
    if (held.nodes != nullptr && nodes <= held.node_capacity && models <= held.model_capacity) {
        return;
    }

    held.node_capacity  = std::max(held.node_capacity, first_capacity * 2);
    held.model_capacity = std::max(held.model_capacity, first_capacity);
    while (held.node_capacity < nodes) {
        held.node_capacity *= 2;
    }
    while (held.model_capacity < models) {
        held.model_capacity *= 2;
    }

    auto fresh_nodes = std::make_unique<storage_buffer>(
        *context_, header_bytes + (held.node_capacity * sizeof(gpu_model_node))
    );
    auto fresh_models =
        std::make_unique<storage_buffer>(*context_, held.model_capacity * sizeof(gpu_model_ray));
    if (held.nodes != nullptr) {
        deletion_->retire(std::exchange(held.nodes, std::move(fresh_nodes)));
        deletion_->retire(std::exchange(held.models, std::move(fresh_models)));
    } else {
        held.nodes  = std::move(fresh_nodes);
        held.models = std::move(fresh_models);
    }
    write_set_(frame);
}

auto model_ray_set::reserve_lights_(
    uint32 frame, uint32 spans, uint32 boxes
) -> void {
    frame_buffers& held = buffers_[frame];
    if (held.spans != nullptr && spans <= held.span_capacity && boxes <= held.box_capacity) {
        return;
    }

    held.span_capacity = std::max(held.span_capacity, first_capacity);
    held.box_capacity  = std::max(held.box_capacity, first_capacity);
    while (held.span_capacity < spans) {
        held.span_capacity *= 2;
    }
    while (held.box_capacity < boxes) {
        held.box_capacity *= 2;
    }

    auto fresh_spans =
        std::make_unique<storage_buffer>(*context_, held.span_capacity * sizeof(vec2<uint32>));
    auto fresh_boxes =
        std::make_unique<storage_buffer>(*context_, held.box_capacity * sizeof(gpu_model_node));
    if (held.spans != nullptr) {
        deletion_->retire(std::exchange(held.spans, std::move(fresh_spans)));
        deletion_->retire(std::exchange(held.boxes, std::move(fresh_boxes)));
    } else {
        held.spans = std::move(fresh_spans);
        held.boxes = std::move(fresh_boxes);
    }
    write_set_(frame);
}

auto model_ray_set::write_set_(
    uint32 frame
) -> void {
    const frame_buffers& held = buffers_[frame];
    if (held.nodes == nullptr || held.spans == nullptr) {
        return;
    }
    const std::array infos{
        vk::DescriptorBufferInfo{
            .buffer = held.nodes->get_buffer(), .offset = 0, .range = vk::WholeSize
        },
        vk::DescriptorBufferInfo{
            .buffer = held.models->get_buffer(), .offset = 0, .range = vk::WholeSize
        },
        vk::DescriptorBufferInfo{
            .buffer = held.spans->get_buffer(), .offset = 0, .range = vk::WholeSize
        },
        vk::DescriptorBufferInfo{
            .buffer = held.boxes->get_buffer(), .offset = 0, .range = vk::WholeSize
        },
    };
    std::array<vk::WriteDescriptorSet, bindings> writes{};
    for (uint32 binding = 0; binding < bindings; ++binding) {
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

auto model_ray_set::update(
    std::span<const model_volume_instance> sources,
    std::span<const vec3f> cells,
    vec4f grid,
    vec3f eye,
    uint32 frame
) -> void {
    entries_.clear();
    const vec3f low  = eye - vec3f{reach_voxels};
    const vec3f high = eye + vec3f{reach_voxels};
    for (const model_volume_instance& source : sources) {
        const auto entry = model_ray_entry_of(source, grid);
        if (!entry) {
            continue;
        }
        const bool apart = entry->high.x < low.x || entry->low.x > high.x ||
            entry->high.y < low.y || entry->low.y > high.y || entry->high.z < low.z ||
            entry->low.z > high.z;
        if (!apart) {
            entries_.push_back(*entry);
        }
    }

    for (const auto& cell : cells) {
        const auto entry = cell_ray_entry(cell, grid);
        if (entry.high.x >= low.x && entry.low.x <= high.x && entry.high.y >= low.y &&
            entry.low.y <= high.y && entry.high.z >= low.z && entry.low.z <= high.z) {
            entries_.push_back(entry);
        }
    }

    const uint32 depth = build_model_ray_scene(entries_, scene_);
    const auto nodes   = static_cast<uint32>(scene_.nodes.size());
    const auto models  = static_cast<uint32>(scene_.models.size());

    reserve_(frame, nodes, models);
    frame_buffers& held = buffers_[frame];
    const vec4<uint32> header{nodes, models, depth, 0};
    held.nodes->copy_from(&header, sizeof(header));
    if (nodes > 0) {
        held.nodes->copy_from(scene_.nodes.data(), nodes * sizeof(gpu_model_node), header_bytes);
        held.models->copy_from(scene_.models.data(), models * sizeof(gpu_model_ray));
    }

    stats_ = model_ray_stats{.models = models, .nodes = nodes, .depth = depth};
}

auto model_ray_set::update_lights(
    std::span<const model_ray_light> lights, uint32 frame
) -> void {
    build_model_ray_light_lists(scene_, lights, lists_);
    const auto spans = static_cast<uint32>(lists_.spans.size());
    const auto boxes = static_cast<uint32>(lists_.boxes.size());
    reserve_lights_(frame, spans, boxes);
    frame_buffers& held = buffers_[frame];
    if (spans > 0) {
        held.spans->copy_from(lists_.spans.data(), spans * sizeof(vec2<uint32>));
    }
    if (boxes > 0) {
        held.boxes->copy_from(lists_.boxes.data(), boxes * sizeof(gpu_model_node));
    }
}

}  // namespace vw::gfx
