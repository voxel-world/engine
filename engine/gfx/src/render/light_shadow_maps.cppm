export module vw.gfx:render.light_shadow_maps;

import std;

import vw.core;
import :frames_in_flight;
import :gpu_buffers;
import :resource;
import :render.vulkan_context;
import :render.model_ray_set;
import vulkan;

export namespace vw::gfx {

inline constexpr uint32 light_shadow_faces       = 6;
inline constexpr uint32 light_shadow_group       = 8;
inline constexpr uint32 light_shadow_open        = 0x7FFFFFFFU;
inline constexpr uint32 light_shadow_model       = 0x7FFFFFFEU;
inline constexpr uint32 light_shadow_inside      = 0x7FFFFFFDU;
inline constexpr int32 light_shadow_block_bias   = 256;
inline constexpr uint32 light_shadow_lights      = 256;
inline constexpr float32 light_shadow_reach      = 1.0F;

enum class light_shadow_mode : uint32 {
    rays,
    maps,
    check,
    sampled,
};

inline constexpr std::array<std::string_view, 4> light_shadow_mode_names{
    "rays", "maps", "check", "sampled"
};

struct light_shadow_settings {
    light_shadow_mode mode = light_shadow_mode::maps;
    float32 texel          = 0.25F;
    uint32 least_side      = 16;
    uint32 most_side       = 128;
    uint32 sampled_every   = 2;
};

struct gpu_shadow_texel {
    uint32 block     = light_shadow_open;
    float32 distance = 0.0F;
};

static_assert(sizeof(gpu_shadow_texel) == 8);

struct light_shadow_key {
    vec3f position{};
    float32 range     = 0.0F;
    uint32 skip_model = 0;

    auto operator==(const light_shadow_key&) const -> bool = default;
};

struct light_shadow_box {
    vec3f low{};
    vec3f high{};
};

struct light_shadow_plan {
    std::vector<uint32> slots;
    std::vector<vec2<uint32>> builds;
    uint32 capacity = 0;
};

[[nodiscard]] auto light_shadow_touched(const light_shadow_key& light, const light_shadow_box& box)
    -> bool;

auto light_shadow_moved_models(
    std::span<const model_ray_entry> before,
    std::span<const model_ray_entry> after,
    vec3f offset,
    std::vector<light_shadow_box>& out
) -> void;

class light_shadow_cache final {
public:
    auto plan(
        std::span<const light_shadow_key> lights,
        uint32 side,
        vec3i base,
        std::span<const light_shadow_box> dirty
    ) -> const light_shadow_plan&;
    auto forget() -> void;

private:
    std::vector<std::optional<light_shadow_key>> slots_;
    std::vector<bool> claimed_;
    uint32 side_ = 0;
    vec3i base_{};
    light_shadow_plan plan_;
};

struct light_shadow_push {
    alignas(16) vec4<uint32> shape;
};

static_assert(sizeof(light_shadow_push) == 16);

struct light_shadow_layouts {
    vk::DescriptorSetLayout uniform;
    vk::DescriptorSetLayout tiles;
    vk::DescriptorSetLayout occupancy;
    vk::DescriptorSetLayout models;
};

struct light_shadow_sets {
    vk::DescriptorSet uniform;
    vk::DescriptorSet tiles;
    vk::DescriptorSet occupancy;
    vk::DescriptorSet models;
};

[[nodiscard]] auto light_shadow_side(float32 range, const light_shadow_settings& settings)
    -> uint32;
[[nodiscard]] auto light_shadow_bytes(uint32 lights, uint32 side) -> vk::DeviceSize;
[[nodiscard]] auto light_shadow_block(vec3i low, uint32 level) -> uint32;
[[nodiscard]] auto light_shadow_index(uint32 light, uint32 side, uint32 face, vec2<uint32> at)
    -> uint32;

class light_shadow_maps final {
public:
    light_shadow_maps(
        vulkan_context& context,
        deletion_queue& deletion,
        vk::DescriptorPool descriptor_pool,
        const light_shadow_layouts& layouts
    );
    ~light_shadow_maps();

    light_shadow_maps(const light_shadow_maps&)                    = delete;
    auto operator=(const light_shadow_maps&) -> light_shadow_maps& = delete;
    light_shadow_maps(light_shadow_maps&&)                         = delete;
    auto operator=(light_shadow_maps&&) -> light_shadow_maps&      = delete;

    auto record(
        vk::CommandBuffer cmd,
        const light_shadow_sets& sets,
        const light_shadow_plan& plan,
        uint32 side,
        uint32 frame
    ) -> void;

    [[nodiscard]] auto grow(uint32 slots, uint32 side) -> bool;

    [[nodiscard]] auto get_layout() const -> vk::DescriptorSetLayout {
        return set_layout_;
    }

    [[nodiscard]] auto get_set(
        uint32 frame
    ) const -> vk::DescriptorSet {
        return sets_[frame];
    }

    [[nodiscard]] auto get_bytes() const -> vk::DeviceSize;

private:
    auto reserve_(vk::DeviceSize bytes) -> void;
    auto write_sets_() -> void;

    vulkan_context* context_;
    deletion_queue* deletion_;
    vk::DescriptorPool descriptor_pool_;

    shader shader_;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout layout_          = nullptr;
    vk::Pipeline pipeline_              = nullptr;
    std::array<vk::DescriptorSet, frames_in_flight> sets_{};
    std::unique_ptr<device_storage_buffer> texels_;
    vk::DeviceSize capacity_ = 0;
    std::array<std::unique_ptr<storage_buffer>, frames_in_flight> tables_;
};

}  // namespace vw::gfx
