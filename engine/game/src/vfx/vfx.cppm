export module vw.game:vfx;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;

// см. docs/ENGINE.md#визуальные-эффекты
export namespace vw::game {

enum class vfx_shape : uint8 {
    point,
    sphere,
    ring,
    model,
};

struct vfx_range final {
    float32 low  = 0.0f;
    float32 high = 0.0f;
};

struct vfx_burst final {
    ecs::particle_recipe particle;
    vfx_shape shape        = vfx_shape::point;
    uint32 count           = 1;
    uint32 step            = 2;
    float32 radius         = 0.0f;
    float32 spread_degrees = 180.0f;
    float32 swirl          = 0.0f;
    float32 stagger        = 0.0f;
    vfx_range speed;
    vfx_range lift;
    std::optional<voxel> look;
};

struct vfx_effect final {
    std::string id;
    std::vector<vfx_burst> bursts;
};

class vfx_catalog final {
public:
    [[nodiscard]] static auto parse(std::string_view text, const voxel_registry& voxels)
        -> std::expected<vfx_catalog, std::string>;
    [[nodiscard]] static auto load(const std::filesystem::path& file, const voxel_registry& voxels)
        -> std::expected<vfx_catalog, std::string>;

    [[nodiscard]] auto find(std::string_view id) const -> std::optional<uint32>;

    [[nodiscard]] auto effects() const -> std::span<const vfx_effect> {
        return effects_;
    }

private:
    std::vector<vfx_effect> effects_;
};

struct vfx_order final {
    vec3f position{0.0f, 0.0f, 0.0f};
    vec3f direction{0.0f, 1.0f, 0.0f};
    voxel look;
};

class vfx_system final {
public:
    static constexpr std::string_view system_name = "vfx";

    vfx_system(ecs::world& w, vfx_catalog effects);

    auto update(float32 delta_time) -> void;

    [[nodiscard]] auto find(std::string_view id) const -> std::optional<uint32> {
        return catalog_.find(id);
    }

    auto play(uint32 effect, const vfx_order& order) -> void;
    auto play(std::string_view id, const vfx_order& order) -> void;

    auto shatter(uint32 effect, const asset::model& voxels, const mat4f& placement, const vec3f& push) -> void;

    [[nodiscard]] auto catalog() const -> const vfx_catalog& {
        return catalog_;
    }

    auto reseed(uint32 seed) -> void {
        dice_.seed(seed);
    }

private:
    [[nodiscard]] auto roll_(const vfx_range& range) -> float32;
    [[nodiscard]] auto unit_() -> float32;
    auto emit_(
        const vfx_burst& burst, ecs::particle_kind kind, const vec3f& position, const vec3f& direction,
        voxel look
    ) -> void;

    ecs::world* world_;
    vfx_catalog catalog_;
    std::vector<std::vector<ecs::particle_kind>> kinds_;
    std::mt19937 dice_{0x5EEDU};
};

}  // namespace vw::game
