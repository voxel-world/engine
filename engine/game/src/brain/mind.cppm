export module vw.game:brain.mind;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :combat.rules;
import :input.mapper;
import :moves.table;
import :abilities;
import :brain.path;

// см. docs/architecture/game-ai.md#ии-и-арена
export namespace vw::game {

enum class brain_behavior : uint8 {
    melee,
    ranged,
};

inline constexpr std::size_t brain_behavior_count = 2;

enum class brain_state : uint8 {
    idle,
    chasing,
    striking,
    guarding,
    searching,
    retreating,
    waiting,
    shooting,
    following,
};

// см. docs/architecture/game-ai.md#ии-и-арена
enum class skill_cue : uint8 {
    fighting,
    target_within,
    crowd_near,
    crowd_ahead,
    target_guarding,
    enemy_close,
    blow_coming,
    heavy_coming,
};

struct brain_skill final {
    ability_id ability{};
    bool dodges            = false;
    skill_cue cue          = skill_cue::fighting;
    float32 least_range    = 0.0f;
    float32 most_range     = 0.0f;
    uint32 crowd           = 0;
    float32 half_degrees   = 0.0f;
    bool instead_of_strike = false;

    [[nodiscard]] auto operator==(const brain_skill&) const -> bool = default;
};

struct brain_senses final {
    float32 sight_range              = 700.0f;
    float32 sight_half_angle_degrees = 75.0f;
    float32 notice_range             = 90.0f;
    float32 eye_height               = 24.0f;
    float32 sense_seconds            = 0.15f;
    float32 forget_range             = 1000.0f;
    float32 forget_seconds           = 4.0f;
    float32 retarget_seconds         = 1.5f;
    float32 leash_range              = 500.0f;

    [[nodiscard]] auto operator==(const brain_senses&) const -> bool = default;
};

struct brain_legs final {
    float32 arrive_range            = 20.0f;
    float32 turn_degrees_per_second = 240.0f;
    float32 path_seconds            = 0.5f;
    float32 lost_path_seconds       = 2.0f;
    bool jumps                      = true;
    float32 jump_clearance          = 3.0f;
    float32 drop_height             = 80.0f;

    [[nodiscard]] auto operator==(const brain_legs&) const -> bool = default;
};

struct melee_tactics final {
    float32 reach_height          = 20.0f;
    float32 strike_range          = 38.0f;
    float32 reach_range           = 54.0f;
    float32 keep_range            = 24.0f;
    float32 keep_until_range      = 31.0f;
    float32 keep_seconds          = 0.7f;
    float32 first_strike_seconds  = 0.3f;
    float32 strike_pause_seconds  = 1.4f;
    uint32 heavy_every            = 3;
    bool charges_heavy            = false;
    uint32 combo_every            = 2;
    float32 guard_share           = 0.6f;
    float32 react_seconds         = 0.12f;
    float32 strike_linger_seconds = 0.6f;
    float32 guard_linger_seconds  = 0.9f;
    uint32 retreat_every          = 3;
    float32 retreat_seconds       = 0.8f;
    float32 retreat_range         = 90.0f;

    [[nodiscard]] auto operator==(const melee_tactics&) const -> bool = default;
};

struct ranged_tactics final {
    float32 keep_min_range         = 200.0f;
    float32 backpedal_range        = 60.0f;
    float32 keep_max_range         = 450.0f;
    float32 aim_seconds            = 0.25f;
    float32 shot_pause_seconds     = 1.6f;
    float32 cornered_seconds       = 2.0f;
    float32 hold_seconds           = 3.0f;
    float32 follow_through_seconds = 0.2f;
    float32 lead_share             = 0.7f;
    float32 keep_slack_share       = 0.15f;
    float32 line_lost_seconds      = 0.5f;
    float32 line_found_seconds     = 0.3f;
    bool endless_arrows            = false;

    [[nodiscard]] auto operator==(const ranged_tactics&) const -> bool = default;
};

struct brain_reflexes final {
    float32 threat_range       = 70.0f;
    float32 dodge_share        = 0.3f;
    float32 dodge_rest_seconds = 4.0f;

    [[nodiscard]] auto operator==(const brain_reflexes&) const -> bool = default;
};

struct brain_profile final {
    brain_behavior behavior = brain_behavior::melee;
    brain_senses senses;
    brain_legs legs;
    melee_tactics melee;
    ranged_tactics ranged;
    brain_reflexes reflexes;
    float32 ally_lane_width = 14.0f;
    std::vector<brain_skill> skills;

    [[nodiscard]] auto operator==(const brain_profile&) const -> bool = default;
};

struct crowd_tokens final {
    uint32 attackers_per_target        = 2;
    float32 token_rest_seconds         = 2.5f;
    float32 wait_before_switch_seconds = 1.0f;

    [[nodiscard]] auto operator==(const crowd_tokens&) const -> bool = default;
};

struct crowd_ring final {
    uint32 ring_slots               = 8;
    float32 ring_range              = 100.0f;
    float32 ring_inner_share        = 0.65f;
    float32 ring_outer_share        = 1.6f;
    float32 ring_delay_seconds      = 0.3f;
    float32 ring_delay_spread       = 0.9f;
    float32 attack_spread_degrees   = 85.0f;
    float32 flank_tolerance_degrees = 45.0f;

    [[nodiscard]] auto operator==(const crowd_ring&) const -> bool = default;
};

struct crowd_spacing final {
    float32 separation_range  = 34.0f;
    float32 separation_weight = 0.8f;

    [[nodiscard]] auto operator==(const crowd_spacing&) const -> bool = default;
};

struct crowd_following final {
    float32 follow_gap              = 44.0f;
    float32 follow_near             = 40.0f;
    float32 follow_far              = 90.0f;
    float32 follow_arc_degrees      = 100.0f;
    float32 follow_settle_range     = 120.0f;
    float32 follow_spot_gap         = 30.0f;
    uint32 follow_spot_tries        = 6;
    vec2f follow_idle_seconds{3.0f, 8.0f};
    vec2f follow_shuffle_seconds{6.0f, 12.0f};
    float32 follow_shuffle_range    = 25.0f;
    float32 follow_close_gap        = 26.0f;
    float32 follow_lane_width       = 16.0f;
    float32 follow_patience_seconds = 1.5f;
    float32 follow_push_seconds     = 1.0f;
    float32 yield_range             = 50.0f;
    float32 yield_aside             = 30.0f;

    [[nodiscard]] auto operator==(const crowd_following&) const -> bool = default;
};

struct crowd_trail final {
    float32 trail_step  = 16.0f;
    uint32 trail_points = 32;

    [[nodiscard]] auto operator==(const crowd_trail&) const -> bool = default;
};

// см. docs/architecture/game-ai.md#ии-и-арена
struct brain_crowd final {
    crowd_tokens tokens;
    crowd_ring ring;
    crowd_spacing spacing;
    crowd_following following;
    crowd_trail trail;
    float32 volley_gap_seconds = 0.6f;

    [[nodiscard]] auto operator==(const brain_crowd&) const -> bool = default;
};

struct brain_wish final {
    std::optional<vec3f> go_to;
    std::optional<vec3f> face;
    bool strike       = false;
    bool heavy        = false;
    bool charge       = false;
    bool guard        = false;
    bool opens_attack = false;
    bool back_off     = false;
    bool draw         = false;
    std::optional<vec3f> aim_at;
    std::optional<input_action> skill;
    std::optional<vec3f> dodge_from;
};

struct sight_state final {
    ecs::entity target;
    bool sees = false;
    vec3f last_seen{0.0f, 0.0f, 0.0f};
    float32 unseen_seconds = 0.0f;
    float32 sense_wait     = 0.0f;
    float32 retarget_left  = 0.0f;
};

struct follow_state final {
    ecs::entity leader;
    uint32 rank = 0;
    std::optional<vec3f> offset;
    std::optional<vec3f> idle_face;
    uint32 rolls         = 0;
    uint32 idle_rolls    = 0;
    float32 idle_left    = 0.0f;
    float32 shuffle_left = 0.0f;
    float32 wait         = 0.0f;
    bool shuffling       = false;
    bool catching_up     = false;
};

struct path_state final {
    vec3f goal{0.0f, 0.0f, 0.0f};
    std::vector<vec3f> points;
    std::size_t at  = 0;
    float32 wait    = 0.0f;
    bool direct     = false;
    bool known      = false;
    bool cut_short  = false;
};

struct crowd_state final {
    bool has_token        = false;
    float32 token_rest    = 0.0f;
    float32 token_wait    = 0.0f;
    int32 ring_slot       = -1;
    int32 anchored_slot   = -1;
    vec3f ring_anchor{0.0f, 0.0f, 0.0f};
    bool ring_anchored    = false;
    float32 ring_delay    = 0.0f;
    bool flanks           = false;
    float32 approach_yaw  = 0.0f;
};

struct melee_state final {
    uint32 strikes          = 0;
    uint32 plain_strikes    = 0;
    uint32 series           = 0;
    uint32 threat_id        = 0;
    uint32 guards           = 0;
    uint32 retreats         = 0;
    float32 wait_left       = 0.0f;
    float32 react_left      = 0.0f;
    float32 guard_left      = 0.0f;
    float32 retreat_left    = 0.0f;
    float32 charge_left     = 0.0f;
    float32 spacing_seconds = 0.0f;
    bool guards_this        = false;
    bool guard_walks        = false;
    bool retreat_owed       = false;
    bool charging           = false;
    bool combo_owed         = false;
    bool spacing            = false;
};

struct ranged_state final {
    uint32 shots              = 0;
    uint32 loosed_before      = 0;
    float32 wait_left         = 0.0f;
    float32 aim_left          = 0.0f;
    float32 draw_wait         = 0.0f;
    float32 hold_left         = 0.0f;
    float32 line_flip_seconds = 0.0f;
    float32 settle_left       = 0.0f;
    float32 spot_wait         = 0.0f;
    vec3f fire_spot{0.0f, 0.0f, 0.0f};
    bool line_clear           = true;
    bool fleeing              = false;
    bool closing              = false;
    bool has_fire_spot        = false;
    bool drawing              = false;
    bool loosing              = false;
};

struct reflex_state final {
    float32 dodge_rest_left = 0.0f;
    float32 skill_wait      = 0.0f;
    uint32 skills_used      = 0;
};

// см. docs/architecture/game-ai.md#ии-и-арена
struct brain_component final {
    [[nodiscard]] auto get_profile() const -> const brain_profile& {
        return profile;
    }

    [[nodiscard]] auto get_state() const -> brain_state {
        return state;
    }

    [[nodiscard]] auto is_asleep() const -> bool {
        return asleep;
    }

    [[nodiscard]] auto get_target() const -> ecs::entity {
        return sight.target;
    }

    [[nodiscard]] auto get_leader() const -> ecs::entity {
        return follow.leader;
    }

    [[nodiscard]] auto get_strike_count() const -> uint32 {
        return melee.strikes;
    }

    [[nodiscard]] auto get_skill_count() const -> uint32 {
        return reflex.skills_used;
    }

    [[nodiscard]] auto holds_token() const -> bool {
        return crowd.has_token;
    }

    [[nodiscard]] auto comes_from_the_side() const -> bool {
        return crowd.flanks;
    }

    [[nodiscard]] auto seeks_fire_spot() const -> bool {
        return ranged.has_fire_spot;
    }

    [[nodiscard]] auto get_shot_count() const -> uint32 {
        return ranged.shots;
    }

    [[nodiscard]] auto get_guard_count() const -> uint32 {
        return melee.guards;
    }

    [[nodiscard]] auto get_retreat_count() const -> uint32 {
        return melee.retreats;
    }

    [[nodiscard]] auto sees_target() const -> bool {
        return sight.sees;
    }

    [[nodiscard]] auto get_last_seen() const -> const vec3f& {
        return sight.last_seen;
    }

    [[nodiscard]] auto get_path() const -> std::span<const vec3f> {
        return path.points;
    }

    [[nodiscard]] auto walks_directly() const -> bool {
        return path.direct;
    }

    brain_profile profile;
    brain_state state = brain_state::idle;
    float32 look_yaw_degrees   = 0.0f;
    float32 look_pitch_degrees = 0.0f;
    input_action_mask held     = 0;
    bool asleep                = false;
    sight_state sight;
    follow_state follow;
    path_state path;
    crowd_state crowd;
    melee_state melee;
    ranged_state ranged;
    reflex_state reflex;
};

class brain_context;

// см. docs/architecture/game-ai.md#ии-и-арена
class brain_tactic {
public:
    virtual ~brain_tactic() = default;

    [[nodiscard]] virtual auto decide(
        brain_context& context, ecs::entity ent, brain_component& mind, float32 delta_time
    ) -> brain_wish = 0;

    [[nodiscard]] virtual auto takes_turns() const -> bool {
        return false;
    }

    [[nodiscard]] virtual auto aims() const -> bool {
        return false;
    }
};

struct seen_fighter final {
    ecs::entity fighter;
    vec3f position;
    vec3f facing{0.0f, 0.0f, 1.0f};
    uint8 side = 0;
};

struct threat final {
    threat_kind kind = threat_kind::none;
    uint32 id        = 0;
};

// см. docs/architecture/game-ai.md#ии-и-арена
class brain_context final {
public:
    explicit brain_context(ecs::world& w);

    [[nodiscard]] static auto share_of(uint32 seed, uint32 salt) -> float32;
    [[nodiscard]] static auto wrapped(float32 angle) -> float32;
    [[nodiscard]] static auto looks_at(float32 look_yaw_degrees, const vec3f& from, const vec3f& to) -> bool;
    [[nodiscard]] static auto flat_distance(const vec3f& from, const vec3f& to) -> float32;

    [[nodiscard]] auto world() const -> ecs::world& {
        return *world_;
    }

    [[nodiscard]] auto crowd() -> brain_crowd& {
        return crowd_;
    }

    [[nodiscard]] auto crowd() const -> const brain_crowd& {
        return crowd_;
    }

    [[nodiscard]] auto paths() -> path_search& {
        return paths_;
    }

    [[nodiscard]] auto tactic_of(brain_behavior behavior) const -> brain_tactic*;
    auto set_tactic(brain_behavior behavior, brain_tactic* tactic) -> void;

    auto look(std::span<const blow_outcome> blows) -> void;
    [[nodiscard]] auto place_of(ecs::entity fighter) const -> const seen_fighter*;
    [[nodiscard]] auto seen() const -> std::span<const seen_fighter> {
        return seen_;
    }
    [[nodiscard]] auto clear_between(const vec3f& from, const vec3f& to) const -> bool;
    [[nodiscard]] auto notices(
        const seen_fighter& self, const seen_fighter& other, const brain_profile& profile, bool known
    ) const -> bool;
    auto sense(ecs::entity ent, brain_component& mind, float32 delta_time) const -> void;
    [[nodiscard]] auto threat_from(
        const seen_fighter& self, const seen_fighter& target, const brain_profile& profile
    ) const -> threat;
    [[nodiscard]] auto ally_in_the_way(
        const seen_fighter& self, const seen_fighter& target, float32 lane_width
    ) const -> bool;
    [[nodiscard]] auto within_leash(const brain_component& mind, const vec3f& at) const -> bool;

    auto lay_trails() -> void;
    [[nodiscard]] auto follow_leader(ecs::entity ent, brain_component& mind, float32 delta_time) const
        -> brain_wish;
    [[nodiscard]] auto ring_spot(const vec3f& centre, int32 slot, ecs::entity brain) const -> vec3f;
    auto share_turns(float32 delta_time) -> void;
    auto start_volleys(float32 delta_time) -> void;
    [[nodiscard]] auto take_volley(ecs::entity target) -> bool;

    [[nodiscard]] auto arc_aim(const seen_fighter& self, const seen_fighter& target, float32 lead_share) const
        -> vec3f;
    auto choose_skill(ecs::entity ent, brain_component& mind, brain_wish& wish, float32 delta_time) const
        -> void;

    [[nodiscard]] auto walker_of(ecs::entity ent) const -> walker_shape;
    auto start_searches() -> void;
    auto forget_search(ecs::entity ent) -> void;
    [[nodiscard]] auto steer(ecs::entity ent, brain_component& mind, const brain_wish& wish, float32 delta_time)
        -> input_frame;

private:
    struct turn_claim final {
        brain_component* mind = nullptr;
        ecs::entity brain;
        ecs::entity target;
        vec3f position{0.0f, 0.0f, 0.0f};
        vec3f target_position{0.0f, 0.0f, 0.0f};
        float32 away = 0.0f;
    };

    struct leader_trail final {
        ecs::entity leader;
        std::vector<vec3f> points;
        bool followed = false;
    };

    struct target_turns final {
        ecs::entity target;
        uint32 taken = 0;
    };

    [[nodiscard]] auto trail_spot_(ecs::entity leader, uint32 rank) const -> std::optional<vec3f>;
    auto spread_waiting_(float32 delta_time) -> void;
    auto note_crowd_(ecs::entity ent) -> void;
    [[nodiscard]] auto way_to_(ecs::entity ent, brain_component& mind, const vec3f& goal, float32 delta_time)
        -> std::optional<vec3f>;
    auto run_search_() -> void;
    [[nodiscard]] auto pace_behind_(
        ecs::entity ent, brain_component& mind, const seen_fighter& self, const vec3f& heading,
        float32 delta_time
    ) const -> float32;

    ecs::world* world_;
    path_search paths_;
    brain_crowd crowd_;
    std::array<brain_tactic*, brain_behavior_count> tactics_{};
    std::vector<turn_claim> claims_;
    std::vector<target_turns> turns_;
    std::vector<leader_trail> trails_;
    std::vector<vec3f> standing_;
    uint32 searches_left_ = 0;
    uint32 nodes_left_    = 0;
    ecs::entity searching_;
    float32 clock_seconds_ = 0.0f;
    std::vector<std::pair<ecs::entity, float32>> draws_begun_;
    std::vector<vec3f> found_path_;
    std::vector<seen_fighter> seen_;
    std::span<const blow_outcome> blows_;
};

}  // namespace vw::game
