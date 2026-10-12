export module vw.game:combat.strike;

import std;

import vw.core;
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

// см. docs/ENGINE.md#смерть-и-попадание
enum class strike_manner : uint8 {
    slash,
    thrust,
    blunt,
};

enum class hurtbox_shape : uint8 {
    model,
    authored,
};

inline constexpr std::string_view blade_box_name  = "blade";
inline constexpr std::string_view pommel_box_name = "pommel";
inline constexpr std::string_view plate_box_name  = "plate";

struct oriented_box final {
    vec3f center{0.0f, 0.0f, 0.0f};
    std::array<vec3f, 3> axes{
        vec3f{1.0f, 0.0f, 0.0f}, vec3f{0.0f, 1.0f, 0.0f}, vec3f{0.0f, 0.0f, 1.0f}
    };
    vec3f half{0.0f, 0.0f, 0.0f};
};

[[nodiscard]] auto placed_box(const mat4f& node, const ecs::hitbox& box) -> oriented_box;
[[nodiscard]] auto grown(const oriented_box& box, float32 margin) -> oriented_box;
[[nodiscard]] auto box_placing(const oriented_box& box) -> mat4f;
[[nodiscard]] auto boxes_overlap(const oriented_box& a, const oriented_box& b) -> bool;
[[nodiscard]] auto closest_point(const oriented_box& box, const vec3f& point) -> vec3f;
[[nodiscard]] auto box_entry(const oriented_box& box, const vec3f& from, const vec3f& to)
    -> std::optional<float32>;

struct hurtbox_component final {
    hurtbox_component() = default;

    hurtbox_component(ecs::entity owner, body_zone zone, hurtbox_shape shape = hurtbox_shape::model)
        : owner_{owner}, zone_{zone}, shape_{shape} {}

    [[nodiscard]] auto get_owner() const -> ecs::entity {
        return owner_;
    }

    [[nodiscard]] auto get_zone() const -> body_zone {
        return zone_;
    }

    [[nodiscard]] auto get_shape() const -> hurtbox_shape {
        return shape_;
    }

private:
    ecs::entity owner_;
    body_zone zone_      = body_zone::torso;
    hurtbox_shape shape_ = hurtbox_shape::model;
};

auto hurtbox_boxes(const ecs::world& w, ecs::entity part, std::vector<oriented_box>& out) -> void;

[[nodiscard]] auto dealing_box(const ecs::world& w, ecs::entity item, std::string_view name = {})
    -> std::optional<oriented_box>;

[[nodiscard]] auto hurtbox_entry(
    const ecs::world& w, ecs::entity part, const vec3f& from, const vec3f& to, float32 radius
) -> std::optional<float32>;

struct strike_tuning final {
    float32 padding = 0.0f;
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
    bool recoils       = false;
    bool unarmed       = false;
    float32 stun_seconds = 0.0f;
    strike_manner manner = strike_manner::slash;
    vec3f travel{0.0f, 0.0f, 0.0f};
};

struct strike_weight final {
    float32 multiplier   = 1.0f;
    strike_power power   = strike_power::light;
    float32 push         = 0.0f;
    bool recoils         = false;
    bool unarmed         = false;
    float32 root_seconds = 0.0f;
    float32 stun_seconds = 0.0f;
    strike_manner manner = strike_manner::slash;
};

struct strike_component final {
    [[nodiscard]] auto get_owner() const -> ecs::entity {
        return owner_;
    }

    [[nodiscard]] auto is_open() const -> bool {
        return open_;
    }

    [[nodiscard]] auto get_box_name() const -> std::string_view {
        return box_;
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
    std::string box_{blade_box_name};
    oriented_box swept_from_;
    std::vector<ecs::entity> touched_;
    strike_weight weight_;
    uint32 swing_        = 0;
    uint32 touch_count_  = 0;
    body_zone last_zone_ = body_zone::none;
    bool open_           = false;
    bool swept_          = false;
};

class strike_system final {
public:
    static constexpr std::string_view system_name = "strike";

    explicit strike_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto fit(ecs::entity weapon, ecs::entity owner) -> void;
    auto swing(
        ecs::entity weapon, bool open, uint32 swing, const strike_weight& weight = {},
        std::string_view box = blade_box_name
    ) -> void;

    [[nodiscard]] auto box_of(ecs::entity weapon) const -> std::optional<oriented_box>;

    [[nodiscard]] auto touches() const -> std::span<const strike_touch> {
        return touches_;
    }

    [[nodiscard]] auto tuning() -> strike_tuning& {
        return tuning_;
    }

private:
    auto sweep_(ecs::entity weapon, strike_component& state, const oriented_box& now) -> void;

    ecs::world* world_;
    strike_tuning tuning_;
    std::vector<ecs::entity> candidates_;
    std::vector<oriented_box> target_boxes_;
    std::vector<strike_touch> touches_;
};

}  // namespace vw::game
