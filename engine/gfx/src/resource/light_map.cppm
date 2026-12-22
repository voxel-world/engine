export module vw.gfx:resource.light_map;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import :frames_in_flight;
import :gpu_buffers;
import :resource.occupancy_layout;
import vulkan;

export namespace vw::gfx {

class vulkan_context;

struct light_map_stats {
    uint32 pages        = 0;
    uint32 page_limit   = 0;
    uint32 chunks       = 0;
    uint32 lit_chunks   = 0;
    uint32 uploaded     = 0;
    uint32 overflowed   = 0;
    uint64 uploaded_all = 0;
};

[[nodiscard]] auto air_level_around(
    vec3f voxels, const std::function<std::optional<uint8>(vec3i)>& level_in_air
) -> float32;
[[nodiscard]] auto sky_level_around(const ecs::world_grid* grid, vec3f voxels) -> float32;

class light_map {
public:
    using channel = ::vw::content::light_channel;

    static constexpr std::size_t channels = ::vw::content::light_channel_count;
    static constexpr int32 window_chunks  = 16;
    static constexpr int32 chunk_voxels   = 64;
    static constexpr int32 page           = ::vw::content::light_field::page;
    static constexpr int32 chunk_pages    = chunk_voxels / page;
    static constexpr int32 table_side     = window_chunks * chunk_pages;
    static constexpr int32 slot_count     = window_chunks * window_chunks * window_chunks;

    static constexpr uint32 atlas_pages_x = 64;
    static constexpr uint32 atlas_pages_y = 32;
    static constexpr uint32 atlas_pages_z = 31;
    static constexpr uint32 atlas_pages   = atlas_pages_x * atlas_pages_y * atlas_pages_z;

    static constexpr uint16 unknown_entry = 256;
    static constexpr uint16 first_page    = 512;

    static constexpr uint32 sampled_bindings      = 2 * channels;
    static constexpr uint32 checks_per_frame      = 512;
    static constexpr vk::DeviceSize staged_size   = vk::DeviceSize{1} << 20U;
    static constexpr vk::DeviceSize upload_budget = vk::DeviceSize{256} << 10U;
    static constexpr uint32 atlas_texel_bytes     = 1;

    static_assert(::vw::content::light_field::max_level < unknown_entry);
    static_assert(atlas_pages + first_page <= std::numeric_limits<uint16>::max());
    static_assert(window_chunks == occupancy_clipmap_layout::window_chunks(0).x);

    light_map(vulkan_context& context, vk::DescriptorPool descriptor_pool);
    ~light_map();

    light_map(const light_map&)                    = delete;
    auto operator=(const light_map&) -> light_map& = delete;
    light_map(light_map&&)                         = delete;
    auto operator=(light_map&&) -> light_map&      = delete;

    auto update(const ecs::world_grid* grid, vec3i centre_voxel, uint32 frame) -> void;
    auto record_uploads(vk::CommandBuffer cmd, uint32 frame) -> void;

    [[nodiscard]] auto get_layout() const -> vk::DescriptorSetLayout {
        return layout_;
    }
    [[nodiscard]] auto get_set() const -> vk::DescriptorSet {
        return set_;
    }
    [[nodiscard]] auto window_origin() const -> vec3i {
        return origin_;
    }
    [[nodiscard]] auto get_stats() const -> const light_map_stats& {
        return stats_;
    }

    [[nodiscard]] static auto slot_of(vec3i chunk) -> int32;
    [[nodiscard]] static auto chunk_at(int32 slot, vec3i origin) -> vec3i;
    [[nodiscard]] static auto open_level(channel lit) -> uint8;

private:
    enum class held_kind : uint8 { none, unknown, open, field };

    struct held_channel {
        uint64 revision = 0;
        std::vector<uint16> pages;
    };

    struct slot {
        vec3i chunk{std::numeric_limits<int32>::min()};
        held_kind kind = held_kind::none;
        std::array<held_channel, channels> lit;
    };

    struct pending_copy {
        vk::DeviceSize offset = 0;
        vec3i at{};
    };

    struct images {
        vk::Image table               = nullptr;
        vk::DeviceMemory table_memory = nullptr;
        vk::ImageView table_view      = nullptr;
        vk::Image atlas               = nullptr;
        vk::DeviceMemory atlas_memory = nullptr;
        vk::ImageView atlas_view      = nullptr;
        std::vector<pending_copy> table_copies;
        std::vector<pending_copy> atlas_copies;
        std::vector<uint16> free_pages;
    };

    auto create_images_() -> void;
    auto create_set_() -> void;
    auto refresh_(const ecs::world_grid* grid, int32 index) -> bool;
    auto upload_channel_(
        channel lit,
        held_kind kind,
        const ::vw::content::light_field* field,
        vec3i chunk,
        held_channel& held
    ) -> void;
    [[nodiscard]] auto stage_(std::size_t bytes) -> std::optional<vk::DeviceSize>;

    [[nodiscard]] auto images_(
        channel lit
    ) -> images& {
        return images_of_[static_cast<std::size_t>(lit)];
    }

    vulkan_context* context_;
    vk::DescriptorPool descriptor_pool_;

    std::array<images, channels> images_of_;

    vk::Sampler sampler_            = nullptr;
    vk::Sampler blend_sampler_      = nullptr;
    vk::DescriptorSetLayout layout_ = nullptr;
    vk::DescriptorSet set_          = nullptr;

    std::array<std::unique_ptr<buffer>, frames_in_flight> staging_;
    std::array<std::byte*, frames_in_flight> staged_{};
    std::byte* pending_target_  = nullptr;
    vk::DeviceSize staged_used_ = 0;
    std::vector<std::byte> scratch_;

    std::vector<slot> slots_;
    vec3i origin_{};
    int32 cursor_   = 0;
    bool primed_    = false;
    bool cleared_   = false;
    bool displaced_ = false;
    light_map_stats stats_;
};

}  // namespace vw::gfx
