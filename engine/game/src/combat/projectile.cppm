export module vw.game:combat.projectile;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.physics;
import :combat.strike;

// см. docs/ENGINE.md#снаряды
export namespace vw::game {

class projectile_system;

struct projectile_tuning final {
    float32 gravity_scale  = 0.4f;
    float32 flight_seconds = 6.0f;
    float32 stuck_seconds  = 20.0f;
    float32 sink_units     = 4.0f;
    uint32 stuck_limit     = 32;
};

struct projectile_launch final {
    std::shared_ptr<asset::model> model;
    vec3f position{0.0f, 0.0f, 0.0f};
    vec3f velocity{0.0f, 0.0f, 1.0f};
    ecs::entity owner;
    strike_weight weight;
    std::vector<ecs::collider_box> boxes;
    std::optional<uint32> leaves;
    float32 keep_in_ground = 0.0f;
    float32 keep_in_body   = 0.0f;
};

// см. docs/ENGINE.md#стрела-остаётся
struct projectile_kept final {
    ecs::entity projectile;
    vec3f at{0.0f, 0.0f, 0.0f};
    vec3i cell{0, 0, 0};
    uint32 kind = 0;
    bool pinned = false;
};

struct projectile_broken final {
    std::shared_ptr<asset::model> model;
    mat4f placement = math::identity_matrix();
    vec3f velocity{0.0f, 0.0f, 0.0f};
};

struct projectile_hit final {
    ecs::entity projectile;
    ecs::entity owner;
    ecs::entity target;
    ecs::entity part;
    vec3f point{0.0f, 0.0f, 0.0f};
    vec3f velocity{0.0f, 0.0f, 0.0f};
    vec3i cell{0, 0, 0};
    body_zone zone = body_zone::none;
    float32 multiplier   = 1.0f;
    strike_power power   = strike_power::light;
    float32 root_seconds = 0.0f;
    float32 stun_seconds = 0.0f;
};

struct projectile_component final {
    [[nodiscard]] auto get_owner() const -> ecs::entity {
        return owner_;
    }

    [[nodiscard]] auto get_velocity() const -> const vec3f& {
        return velocity_;
    }

    [[nodiscard]] auto is_stuck() const -> bool {
        return stuck_;
    }

    [[nodiscard]] auto get_stuck_in() const -> ecs::entity {
        return stuck_in_;
    }

    [[nodiscard]] auto get_carrier() const -> ecs::entity {
        return carried_by_;
    }

    [[nodiscard]] auto get_age_seconds() const -> float32 {
        return age_seconds_;
    }

    [[nodiscard]] auto stuns() const -> bool {
        return weight_.stun_seconds > 0.0f;
    }

    [[nodiscard]] auto is_kept() const -> bool {
        return kept_;
    }

private:
    friend class projectile_system;

    ecs::entity owner_;
    ecs::entity stuck_in_;
    ecs::entity carried_by_;
    vec3f velocity_{0.0f, 0.0f, 0.0f};
    vec3f held_at_{0.0f, 0.0f, 0.0f};
    vec3f held_heading_{0.0f, 0.0f, 1.0f};
    strike_weight weight_;
    std::optional<uint32> leaves_;
    float32 keep_in_ground_ = 0.0f;
    float32 keep_in_body_   = 0.0f;
    float32 age_seconds_    = 0.0f;
    bool stuck_             = false;
    bool kept_              = false;
};

class projectile_system final {
public:
    static constexpr std::string_view system_name = "projectile";

    explicit projectile_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto launch(const projectile_launch& shot) -> ecs::entity;

    [[nodiscard]] auto hits() const -> std::span<const projectile_hit> {
        return hits_;
    }

    [[nodiscard]] auto kept() const -> std::span<const projectile_kept> {
        return kept_;
    }

    [[nodiscard]] auto broken() const -> std::span<const projectile_broken> {
        return broken_;
    }

    [[nodiscard]] auto get_launched_count() const -> uint32 {
        return launched_count_;
    }

    [[nodiscard]] auto get_entity_hit_count() const -> uint32 {
        return entity_hit_count_;
    }

    [[nodiscard]] auto get_stuck_count() const -> std::size_t {
        return stuck_.size();
    }

    [[nodiscard]] auto get_flying_count() const -> uint32 {
        return flying_count_;
    }

    [[nodiscard]] auto tuning() -> projectile_tuning& {
        return tuning_;
    }

    [[nodiscard]] auto first_hit(const vec3f& from, const vec3f& to, ecs::entity ignored_owner)
        -> std::optional<projectile_hit>;

private:
    struct flying_head {
        physics::oriented_box box;
        float32 travel = 0.0f;
    };

    [[nodiscard]] auto first_hit_(
        const vec3f& from, const vec3f& to, ecs::entity ignored_owner, const flying_head* head
    ) -> std::optional<projectile_hit>;
    [[nodiscard]] auto counts_(physics::body_id body, ecs::entity shooter) const -> bool;
    [[nodiscard]] auto root_of_(ecs::entity ent) const -> ecs::entity;
    auto fly_(ecs::entity ent, projectile_component& shot, float32 delta_time) -> void;
    auto hold_(ecs::entity ent, projectile_component& shot, float32 delta_time) -> void;
    auto stick_(ecs::entity ent, projectile_component& shot, const projectile_hit& hit) -> void;
    auto drop_(ecs::entity ent) -> void;
    auto let_go_(ecs::entity ent, const projectile_component& shot) -> void;
    auto break_(ecs::entity ent, const vec3f& velocity) -> void;

    ecs::world* world_;
    projectile_tuning tuning_;
    std::vector<ecs::entity> dropped_;
    std::vector<projectile_hit> hits_;
    std::vector<projectile_kept> kept_;
    std::vector<projectile_broken> broken_;
    std::deque<ecs::entity> stuck_;
    std::mt19937 dice_{0xa7703e5dU};
    uint32 launched_count_   = 0;
    uint32 entity_hit_count_ = 0;
    uint32 flying_count_     = 0;
};

}  // namespace vw::game
