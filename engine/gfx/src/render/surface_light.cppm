module;

#include <cstddef>

export module vw.gfx:render.surface_light;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import :frames_in_flight;
import :gpu_buffers;
import :resource;
import :render.vulkan_context;
import :render.gbuffer;
import :render.point_light_set;
import vulkan;

export namespace vw::gfx {

inline constexpr uint32 surface_cell_slots       = 1U << 19U;
inline constexpr uint32 surface_cell_bytes       = 100;
inline constexpr uint32 surface_emitter_capacity = 1024;
inline constexpr int32 surface_emitter_side      = 8;

enum class surface_emitter_kind : uint32 { solid = 0, carried = 1, placed = 2 };

struct gpu_surface_emitter {
    alignas(16) vec3f position;
    float32 range = 0.0F;
    alignas(16) vec3f half_size;
    float32 power             = 1.0F;
    surface_emitter_kind kind = surface_emitter_kind::solid;
    uint32 light              = 0;
    uint32 seal               = 0;
    uint32 body               = 0;

    auto operator==(const gpu_surface_emitter&) const -> bool = default;
};

static_assert(offsetof(gpu_surface_emitter, range) == 12);
static_assert(offsetof(gpu_surface_emitter, half_size) == 16);
static_assert(offsetof(gpu_surface_emitter, power) == 28);
static_assert(offsetof(gpu_surface_emitter, kind) == 32);
static_assert(offsetof(gpu_surface_emitter, light) == 36);
static_assert(offsetof(gpu_surface_emitter, seal) == 40);
static_assert(offsetof(gpu_surface_emitter, body) == 44);
static_assert(sizeof(gpu_surface_emitter) == 48);

struct surface_light_push {
    alignas(16) vec4<uint32> extent;
    alignas(16) vec4f tune;
    alignas(16) vec4<uint32> rays;
    alignas(16) vec4f changed_low;
    alignas(16) vec4f changed_high;
};

static_assert(sizeof(surface_light_push) == 80);

struct surface_light_change {
    vec3f low{1.0F, 1.0F, 1.0F};
    vec3f high{-1.0F, -1.0F, -1.0F};

    [[nodiscard]] auto empty() const -> bool {
        return low.x > high.x;
    }
};

struct surface_light_settings {
    float32 bounce       = 0.0F;
    float32 bounce_reach = 32.0F;
    float32 memory       = 12.0F;
    float32 strength     = 1.0F;
    float32 softness     = 0.0F;
    float32 fill         = 0.35F;
    float32 world_fill   = 0.35F;
    float32 field_shadow = 0.3F;
    float32 exact_reach  = 150.0F;
};

struct surface_light_stats {
    uint32 cells    = 0;
    uint32 rays     = 0;
    uint32 refused  = 0;
    uint32 emitters = 0;
    uint32 dropped  = 0;
};

[[nodiscard]] auto surface_emitter_seal(const gpu_surface_emitter& emitter, uint64 around)
    -> uint32;

[[nodiscard]] auto surface_emitter_power(vec3i size) -> float32;

class surface_lit_tiles final {
public:
    static constexpr int32 side = 8;
    static constexpr vec3i across{96, 64, 96};
    static constexpr float32 margin = 2.0F;

    struct header {
        vec4<int32> low;
        vec4<int32> across;
    };

    surface_lit_tiles();

    auto build(std::span<const gpu_surface_emitter> emitters, vec3f eye, bool everywhere) -> void;
    [[nodiscard]] auto holds(vec3f eye, bool everywhere) const -> bool;
    [[nodiscard]] auto lit(vec3f voxel) const -> bool;

    [[nodiscard]] auto get_header() const -> header;
    [[nodiscard]] auto get_words() const -> std::span<const uint32> {
        return words_;
    }

private:
    [[nodiscard]] static auto tile_of_(vec3f voxel) -> vec3i;

    vec3i low_;
    bool everywhere_ = false;
    std::vector<uint32> words_;
};

static_assert(sizeof(surface_lit_tiles::header) == 32);

class surface_near_lights final {
public:
    static constexpr int32 side = 16;
    static constexpr vec3i across{48, 32, 48};
    static constexpr float32 margin       = 1.0F;
    static constexpr uint32 most          = 1U << 17U;
    static constexpr std::size_t starts   = std::size_t{48} * 32 * 48 + 1;
    static constexpr std::size_t capacity = starts + most;

    struct header {
        vec4<int32> low;
        vec4<int32> across;
    };

    surface_near_lights();

    auto build(std::span<const gpu_surface_emitter> emitters, vec3f eye) -> void;
    [[nodiscard]] auto holds(vec3f eye) const -> bool;
    [[nodiscard]] auto near(vec3f voxel) const -> std::optional<std::span<const uint32>>;

    [[nodiscard]] auto get_header() const -> header;
    [[nodiscard]] auto get_words() const -> std::span<const uint32> {
        return words_;
    }

private:
    vec3i low_;
    bool fits_ = false;
    std::vector<uint32> words_;
};

static_assert(sizeof(surface_near_lights::header) == 32);

[[nodiscard]] auto surface_light_changes(
    std::span<const gpu_surface_emitter> before, std::span<const gpu_surface_emitter> now
) -> surface_light_change;

auto join_touching_emitters(std::span<gpu_surface_emitter* const> emitters) -> uint32;

auto merge_emitting_voxels(
    std::span<const ::vw::content::emitting_voxel> voxels,
    vec3i origin,
    std::vector<gpu_surface_emitter>& out
) -> void;

struct surface_light_layouts {
    vk::DescriptorSetLayout uniform;
    vk::DescriptorSetLayout occupancy;
    vk::DescriptorSetLayout models;
};

struct surface_light_sets {
    vk::DescriptorSet uniform;
    vk::DescriptorSet occupancy;
    vk::DescriptorSet models;
};

class surface_light final {
public:
    static constexpr vk::Format light_format = vk::Format::eR16G16Sfloat;
    static constexpr uint32 sampled_bindings = 2;

    surface_light(
        vulkan_context& context,
        vk::DescriptorPool descriptor_pool,
        const surface_light_layouts& layouts,
        vk::Extent2D extent
    );
    ~surface_light();

    surface_light(const surface_light&)                    = delete;
    auto operator=(const surface_light&) -> surface_light& = delete;
    surface_light(surface_light&&)                         = delete;
    auto operator=(surface_light&&) -> surface_light&      = delete;

    auto resize(vk::Extent2D extent) -> void;
    auto bind_inputs(vk::ImageView depth, vk::ImageView normal) -> void;
    auto gather(
        ecs::world& world,
        const material_levels& emission,
        std::span<const gpu_point_light> carried,
        vec3f eye_voxels,
        uint32 frame_slot
    ) -> void;
    auto record(
        vk::CommandBuffer cmd,
        const surface_light_sets& sets,
        vec2<uint32> extent,
        uint32 frame_slot,
        bool denoised,
        uint32 ray_frame
    ) -> void;

    [[nodiscard]] auto light() const -> const render_target& {
        return light_;
    }

    [[nodiscard]] auto get_settings() -> surface_light_settings& {
        return settings_;
    }

    [[nodiscard]] auto get_stats() const -> const surface_light_stats& {
        return stats_;
    }

private:
    struct held_chunk {
        uint64 revision = 0;
        uint64 seen     = 0;
        std::vector<gpu_surface_emitter> emitters;
    };

    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_;
    render_target light_{};
    std::array<std::unique_ptr<shader>, 4> shaders_;
    std::array<vk::Pipeline, 4> pipelines_{};
    vk::Sampler sampler_                = nullptr;
    vk::DescriptorSetLayout set_layout_ = nullptr;
    vk::PipelineLayout layout_          = nullptr;
    std::array<vk::DescriptorSet, frames_in_flight> sets_{};
    std::unique_ptr<device_storage_buffer> cells_;
    std::unique_ptr<device_storage_buffer> counters_;
    std::unique_ptr<device_storage_buffer> work_;
    std::array<std::unique_ptr<buffer>, frames_in_flight> emitters_;
    std::array<std::unique_ptr<buffer>, frames_in_flight> tiles_;
    std::array<std::unique_ptr<buffer>, frames_in_flight> near_buffers_;
    std::array<std::unique_ptr<buffer>, frames_in_flight> readback_;
    std::array<bool, frames_in_flight> written_{};

    std::unordered_map<vec3i, held_chunk> chunks_;
    std::unordered_map<vec3i, uint64> around_;
    std::vector<gpu_surface_emitter*> joined_;
    std::vector<::vw::content::emitting_voxel> found_;
    std::vector<ecs::light_seed> seeds_;
    std::vector<gpu_surface_emitter> gathered_;
    std::vector<gpu_surface_emitter> before_;
    surface_light_change changed_;
    surface_lit_tiles lit_;
    uint64 lit_turn_ = 0;
    std::array<uint64, frames_in_flight> lit_sent_{};
    surface_near_lights near_;
    uint64 near_turn_ = 0;
    std::array<uint64, frames_in_flight> near_sent_{};
    uint64 turn_  = 0;
    uint32 frame_ = 0;
    bool cleared_ = false;
    uint32 count_ = 0;
    surface_light_settings settings_;
    surface_light_stats stats_;
};

}  // namespace vw::gfx
