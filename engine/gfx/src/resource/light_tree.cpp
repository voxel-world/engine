module vw.gfx;

import std;
import vw.core;

namespace vw::gfx {
namespace {

constexpr int32 chunk_side = emitter_chunk_side;

auto to_float(
    vec3i value
) -> vec3f {
    return {
        static_cast<float32>(value.x), static_cast<float32>(value.y), static_cast<float32>(value.z)
    };
}

auto floor_chunk(
    vec3f point
) -> vec3i {
    const auto side = static_cast<float32>(chunk_side);
    return {
        static_cast<int32>(std::floor(point.x / side)),
        static_cast<int32>(std::floor(point.y / side)),
        static_cast<int32>(std::floor(point.z / side)),
    };
}

auto pcg(
    uint32 value
) -> uint32 {
    const uint32 state = (value * 747796405U) + 2891336453U;
    const uint32 word  = ((state >> ((state >> 28U) + 4U)) ^ state) * 277803737U;
    return (word >> 22U) ^ word;
}

auto node_of(
    const emitter_cluster& cluster, vec3i chunk, float32 falloff
) -> gpu_emitter_node {
    const vec3f base = to_float(chunk * chunk_side);
    return {
        .low   = base + to_float(cluster.low),
        .first = 0,
        .high  = base + to_float(cluster.high),
        .count = 0,
        .power = cluster.power,
        .reach = static_cast<float32>(cluster.brightest) / falloff,
        .faces = cluster.faces,
    };
}

auto chunk_distance(
    vec3i a, vec3i b
) -> int32 {
    const vec3i apart = a - b;
    return std::max({std::abs(apart.x), std::abs(apart.y), std::abs(apart.z)});
}

}  // namespace

auto emitter_tree_node_count(
    const emitter_tree& tree
) -> uint32 {
    uint32 total = 0;
    for (uint32 level = 0; level < emitter_level_count; ++level) {
        total += tree.count(level);
    }
    return total;
}

auto flatten_emitter_tree(
    const emitter_tree& tree,
    vec3i chunk,
    float32 falloff,
    uint32 node_base,
    uint32 face_base,
    emitter_tree_layout& out
) -> void {
    out.nodes.clear();
    out.faces.clear();
    if (tree.empty()) {
        return;
    }

    struct pending {
        uint32 level = 0;
        vec3i cell{};
        uint32 node = 0;
    };

    constexpr uint32 top = emitter_level_count - 1;
    std::deque<pending> queue;
    out.nodes.push_back(node_of(tree.level(top)[0], chunk, falloff));
    queue.push_back({.level = top, .cell = {}, .node = 0});

    while (!queue.empty()) {
        const pending at = queue.front();
        queue.pop_front();

        if (at.level == 0) {
            const std::span<const uint32> faces = tree.faces(emitter_page_index(at.cell));
            gpu_emitter_node& leaf              = out.nodes[at.node];
            leaf.first                          = face_base + static_cast<uint32>(out.faces.size());
            leaf.count = static_cast<uint32>(faces.size()) | emitter_node_leaf;
            out.faces.insert(out.faces.end(), faces.begin(), faces.end());
            continue;
        }

        const uint32 below                          = at.level - 1;
        const int32 side                            = emitter_level_cells(below);
        const std::span<const emitter_cluster> next = tree.level(below);
        const auto first                            = static_cast<uint32>(out.nodes.size());
        for (int32 child = 0; child < 8; ++child) {
            const vec3i cell = (at.cell * 2) + vec3i{child & 1, (child >> 1) & 1, child >> 2};
            const emitter_cluster& cluster =
                next[static_cast<std::size_t>(cell.x + (side * (cell.y + (side * cell.z))))];
            if (cluster.empty()) {
                continue;
            }
            queue.push_back(
                {.level = below, .cell = cell, .node = static_cast<uint32>(out.nodes.size())}
            );
            out.nodes.push_back(node_of(cluster, chunk, falloff));
        }
        gpu_emitter_node& parent = out.nodes[at.node];
        parent.first             = node_base + first;
        parent.count             = static_cast<uint32>(out.nodes.size()) - first;
    }
}

auto light_tree_cell(
    vec3i chunk
) -> uint32 {
    constexpr int32 side = light_tree_table_side;
    const auto wrap      = [](int32 value) { return ((value % side) + side) % side; };
    return static_cast<uint32>(wrap(chunk.x) + (side * (wrap(chunk.y) + (side * wrap(chunk.z)))));
}

auto light_random::next() -> float32 {
    state       = (state * 747796405U) + 2891336453U;
    uint32 word = ((state >> ((state >> 28U) + 4U)) ^ state) * 277803737U;
    word        = (word >> 22U) ^ word;
    return static_cast<float32>(word >> 8U) * (1.0F / 16777216.0F);
}

auto light_random_seed(
    uint32 a, uint32 b, uint32 c
) -> uint32 {
    return pcg(a ^ pcg(b ^ pcg(c)));
}

auto light_receiver_at(
    vec3f point, vec3f normal
) -> light_receiver {
    return {.low = point, .high = point, .normal = normal, .oriented = true};
}

auto light_receiver_over(
    vec3f low, vec3f high
) -> light_receiver {
    return {.low = low, .high = high, .normal = {}, .oriented = false};
}

namespace {

auto distance_to_box(
    vec3f point, vec3f low, vec3f high
) -> float32 {
    float32 squared = 0.0F;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float32 outside = std::max({low[axis] - point[axis], 0.0F, point[axis] - high[axis]});
        squared += outside * outside;
    }
    return squared;
}

auto receiver_home(
    const light_receiver& receiver
) -> vec3i {
    return floor_chunk((receiver.low + receiver.high) * 0.5F);
}

}  // namespace

auto emitter_face_light(
    const emitter_face& face, vec3i chunk, const light_receiver& receiver, float32 falloff
) -> float32 {
    const float32 reach = static_cast<float32>(face.level) / falloff;
    const vec3f facing  = to_float(spatial::cube::normal_offset(face.facing));
    const vec3f centre =
        to_float((chunk * chunk_side) + face.cell) + vec3f{0.5F, 0.5F, 0.5F} + (facing * 0.5F);
    const float32 strength = static_cast<float32>(face.level) / full_emission;

    if (receiver.oriented) {
        const vec3f apart      = receiver.low - centre;
        const float32 squared  = math::dot(apart, apart);
        const float32 distance = std::sqrt(squared);
        if (distance >= reach || distance <= 0.0F) {
            return 0.0F;
        }

        const float32 leaving  = math::dot(apart, facing) / distance;
        const float32 arriving = -math::dot(apart, receiver.normal) / distance;
        if (leaving <= 0.0F || arriving <= 0.0F) {
            return 0.0F;
        }

        const float32 fraction = distance / reach;
        const float32 fade     = 1.0F - (fraction * fraction);
        return strength * leaving * arriving * fade * fade / std::max(squared, 1.0F);
    }

    const float32 nearest = std::sqrt(distance_to_box(centre, receiver.low, receiver.high));
    if (nearest >= reach) {
        return 0.0F;
    }
    float32 front = 0.0F;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        front += std::max(facing[axis] * receiver.low[axis], facing[axis] * receiver.high[axis]);
    }
    if (front - math::dot(facing, centre) <= 0.0F) {
        return 0.0F;
    }

    const vec3f apart      = ((receiver.low + receiver.high) * 0.5F) - centre;
    const float32 squared  = std::max(math::dot(apart, apart), 1.0F);
    const float32 leaving  = std::max(math::dot(apart, facing) / std::sqrt(squared), 0.25F);
    const float32 fraction = nearest / reach;
    const float32 fade     = 1.0F - (fraction * fraction);
    return strength * leaving * fade * fade / squared;
}

auto emitter_node_importance(
    const gpu_emitter_node& node, const light_receiver& receiver
) -> float32 {
    float32 nearest = 0.0F;
    float32 reached = -math::dot(receiver.normal, receiver.low);
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float32 outside = std::max(
            {node.low[axis] - receiver.high[axis], 0.0F, receiver.low[axis] - node.high[axis]}
        );
        nearest += outside * outside;
        reached += std::max(
            receiver.normal[axis] * node.low[axis], receiver.normal[axis] * node.high[axis]
        );
    }
    if (nearest >= node.reach * node.reach || (receiver.oriented && reached <= 0.0F)) {
        return 0.0F;
    }

    float32 facing = 0.0F;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (receiver.high[axis] > node.low[axis]) {
            facing += node.power[axis * 2];
        }
        if (receiver.low[axis] < node.high[axis]) {
            facing += node.power[(axis * 2) + 1];
        }
    }

    const vec3f middle = (node.low + node.high) * 0.5F;
    const vec3f span   = node.high - node.low;
    const vec3f apart  = ((receiver.low + receiver.high) * 0.5F) - middle;
    const float32 squared =
        std::max({math::dot(apart, apart), math::dot(span, span) * 0.25F, 1.0F});
    return facing / squared;
}

auto light_tree_root(
    const light_tree_view& view, vec3i chunk
) -> std::optional<uint32> {
    if (chunk_distance(chunk, view.eye_chunk) > view.radius) {
        return std::nullopt;
    }
    const uint32 entry = view.roots[light_tree_cell(chunk)];
    if (entry == 0) {
        return std::nullopt;
    }
    return entry - 1;
}

auto light_tree_root_weight(
    const light_tree_view& view, const light_receiver& receiver
) -> float32 {
    constexpr int32 span = light_tree_root_span;
    const vec3i home     = receiver_home(receiver);

    float32 total = 0.0F;
    for (int32 z = -span; z <= span; ++z) {
        for (int32 y = -span; y <= span; ++y) {
            for (int32 x = -span; x <= span; ++x) {
                const std::optional<uint32> root = light_tree_root(view, home + vec3i{x, y, z});
                if (root.has_value()) {
                    total += emitter_node_importance(view.nodes[*root], receiver);
                }
            }
        }
    }
    return total;
}

auto sample_light_tree(
    const light_tree_view& view,
    const light_receiver& receiver,
    float32 falloff,
    light_random& random
) -> std::optional<light_tree_sample> {
    constexpr int32 span = light_tree_root_span;
    const vec3i home     = receiver_home(receiver);

    const float32 total = light_tree_root_weight(view, receiver);
    if (total <= 0.0F) {
        return std::nullopt;
    }

    float32 threshold = random.next() * total;
    uint32 node_index = 0;
    float32 weight    = 0.0F;
    vec3i chunk       = home;
    for (int32 z = -span; z <= span; ++z) {
        for (int32 y = -span; y <= span; ++y) {
            for (int32 x = -span; x <= span; ++x) {
                const vec3i near                 = home + vec3i{x, y, z};
                const std::optional<uint32> root = light_tree_root(view, near);
                if (!root.has_value() || threshold < 0.0F) {
                    continue;
                }
                const float32 here = emitter_node_importance(view.nodes[*root], receiver);
                if (here <= 0.0F) {
                    continue;
                }
                node_index = *root;
                weight     = here;
                chunk      = near;
                threshold -= here;
            }
        }
    }

    float32 pdf = weight / total;
    while ((view.nodes[node_index].count & emitter_node_leaf) == 0) {
        const gpu_emitter_node& node = view.nodes[node_index];
        std::array<float32, 8> child{};
        float32 sum = 0.0F;
        for (uint32 index = 0; index < node.count; ++index) {
            child[index] = emitter_node_importance(view.nodes[node.first + index], receiver);
            sum += child[index];
        }
        if (sum <= 0.0F) {
            return std::nullopt;
        }

        uint32 chosen = node.count - 1;
        float32 left  = random.next() * sum;
        for (uint32 index = 0; index < node.count; ++index) {
            if (left < child[index]) {
                chosen = index;
                break;
            }
            left -= child[index];
        }
        pdf *= child[chosen] / sum;
        node_index = node.first + chosen;
    }

    const gpu_emitter_node& leaf = view.nodes[node_index];
    const uint32 count           = leaf.count & emitter_node_count_mask;
    float32 sum                  = 0.0F;
    float32 kept                 = 0.0F;
    uint32 face                  = 0;
    for (uint32 index = 0; index < count; ++index) {
        const uint32 packed = view.faces[leaf.first + index];
        const float32 light =
            emitter_face_light(unpack_emitter_face(packed), chunk, receiver, falloff);
        if (light <= 0.0F) {
            continue;
        }
        sum += light;
        if (random.next() * sum < light) {
            kept = light;
            face = leaf.first + index;
        }
    }
    if (sum <= 0.0F) {
        return std::nullopt;
    }

    return light_tree_sample{
        .face  = face,
        .chunk = chunk,
        .pdf   = pdf * (kept / sum),
        .light = kept,
    };
}

auto light_tree_exact(
    const light_tree_view& view, const light_receiver& receiver, float32 falloff
) -> float32 {
    constexpr int32 span = light_tree_root_span;
    const vec3i home     = receiver_home(receiver);

    float32 total = 0.0F;
    std::vector<uint32> stack;
    for (int32 z = -span; z <= span; ++z) {
        for (int32 y = -span; y <= span; ++y) {
            for (int32 x = -span; x <= span; ++x) {
                const vec3i chunk                = home + vec3i{x, y, z};
                const std::optional<uint32> root = light_tree_root(view, chunk);
                if (!root.has_value()) {
                    continue;
                }

                stack.assign(1, *root);
                while (!stack.empty()) {
                    const gpu_emitter_node& node = view.nodes[stack.back()];
                    stack.pop_back();
                    if (emitter_node_importance(node, receiver) <= 0.0F) {
                        continue;
                    }

                    const uint32 count = node.count & emitter_node_count_mask;
                    if ((node.count & emitter_node_leaf) == 0) {
                        for (uint32 index = 0; index < count; ++index) {
                            stack.push_back(node.first + index);
                        }
                        continue;
                    }
                    for (uint32 index = 0; index < count; ++index) {
                        total += emitter_face_light(
                            unpack_emitter_face(view.faces[node.first + index]),
                            chunk,
                            receiver,
                            falloff
                        );
                    }
                }
            }
        }
    }
    return total;
}

}  // namespace vw::gfx
