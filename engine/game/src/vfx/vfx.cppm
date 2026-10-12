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
    bool against = false;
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

struct vfx_tuning final {
    float32 death_push_speed = 45.0f;
    float32 hit_back_off     = 1.0f;
    float32 trail_seconds    = 0.08f;
    float32 feet_lift        = 1.5f;
    voxel bare_ground        = voxels::gray[10];
};

struct vfx_order final {
    vec3f position{0.0f, 0.0f, 0.0f};
    vec3f direction{0.0f, 1.0f, 0.0f};
    voxel look;
    vec3f against{0.0f, 1.0f, 0.0f};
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

    [[nodiscard]] auto tuning() -> vfx_tuning& {
        return tuning_;
    }

    [[nodiscard]] auto is_shattered(ecs::entity fighter) const -> bool;

private:
    [[nodiscard]] auto roll_(const vfx_range& range) -> float32;
    [[nodiscard]] auto unit_() -> float32;
    auto emit_(
        const vfx_burst& burst, ecs::particle_kind kind, const vec3f& position, const vec3f& direction,
        voxel look
    ) -> void;

    struct shattered_body final {
        ecs::entity fighter;
        std::vector<ecs::entity> hidden;
    };

    auto answer_blows_() -> void;
    auto trail_moves_() -> void;
    [[nodiscard]] auto ground_under_(const vec3f& feet) const -> voxel;
    auto shatter_body_(ecs::entity fighter, const vec3f& push) -> void;
    auto restore_revived_() -> void;

    ecs::world* world_;
    vfx_tuning tuning_;
    std::optional<uint32> death_;
    std::array<std::optional<uint32>, 3> hits_;
    std::optional<uint32> block_;
    std::optional<uint32> parry_;
    std::optional<uint32> guard_break_;
    std::optional<uint32> whirl_dust_;
    std::optional<uint32> charge_dust_;
    float32 trail_clock_ = 0.0f;
    std::vector<shattered_body> shattered_;
    std::vector<ecs::entity> walk_;
    vfx_catalog catalog_;
    std::vector<std::vector<ecs::particle_kind>> kinds_;
    std::mt19937 dice_{0x5EEDU};
};

}  // namespace vw::game
