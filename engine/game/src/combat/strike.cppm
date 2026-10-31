export module vw.game:combat.strike;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

// см. docs/architecture/game-combat.md#игра-и-бой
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

// см. docs/architecture/game-combat.md#игра-и-бой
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

[[nodiscard]] auto placed_box(const mat4f& node, const ecs::collider_box& box) -> physics::oriented_box;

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

auto hurtbox_boxes(const ecs::world& w, ecs::entity part, std::vector<physics::oriented_box>& out) -> void;

[[nodiscard]] auto dealing_box(const ecs::world& w, ecs::entity item, std::string_view name = {})
    -> std::optional<physics::oriented_box>;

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
    using written_by = strike_system;

    ecs::entity owner;
    std::string box{blade_box_name};
    physics::oriented_box swept_from;
    std::vector<ecs::entity> touched;
    strike_weight weight;
    uint32 swing        = 0;
    uint32 touch_count  = 0;
    body_zone last_zone = body_zone::none;
    bool open           = false;
    bool swept          = false;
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

    [[nodiscard]] auto box_of(ecs::entity weapon) const -> std::optional<physics::oriented_box>;

    [[nodiscard]] auto tuning() -> strike_tuning& {
        return tuning_;
    }

private:
    auto sweep_(ecs::entity weapon, strike_component& state, const physics::oriented_box& now) -> void;

    ecs::world* world_;
    strike_tuning tuning_;
    std::vector<physics::body_id> met_bodies_;
    std::vector<ecs::entity> candidates_;
    std::vector<physics::oriented_box> target_boxes_;
};

}  // namespace vw::game
