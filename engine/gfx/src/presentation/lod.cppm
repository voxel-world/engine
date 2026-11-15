export module vw.gfx:presentation.lod;

import std;

import vw.core;
import vw.world;
import vw.world.content;

namespace vw::gfx {
using namespace ::vw::ecs;
}

export namespace vw::gfx {

class lod_system;

struct lod_level_component final {
    using written_by = lod_system;

    uint32 level = 0;
};

struct lod_system_stats {
    uint32 entities = 0;
    uint32 lowered  = 0;
    uint32 raised   = 0;
    float32 pick_ms = 0.0F;

    std::array<uint32, ::vw::content::lod_level_count> at_level{};
};

inline constexpr float32 fog_near_share = 0.6F;
inline constexpr float32 fog_far_share  = 0.9F;

[[nodiscard]] constexpr auto lod_base_chunks_behind_fog(
    uint32 view_distance_columns
) -> float32 {
    constexpr float32 fog_hiding_the_switch = 0.9F;
    constexpr float32 half_chunk            = 0.5F;
    constexpr float32 first_level_step      = 2.0F;

    const float32 switch_share =
        fog_near_share + ((fog_far_share - fog_near_share) * fog_hiding_the_switch);

    return ((switch_share * static_cast<float32>(view_distance_columns)) + half_chunk) /
        first_level_step;
}

class lod_system {
public:
    static constexpr std::string_view system_name = "lod";
    static constexpr bool supports_dormancy       = true;

    static constexpr float32 hysteresis_release = 0.92F;

    using observed_components = component_list<lod_component>;

    explicit lod_system(ecs::world& w);

    template <typename C>
        requires std::same_as<C, lod_component>
    auto on_add(entity e) -> void;

    template <typename C>
        requires std::same_as<C, lod_component>
    auto on_remove(entity e) -> void;

    auto update(float32 dt) -> void;

    using level_distances = std::array<float32, ::vw::content::lod_level_count>;

    auto set_default_base_distance(float32 distance) -> void;
    [[nodiscard]] auto get_default_base_distance() const -> float32;

    auto set_level_distance(uint32 level, float32 distance) -> void;
    [[nodiscard]] auto get_level_distances() const -> const level_distances&;

    auto set_forced_level(int32 level) -> void;
    [[nodiscard]] auto get_forced_level() const -> int32;

    [[nodiscard]] auto get_stats() const -> const lod_system_stats&;

    [[nodiscard]] auto levels_changed_this_frame() const -> std::span<const entity>;

    [[nodiscard]] static auto pick_level(float32 distance, float32 base, uint32 current) -> uint32;

    [[nodiscard]] static auto pick_level(
        float32 distance, std::span<const float32> thresholds, uint32 current
    ) -> uint32;

    [[nodiscard]] static auto geometric_ladder(float32 base) -> level_distances;

private:
    [[nodiscard]] auto viewer_position_() const -> std::optional<vec3f>;
    [[nodiscard]] auto ladder_reaches_anything_() const -> bool;

    ecs::world* world_;
    float32 default_base_distance_ = 0.0F;
    level_distances level_distance_{};
    int32 forced_level_ = -1;
    bool any_override_  = false;
    std::vector<entity> changed_;
    lod_system_stats stats_;
    std::optional<vec3f> settled_eye_;
    std::optional<vec3f> last_eye_;
    float32 settled_margin_ = 0.0F;
    uint32 settled_count_   = 0;
    bool settings_moved_    = true;
};

}  // namespace vw::gfx
