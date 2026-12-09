module;

#include <cstddef>

export module vw.gfx:render.light_candidates;

import std;

import vw.core;
import :frames_in_flight;
import :resource;
import :render.vulkan_context;
import vulkan;

export namespace vw::gfx {

inline constexpr int32 candidate_page_side  = 8;
inline constexpr int32 candidate_table_side = 64;
inline constexpr uint32 candidate_table_cells =
    candidate_table_side * candidate_table_side * candidate_table_side;
inline constexpr uint32 candidate_page_limit     = 16384;
inline constexpr uint32 candidates_per_page      = 16;
inline constexpr int32 direct_radius_chunks      = 3;
inline constexpr float32 direct_fade_voxels      = 32.0F;
inline constexpr uint32 candidate_claimed        = 0xFFFFFFFFU;
inline constexpr uint32 candidate_dynamic        = 1U << 31U;
inline constexpr int32 candidate_offset_zero     = 32768;
inline constexpr float32 candidate_receiver_lift = 0.01F;

static_assert(
    ((direct_radius_chunks * 2) + 1) * (emitter_chunk_side / candidate_page_side) <=
    candidate_table_side
);
static_assert(direct_radius_chunks + light_tree_root_span <= static_emitter_set::radius_chunks);

struct gpu_light_candidate {
    uint32 where = 0;
    uint32 what  = 0;
    float32 pdf  = 0.0F;

    auto operator==(const gpu_light_candidate&) const -> bool = default;
};

static_assert(offsetof(gpu_light_candidate, where) == 0);
static_assert(offsetof(gpu_light_candidate, what) == 4);
static_assert(offsetof(gpu_light_candidate, pdf) == 8);
static_assert(sizeof(gpu_light_candidate) == 12);

struct gpu_candidate_args {
    uint32 pages = 0;
    uint32 one_y = 1;
    uint32 one_z = 1;
    uint32 spare = 0;
};

static_assert(sizeof(gpu_candidate_args) == 16);

struct light_candidate_face {
    vec3i cell{};
    spatial::cube::face facing = spatial::cube::face::pos_x;
    uint8 level                = 0;

    auto operator==(const light_candidate_face&) const -> bool = default;
};

[[nodiscard]] auto pack_light_candidate(const light_candidate_face& face, vec3i anchor, float32 pdf)
    -> gpu_light_candidate;
[[nodiscard]] auto pack_light_candidate(uint32 light, float32 pdf) -> gpu_light_candidate;
[[nodiscard]] auto unpack_light_candidate(const gpu_light_candidate& candidate, vec3i anchor)
    -> std::variant<light_candidate_face, uint32>;

[[nodiscard]] auto light_candidate_point(vec3f voxel, vec3f normal) -> vec3f;
[[nodiscard]] auto light_candidate_page(vec3f point) -> vec3i;
[[nodiscard]] auto light_candidate_cell(vec3i page) -> uint32;
[[nodiscard]] auto light_candidate_in_reach(vec3i page, vec3i eye_chunk) -> bool;
[[nodiscard]] auto light_candidate_anchor(vec3i page) -> vec3i;
[[nodiscard]] auto direct_zone(vec3f from_eye) -> float32;

struct light_candidates_push {
    alignas(16) vec4<uint32> frame;
};

static_assert(sizeof(light_candidates_push) == 16);

struct light_candidates_layouts {
    vk::DescriptorSetLayout uniform;
    vk::DescriptorSetLayout vacant;
    vk::DescriptorSetLayout lights;
    vk::DescriptorSetLayout emitters;
};

struct light_candidates_sets {
    vk::DescriptorSet uniform;
    vk::DescriptorSet lights;
    vk::DescriptorSet emitters;
};

struct light_candidates_inputs {
    vk::ImageView depth;
    vk::ImageView normal;
};

struct light_candidate_stats {
    uint32 pages      = 0;
    uint32 overflowed = 0;
};

class light_candidates final {
public:
    static constexpr uint32 group_size     = 8;
    static constexpr uint32 sampled_inputs = 2;

    light_candidates(
        vulkan_context& context,
        vk::DescriptorPool descriptor_pool,
        const light_candidates_layouts& layouts
    );
    ~light_candidates();

    light_candidates(const light_candidates&)                    = delete;
    auto operator=(const light_candidates&) -> light_candidates& = delete;
    light_candidates(light_candidates&&)                         = delete;
    auto operator=(light_candidates&&) -> light_candidates&      = delete;

    auto bind_inputs(const light_candidates_inputs& inputs) -> void;
    auto record(
        vk::CommandBuffer cmd,
        const light_candidates_sets& sets,
        const light_candidates_push& push,
        uint32 frame
    ) -> void;

    [[nodiscard]] auto get_read_layout() const -> vk::DescriptorSetLayout {
        return read_layout_;
    }

    [[nodiscard]] auto get_read_set() const -> vk::DescriptorSet {
        return read_set_;
    }

    [[nodiscard]] auto get_stats() const -> const light_candidate_stats& {
        return stats_;
    }

private:
    auto create_layouts_() -> void;
    auto create_pipelines_(const light_candidates_layouts& layouts) -> void;
    auto write_buffers_() -> void;

    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_;
    vk::Sampler sampler_                 = nullptr;
    vk::DescriptorSetLayout layout_      = nullptr;
    vk::DescriptorSetLayout read_layout_ = nullptr;
    vk::DescriptorSet set_               = nullptr;
    vk::DescriptorSet read_set_          = nullptr;
    vk::PipelineLayout pipeline_layout_  = nullptr;
    vk::Pipeline mark_                   = nullptr;
    vk::Pipeline fill_                   = nullptr;
    std::unique_ptr<shader> mark_shader_;
    std::unique_ptr<shader> fill_shader_;

    std::unique_ptr<device_storage_buffer> table_;
    std::unique_ptr<device_storage_buffer> args_;
    std::unique_ptr<device_storage_buffer> pages_;
    std::unique_ptr<device_storage_buffer> candidates_;
    std::array<std::unique_ptr<buffer>, frames_in_flight> readback_;
    std::array<const gpu_candidate_args*, frames_in_flight> read_{};
    std::array<bool, frames_in_flight> recorded_{};

    light_candidate_stats stats_;
};

}  // namespace vw::gfx
