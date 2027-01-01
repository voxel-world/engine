module;

#include <cstddef>

export module vw.gfx:render.surface_emitters;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import :render.point_light_set;

export namespace vw::gfx {

inline constexpr uint32 surface_emitter_capacity = 1024;
inline constexpr int32 surface_emitter_side      = 8;

enum class surface_emitter_kind : uint32 { solid = 0, carried = 1 };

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

struct surface_emitter_change {
    vec3f low{1.0F, 1.0F, 1.0F};
    vec3f high{-1.0F, -1.0F, -1.0F};

    [[nodiscard]] auto empty() const -> bool {
        return low.x > high.x;
    }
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

[[nodiscard]] auto surface_emitter_changes(
    std::span<const gpu_surface_emitter> before, std::span<const gpu_surface_emitter> now
) -> surface_emitter_change;

auto join_touching_emitters(std::span<gpu_surface_emitter* const> emitters) -> uint32;

auto merge_emitting_voxels(
    std::span<const ::vw::content::emitting_voxel> voxels,
    vec3i origin,
    std::vector<gpu_surface_emitter>& out
) -> void;

struct surface_emitter_request {
    const material_levels& emission;
    std::span<const point_light_record> carried;
    vec3f eye;
    float32 strength = 1.0F;
    bool everywhere  = false;
};

class surface_emitters final {
public:
    auto update(ecs::world& world, const surface_emitter_request& request) -> void;

    [[nodiscard]] auto get_records() const -> std::span<const gpu_surface_emitter> {
        return records_;
    }

    [[nodiscard]] auto get_dropped() const -> uint32 {
        return dropped_;
    }

    [[nodiscard]] auto get_scanned_chunks() const -> uint32 {
        return scanned_chunks_;
    }

    [[nodiscard]] auto get_change() const -> const surface_emitter_change& {
        return change_;
    }

    [[nodiscard]] auto get_lit_tiles() const -> const surface_lit_tiles& {
        return lit_;
    }

    [[nodiscard]] auto get_lit_turn() const -> uint64 {
        return lit_turn_;
    }

    [[nodiscard]] auto get_near_lights() const -> const surface_near_lights& {
        return near_;
    }

    [[nodiscard]] auto get_near_turn() const -> uint64 {
        return near_turn_;
    }

private:
    struct held_chunk {
        ::vw::content::model_id model;
        ::vw::content::model_revision revision = 0;
        uint64 seen                            = 0;
        std::vector<gpu_surface_emitter> emitters;
    };

    auto advance_revisions_(const ecs::world_grid& grid) -> void;
    auto collect_world_(const ecs::world_grid& grid, vec3f eye) -> void;
    auto trim_world_(std::size_t reserved, vec3f eye) -> void;
    auto collect_carried_(std::span<const point_light_record> carried) -> void;
    auto seal_(const ecs::world_grid& grid) -> void;
    auto list_areas_(vec3f eye, bool everywhere) -> void;

    std::unordered_map<vec3i, held_chunk> chunks_;
    std::unordered_map<vec3i, uint64> around_;
    std::vector<gpu_surface_emitter*> joined_;
    std::vector<::vw::content::emitting_voxel> found_;
    std::vector<gpu_surface_emitter> records_;
    std::vector<gpu_surface_emitter> before_;
    surface_emitter_change change_;
    surface_lit_tiles lit_;
    surface_near_lights near_;
    material_levels emission_{};
    uint64 edit_cursor_    = 0;
    uint32 scanned_chunks_ = 0;
    uint64 lit_turn_       = 0;
    uint64 near_turn_      = 0;
    uint64 turn_           = 0;
    uint32 dropped_        = 0;
};

}  // namespace vw::gfx
