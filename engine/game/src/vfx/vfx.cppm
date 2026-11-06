export module vw.game:vfx;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import :effects;
import :items;

// см. docs/architecture/game-combat.md#игра-и-бой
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
    float32 whirl_dust_seconds = 0.08f;
    float32 charge_dust_spacing = 7.0f;
    float32 feet_lift           = 1.5f;
    float32 stun_trail_spacing  = 6.0f;
    float32 aura_seconds        = 0.04f;
    float32 loot_glow_seconds   = 0.14f;
    voxel bare_ground           = voxels::gray[10];
};

// см. docs/architecture/game-combat.md#игра-и-бой
struct vfx_pulse final {
    static constexpr uint32 most_owed = 16;

    float32 since_last = 0.0f;

    template <typename Visit>
    auto advance(float32 delta_time, float32 every, Visit&& visit) -> void {
        if (every <= 0.0f) {
            return;
        }
        since_last += delta_time;
        const auto owed = static_cast<uint32>(since_last / every);
        since_last -= static_cast<float32>(owed) * every;
        const uint32 played = std::min(owed, most_owed);
        for (uint32 index = 0; index < played; ++index) {
            visit(since_last + (static_cast<float32>(played - 1 - index) * every));
        }
    }
};

struct vfx_trail final {
    static constexpr uint32 most_owed = 64;

    vec3f last{0.0f, 0.0f, 0.0f};
    float32 carried = 0.0f;

    template <typename Visit>
    auto advance(const vec3f& now, float32 spacing, float32 delta_time, Visit&& visit) -> void {
        const vec3f moved  = now - last;
        const float32 walk = math::length(moved);
        if (spacing <= 0.0f || walk <= math::epsilon) {
            last = now;
            return;
        }
        float32 next   = spacing - carried;
        uint32 visited = 0;
        while (next <= walk && visited < most_owed) {
            const float32 share = next / walk;
            visit(last + (moved * share), (1.0f - share) * delta_time);
            next += spacing;
            ++visited;
        }
        carried = std::fmod(carried + walk, spacing);
        last    = now;
    }
};

// см. docs/architecture/game-combat.md#игра-и-бой
struct gore_component final {
    voxel innards = voxels::red[5];
};

struct vfx_order final {
    vec3f position{0.0f, 0.0f, 0.0f};
    vec3f direction{0.0f, 1.0f, 0.0f};
    voxel look;
    vec3f against{0.0f, 1.0f, 0.0f};
    float32 age = 0.0f;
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

    auto shatter(uint32 effect, asset::content_read_view voxels, const mat4f& placement, const vec3f& push) -> void;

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
        std::optional<ecs::blob_shadow_component> shadow;
    };

    auto answer_blows_() -> void;
    struct trail_mark final {
        ecs::entity owner;
        vfx_trail trail;
        bool seen = false;
    };

    auto answer_arrows_() -> void;
    auto trail_arrows_(float32 delta_time) -> void;
    [[nodiscard]] auto ground_at_(const vec3f& point, const vec3f& heading) const -> voxel;

    auto raise_whirl_dust_(float32 age) -> void;
    auto raise_charge_dust_(float32 delta_time) -> void;
    auto raise_auras_(float32 age) -> void;
    auto raise_loot_glow_(float32 age) -> void;
    auto shatter_body_(ecs::entity fighter, const vec3f& push) -> void;
    auto restore_revived_() -> void;
    auto shatter_fallen_() -> void;

    ecs::world* world_;
    vfx_tuning tuning_;
    std::optional<uint32> death_;
    std::array<std::optional<uint32>, 3> hits_;
    std::optional<uint32> block_;
    std::optional<uint32> parry_;
    std::optional<uint32> guard_break_;
    std::optional<uint32> whirl_dust_;
    std::optional<uint32> charge_dust_;
    vfx_pulse whirl_pulse_;
    std::array<std::optional<uint32>, effect_kind_count> auras_;
    vfx_pulse aura_pulse_;
    std::array<std::optional<uint32>, item_rarity_count> loot_glows_;
    vfx_pulse loot_glow_pulse_;
    std::vector<trail_mark> charging_;
    std::vector<trail_mark> arrows_;
    std::optional<uint32> stun_trail_;
    std::optional<uint32> stun_burst_;
    std::optional<uint32> arrow_dirt_;
    std::optional<uint32> arrow_break_;
    ecs::tick_event_cursor blow_cursor_;
    ecs::tick_event_cursor death_cursor_;
    ecs::tick_event_cursor hit_cursor_;
    ecs::tick_event_cursor broken_cursor_;
    float32 birth_age_ = 0.0f;
    std::vector<shattered_body> shattered_;
    std::vector<ecs::entity> walk_;
    std::vector<ecs::entity> fallen_;
    vfx_catalog catalog_;
    std::vector<std::vector<ecs::particle_kind>> kinds_;
    std::mt19937 dice_{0x5EEDU};
};

}  // namespace vw::game
