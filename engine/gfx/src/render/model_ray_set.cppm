module;

#include <cstddef>

export module vw.gfx:render.model_ray_set;

import std;

import vw.core;
import :frames_in_flight;
import :gpu_buffers;
import :resource.deletion_queue;
import :resource.model_occupancy;
import :resource.occupancy_layout;
import vulkan;

export namespace vw::gfx {

class vulkan_context;

struct gpu_model_ray {
    mat4f to_model;
    vec4<uint32> volume{};
};

static_assert(offsetof(gpu_model_ray, volume) == 64);
static_assert(sizeof(gpu_model_ray) == 80);

struct gpu_model_node {
    vec3f low{};
    uint32 first = 0;
    vec3f high{};
    uint32 count = 0;
};

static_assert(offsetof(gpu_model_node, first) == 12);
static_assert(offsetof(gpu_model_node, high) == 16);
static_assert(offsetof(gpu_model_node, count) == 28);
static_assert(sizeof(gpu_model_node) == 32);

struct model_ray_entry {
    gpu_model_ray ray;
    vec3f low{};
    vec3f high{};
};

struct model_ray_scene {
    std::vector<gpu_model_node> nodes;
    std::vector<gpu_model_ray> models;
    std::vector<gpu_model_node> boxes;
};

struct model_ray_light {
    vec3f centre{};
    float32 radius    = 0.0F;
    uint32 skip_model = 0;
};

struct model_ray_light_lists {
    std::vector<vec2<uint32>> spans;
    std::vector<gpu_model_node> boxes;
};

struct model_ray_stats {
    uint32 models = 0;
    uint32 nodes  = 0;
    uint32 depth  = 0;
};

inline constexpr uint32 model_ray_leaf_models   = 2;
inline constexpr float32 model_ray_light_margin = 1.0F;
inline constexpr uint32 model_ray_count_mask    = 0xFFU;
inline constexpr uint32 model_ray_skip_shift    = 8;
inline constexpr uint32 model_ray_skip_end      = 0xFFFFFFU;

[[nodiscard]] constexpr auto model_ray_node_models(
    const gpu_model_node& node
) -> uint32 {
    return node.count & model_ray_count_mask;
}

[[nodiscard]] constexpr auto model_ray_node_skip(
    const gpu_model_node& node
) -> uint32 {
    return node.count >> model_ray_skip_shift;
}

[[nodiscard]] auto pack_model_volume(vec3i size, uint32 word_offset) -> vec4<uint32>;
[[nodiscard]] auto model_volume_size(const vec4<uint32>& volume) -> vec3i;
inline constexpr uint32 model_ray_cell = 0xFFFFFFFFU;

class cell_ray_tree {
public:
    auto append(std::span<const vec3f> centers, vec4f grid, vec3f eye, model_ray_scene& scene)
        -> uint32;

private:
    struct key {
        uint32 code;
        uint32 slot;
    };
    struct branch {
        uint32 first;
        uint32 skip;
        bool leaf;
    };

    auto rebuild_(vec3f low, vec3f high) -> void;
    auto split_(uint32 node, uint32 first, uint32 count, uint32 skip) -> uint32;

    std::vector<vec3f> lows_;
    std::vector<vec3f> reference_;
    std::vector<key> order_;
    std::vector<key> scratch_;
    std::vector<branch> branches_;
    uint32 depth_ = 0;
};

[[nodiscard]] auto model_ray_entry_of(const model_volume_instance& source, vec4f grid)
    -> std::optional<model_ray_entry>;
auto build_model_ray_scene(std::span<const model_ray_entry> entries, model_ray_scene& out)
    -> uint32;
auto build_model_ray_light_lists(
    const model_ray_scene& scene,
    std::span<const model_ray_light> lights,
    model_ray_light_lists& out
) -> void;
[[nodiscard]] auto trace_model_light_list(
    const model_ray_scene& scene,
    const model_ray_light_lists& lists,
    std::span<const uint32> words,
    uint32 light,
    vec3f origin,
    vec3f direction,
    float32 reach
) -> bool;
[[nodiscard]] auto trace_model_volume(
    std::span<const uint32> words,
    const gpu_model_ray& model,
    vec3f origin,
    vec3f direction,
    float32 reach
) -> std::optional<float32>;
[[nodiscard]] auto trace_model_scene(
    const model_ray_scene& scene,
    std::span<const uint32> words,
    vec3f origin,
    vec3f direction,
    float32 reach
) -> std::optional<float32>;

class model_ray_set {
public:
    static constexpr uint32 bindings       = 4;
    static constexpr uint32 first_capacity = 64;
    static constexpr float32 reach_voxels =
        static_cast<float32>(
            occupancy_clipmap_layout::window_chunks(0).x * occupancy_clipmap_layout::chunk_voxels
        ) *
        0.5F;

    model_ray_set(
        vulkan_context& context, deletion_queue& deletion, vk::DescriptorPool descriptor_pool
    );
    ~model_ray_set();

    model_ray_set(const model_ray_set&)                    = delete;
    auto operator=(const model_ray_set&) -> model_ray_set& = delete;
    model_ray_set(model_ray_set&&)                         = delete;
    auto operator=(model_ray_set&&) -> model_ray_set&      = delete;

    auto update(
        std::span<const model_volume_instance> sources,
        std::span<const vec3f> cells,
        vec4f grid,
        vec3f eye,
        uint32 frame
    ) -> void;
    auto update_lights(std::span<const model_ray_light> lights, uint32 frame) -> void;

    [[nodiscard]] auto get_layout() const -> vk::DescriptorSetLayout {
        return layout_;
    }
    [[nodiscard]] auto get_set(
        uint32 frame
    ) const -> vk::DescriptorSet {
        return sets_[frame];
    }
    [[nodiscard]] auto get_stats() const -> const model_ray_stats& {
        return stats_;
    }

private:
    struct frame_buffers {
        std::unique_ptr<buffer> nodes;
        std::unique_ptr<buffer> models;
        std::unique_ptr<buffer> spans;
        std::unique_ptr<buffer> boxes;
        uint32 node_capacity  = 0;
        uint32 model_capacity = 0;
        uint32 span_capacity  = 0;
        uint32 box_capacity   = 0;
    };

    auto reserve_(uint32 frame, uint32 nodes, uint32 models) -> void;
    auto reserve_lights_(uint32 frame, uint32 spans, uint32 boxes) -> void;
    auto write_set_(uint32 frame) -> void;

    vulkan_context* context_;
    deletion_queue* deletion_;
    vk::DescriptorPool descriptor_pool_;
    vk::DescriptorSetLayout layout_ = nullptr;
    std::array<vk::DescriptorSet, frames_in_flight> sets_{};
    std::array<frame_buffers, frames_in_flight> buffers_;

    std::vector<model_ray_entry> entries_;
    model_ray_scene scene_;
    cell_ray_tree cells_;
    model_ray_light_lists lists_;
    model_ray_stats stats_;
};

}  // namespace vw::gfx
