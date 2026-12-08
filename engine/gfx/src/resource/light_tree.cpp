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

auto emitter_face_light(
    const emitter_face& face, vec3i chunk, vec3f point, vec3f normal, float32 falloff
) -> float32 {
    const float32 reach = static_cast<float32>(face.level) / falloff;
    const vec3f facing  = to_float(spatial::cube::normal_offset(face.facing));
    const vec3f centre =
        to_float((chunk * chunk_side) + face.cell) + vec3f{0.5F, 0.5F, 0.5F} + (facing * 0.5F);

    const vec3f apart      = point - centre;
    const float32 squared  = math::dot(apart, apart);
    const float32 distance = std::sqrt(squared);
    if (distance >= reach || distance <= 0.0F) {
        return 0.0F;
    }

    const float32 leaving  = math::dot(apart, facing) / distance;
    const float32 arriving = -math::dot(apart, normal) / distance;
    if (leaving <= 0.0F || arriving <= 0.0F) {
        return 0.0F;
    }

    const float32 fraction = distance / reach;
    const float32 fade     = 1.0F - (fraction * fraction);
    return (static_cast<float32>(face.level) / full_emission) * leaving * arriving * fade * fade /
        std::max(squared, 1.0F);
}

auto emitter_node_importance(
    const gpu_emitter_node& node, vec3f point, vec3f normal
) -> float32 {
    float32 nearest = 0.0F;
    float32 reached = -math::dot(normal, point);
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float32 outside =
            std::max({node.low[axis] - point[axis], 0.0F, point[axis] - node.high[axis]});
        nearest += outside * outside;
        reached += std::max(normal[axis] * node.low[axis], normal[axis] * node.high[axis]);
    }
    if (nearest >= node.reach * node.reach || reached <= 0.0F) {
        return 0.0F;
    }

    float32 facing = 0.0F;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (point[axis] > node.low[axis]) {
            facing += node.power[axis * 2];
        }
        if (point[axis] < node.high[axis]) {
            facing += node.power[(axis * 2) + 1];
        }
    }

    const vec3f middle = (node.low + node.high) * 0.5F;
    const vec3f span   = node.high - node.low;
    const vec3f apart  = point - middle;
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

auto sample_light_tree(
    const light_tree_view& view, vec3f point, vec3f normal, float32 falloff, light_random& random
) -> std::optional<light_tree_sample> {
    constexpr int32 span = light_tree_root_span;
    const vec3i home     = floor_chunk(point);

    std::array<uint32, 27> roots{};
    std::array<vec3i, 27> chunks{};
    std::array<float32, 27> weights{};
    uint32 found  = 0;
    float32 total = 0.0F;
    for (int32 z = -span; z <= span; ++z) {
        for (int32 y = -span; y <= span; ++y) {
            for (int32 x = -span; x <= span; ++x) {
                const vec3i chunk                = home + vec3i{x, y, z};
                const std::optional<uint32> root = light_tree_root(view, chunk);
                if (!root.has_value()) {
                    continue;
                }
                const float32 weight = emitter_node_importance(view.nodes[*root], point, normal);
                if (weight <= 0.0F) {
                    continue;
                }
                roots[found]   = *root;
                chunks[found]  = chunk;
                weights[found] = weight;
                total += weight;
                ++found;
            }
        }
    }
    if (total <= 0.0F) {
        return std::nullopt;
    }

    uint32 pick       = found - 1;
    float32 threshold = random.next() * total;
    for (uint32 index = 0; index < found; ++index) {
        if (threshold < weights[index]) {
            pick = index;
            break;
        }
        threshold -= weights[index];
    }

    float32 pdf       = weights[pick] / total;
    const vec3i chunk = chunks[pick];
    uint32 node_index = roots[pick];
    while ((view.nodes[node_index].count & emitter_node_leaf) == 0) {
        const gpu_emitter_node& node = view.nodes[node_index];
        std::array<float32, 8> child{};
        float32 sum = 0.0F;
        for (uint32 index = 0; index < node.count; ++index) {
            child[index] = emitter_node_importance(view.nodes[node.first + index], point, normal);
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
        const float32 weight =
            emitter_face_light(unpack_emitter_face(packed), chunk, point, normal, falloff);
        if (weight <= 0.0F) {
            continue;
        }
        sum += weight;
        if (random.next() * sum < weight) {
            kept = weight;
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
    const light_tree_view& view, vec3f point, vec3f normal, float32 falloff
) -> float32 {
    constexpr int32 span = light_tree_root_span;
    const vec3i home     = floor_chunk(point);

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
                    if (emitter_node_importance(node, point, normal) <= 0.0F) {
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
                            point,
                            normal,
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
