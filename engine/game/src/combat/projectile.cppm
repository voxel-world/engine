export module vw.game:combat.projectile;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.physics;
import :combat.strike;

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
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

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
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
    using written_by = projectile_system;

    [[nodiscard]] auto stuns() const -> bool {
        return weight.stun_seconds > 0.0f;
    }

    ecs::entity owner;
    ecs::entity stuck_in;
    ecs::entity carried_by;
    vec3f velocity{0.0f, 0.0f, 0.0f};
    vec3f held_at{0.0f, 0.0f, 0.0f};
    vec3f held_heading{0.0f, 0.0f, 1.0f};
    strike_weight weight;
    std::optional<uint32> leaves;
    float32 keep_in_ground = 0.0f;
    float32 keep_in_body   = 0.0f;
    float32 age_seconds    = 0.0f;
    bool stuck             = false;
    bool kept              = false;
};

class projectile_system final {
public:
    static constexpr std::string_view system_name = "projectile";

    explicit projectile_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto launch(const projectile_launch& shot) -> ecs::entity;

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
    std::deque<ecs::entity> stuck_;
    uint32 launched_count_   = 0;
    uint32 entity_hit_count_ = 0;
    uint32 flying_count_     = 0;
};

}  // namespace vw::game
