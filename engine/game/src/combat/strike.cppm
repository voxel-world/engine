export module vw.game:combat.strike;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;

// см. docs/ENGINE.md#касания
export namespace vw::game {

class strike_system;

enum class body_zone : uint8 {
    none,
    torso,
    head,
    limb,
    shield,
};

enum class strike_power : uint8 {
    light,
    heavy,
    crushing,
};

struct hurtbox_component final {
    hurtbox_component() = default;

    hurtbox_component(ecs::entity owner, body_zone zone) : owner_{owner}, zone_{zone} {}

    [[nodiscard]] auto get_owner() const -> ecs::entity {
        return owner_;
    }

    [[nodiscard]] auto get_zone() const -> body_zone {
        return zone_;
    }

    [[nodiscard]] auto fitted(const asset::model& shape) const -> const spatial::aabb&;

private:
    ecs::entity owner_;
    body_zone zone_ = body_zone::torso;
    mutable asset::model_identity fitted_for_;
    mutable spatial::aabb fitted_;
};

[[nodiscard]] auto hurtbox_box(const ecs::world& w, ecs::entity part) -> std::optional<spatial::aabb>;

[[nodiscard]] auto hurtbox_entry(
    const ecs::world& w, ecs::entity part, const vec3f& from, const vec3f& to, float32 radius
) -> std::optional<float32>;

struct strike_tuning final {
    float32 blade_radius       = 2.0f;
    float32 blade_start_voxels = 0.0f;
    float32 blade_trim_voxels  = 0.0f;
};

struct strike_touch final {
    ecs::entity striker;
    ecs::entity weapon;
    ecs::entity target;
    ecs::entity part;
    body_zone zone = body_zone::none;
    vec3f point{0.0f, 0.0f, 0.0f};
    float32 multiplier = 1.0f;
    strike_power power = strike_power::light;
    float32 push       = 0.0f;
};

struct strike_weight final {
    float32 multiplier = 1.0f;
    strike_power power = strike_power::light;
    float32 push       = 0.0f;
};

struct strike_component final {
    [[nodiscard]] auto get_owner() const -> ecs::entity {
        return owner_;
    }

    [[nodiscard]] auto is_open() const -> bool {
        return open_;
    }

    [[nodiscard]] auto get_touch_count() const -> uint32 {
        return touch_count_;
    }

    [[nodiscard]] auto get_last_zone() const -> body_zone {
        return last_zone_;
    }

private:
    friend class strike_system;

    ecs::entity owner_;
    vec3f base_{0.0f, 0.0f, 0.0f};
    vec3f tip_{0.0f, 0.0f, 0.0f};
    vec3f swept_base_{0.0f, 0.0f, 0.0f};
    vec3f swept_tip_{0.0f, 0.0f, 0.0f};
    std::vector<ecs::entity> touched_;
    strike_weight weight_;
    uint32 swing_         = 0;
    uint32 touch_count_   = 0;
    body_zone last_zone_  = body_zone::none;
    bool open_            = false;
    bool swept_           = false;
};

struct blade_segment final {
    vec3f base{0.0f, 0.0f, 0.0f};
    vec3f tip{0.0f, 0.0f, 0.0f};
};

struct blade_box final {
    mat4f placing;
    vec3f size{0.0f, 0.0f, 0.0f};
};

class strike_system final {
public:
    static constexpr std::string_view system_name = "strike";

    explicit strike_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto fit(ecs::entity weapon, ecs::entity owner) -> void;
    auto swing(ecs::entity weapon, bool open, uint32 swing, const strike_weight& weight = {}) -> void;

    [[nodiscard]] auto blade_of(ecs::entity weapon) const -> std::optional<blade_segment>;
    [[nodiscard]] auto box_of(ecs::entity weapon) const -> std::optional<blade_box>;

    [[nodiscard]] auto touches() const -> std::span<const strike_touch> {
        return touches_;
    }

    [[nodiscard]] auto tuning() -> strike_tuning& {
        return tuning_;
    }

private:
    auto sweep_(ecs::entity weapon, strike_component& state, const blade_segment& now) -> void;
    [[nodiscard]] auto trimmed_(const strike_component& state) const -> blade_segment;

    ecs::world* world_;
    strike_tuning tuning_;
    std::vector<ecs::entity> candidates_;
    std::vector<strike_touch> touches_;
};

}  // namespace vw::game
