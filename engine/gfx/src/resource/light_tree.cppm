module;

#include <cstddef>

export module vw.gfx:resource.light_tree;

import std;

import vw.core;
import :resource.emitter_tree;

export namespace vw::gfx {

inline constexpr int32 light_tree_table_side = 16;
inline constexpr uint32 light_tree_table_cells =
    light_tree_table_side * light_tree_table_side * light_tree_table_side;
inline constexpr uint32 light_tree_header_words = 4;
inline constexpr uint32 emitter_node_leaf       = 1U << 31U;
inline constexpr uint32 emitter_node_count_mask = emitter_node_leaf - 1U;
inline constexpr int32 light_tree_root_span     = 1;

struct gpu_emitter_node {
    alignas(16) vec3f low;
    uint32 first = 0;
    alignas(16) vec3f high;
    uint32 count = 0;
    std::array<float32, emitter_directions> power{};
    float32 reach = 0.0F;
    uint32 faces  = 0;

    auto operator==(const gpu_emitter_node&) const -> bool = default;
};

static_assert(offsetof(gpu_emitter_node, low) == 0);
static_assert(offsetof(gpu_emitter_node, first) == 12);
static_assert(offsetof(gpu_emitter_node, high) == 16);
static_assert(offsetof(gpu_emitter_node, count) == 28);
static_assert(offsetof(gpu_emitter_node, power) == 32);
static_assert(offsetof(gpu_emitter_node, reach) == 56);
static_assert(offsetof(gpu_emitter_node, faces) == 60);
static_assert(sizeof(gpu_emitter_node) == 64);

struct emitter_tree_layout {
    std::vector<gpu_emitter_node> nodes;
    std::vector<uint32> faces;
};

[[nodiscard]] auto emitter_tree_node_count(const emitter_tree& tree) -> uint32;

auto flatten_emitter_tree(
    const emitter_tree& tree,
    vec3i chunk,
    float32 falloff,
    uint32 node_base,
    uint32 face_base,
    emitter_tree_layout& out
) -> void;

[[nodiscard]] auto light_tree_cell(vec3i chunk) -> uint32;

struct light_random {
    uint32 state = 0;

    auto next() -> float32;
};

[[nodiscard]] auto light_random_seed(uint32 a, uint32 b, uint32 c) -> uint32;

struct light_tree_view {
    vec3i eye_chunk{};
    int32 radius = 0;
    std::span<const uint32> roots;
    std::span<const gpu_emitter_node> nodes;
    std::span<const uint32> faces;
};

struct light_tree_sample {
    uint32 face = 0;
    vec3i chunk{};
    float32 pdf   = 0.0F;
    float32 light = 0.0F;
};

struct light_receiver {
    vec3f low{};
    vec3f high{};
    vec3f normal{};
    bool oriented = true;
};

[[nodiscard]] auto light_receiver_at(vec3f point, vec3f normal) -> light_receiver;
[[nodiscard]] auto light_receiver_over(vec3f low, vec3f high) -> light_receiver;

[[nodiscard]] auto emitter_face_light(
    const emitter_face& face, vec3i chunk, const light_receiver& receiver, float32 falloff
) -> float32;

[[nodiscard]] auto emitter_node_importance(
    const gpu_emitter_node& node, const light_receiver& receiver
) -> float32;

[[nodiscard]] auto light_tree_root(const light_tree_view& view, vec3i chunk)
    -> std::optional<uint32>;

[[nodiscard]] auto light_tree_root_weight(
    const light_tree_view& view, const light_receiver& receiver
) -> float32;

[[nodiscard]] auto sample_light_tree(
    const light_tree_view& view,
    const light_receiver& receiver,
    float32 falloff,
    light_random& random
) -> std::optional<light_tree_sample>;

[[nodiscard]] auto light_tree_exact(
    const light_tree_view& view, const light_receiver& receiver, float32 falloff
) -> float32;

}  // namespace vw::gfx
