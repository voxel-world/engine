export module vw.game:brain;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :combat.rules;
import :input.mapper;
export import :brain.path;

// см. docs/ENGINE.md#мозг
export namespace vw::game {

class brain_system;

enum class brain_behavior : uint8 {
    melee,
    ranged,
};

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

// см. docs/ENGINE.md#способности-мозга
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

inline constexpr std::string_view dodge_skill = "dodge";

struct brain_skill final {
    std::string_view ability;
    skill_cue cue          = skill_cue::fighting;
    float32 least_range    = 0.0f;
    float32 most_range     = 0.0f;
    uint32 crowd           = 0;
    float32 half_degrees   = 0.0f;
    bool instead_of_strike = false;

    [[nodiscard]] auto operator==(const brain_skill&) const -> bool = default;
};

struct brain_profile final {
    brain_behavior behavior      = brain_behavior::melee;
    float32 sight_range          = 700.0f;
    float32 sight_half_angle_degrees = 75.0f;
    float32 notice_range         = 90.0f;
    float32 eye_height           = 24.0f;
    float32 sense_seconds        = 0.15f;
    float32 forget_range         = 1000.0f;
    float32 forget_seconds       = 4.0f;
    float32 arrive_range         = 20.0f;
    float32 turn_degrees_per_second = 240.0f;
    float32 path_seconds         = 0.5f;
    float32 lost_path_seconds    = 2.0f;
    bool jumps                   = true;
    float32 jump_clearance       = 3.0f;
    float32 drop_height          = 80.0f;
    float32 keep_min_range       = 200.0f;
    float32 backpedal_range      = 60.0f;
    float32 keep_max_range       = 450.0f;
    float32 aim_seconds          = 0.25f;
    float32 shot_pause_seconds   = 1.6f;
    float32 cornered_seconds     = 2.0f;
    float32 hold_seconds         = 3.0f;
    float32 follow_through_seconds = 0.2f;
    float32 lead_share           = 0.7f;
    float32 keep_slack_share     = 0.15f;
    float32 line_lost_seconds    = 0.5f;
    float32 line_found_seconds   = 0.3f;
    float32 reach_height         = 20.0f;
    float32 strike_range         = 38.0f;
    float32 reach_range          = 54.0f;
    float32 keep_range           = 24.0f;
    float32 keep_until_range     = 31.0f;
    float32 keep_seconds         = 0.7f;
    float32 first_strike_seconds = 0.3f;
    float32 strike_pause_seconds = 1.4f;
    uint32 heavy_every           = 3;
    bool charges_heavy           = false;
    uint32 combo_every           = 2;
    float32 threat_range         = 70.0f;
    float32 guard_share          = 0.6f;
    float32 dodge_share          = 0.3f;
    float32 dodge_rest_seconds   = 4.0f;
    float32 retarget_seconds     = 1.5f;
    float32 react_seconds        = 0.12f;
    float32 strike_linger_seconds = 0.6f;
    float32 shot_linger_seconds  = 0.9f;
    uint32 retreat_every         = 3;
    float32 retreat_seconds      = 0.8f;
    float32 retreat_range        = 90.0f;
    float32 ally_lane_width      = 14.0f;
    float32 leash_range          = 500.0f;
    std::vector<brain_skill> skills;

    [[nodiscard]] auto operator==(const brain_profile&) const -> bool = default;
};

// см. docs/ENGINE.md#способности-мозга
inline auto warrior_skills() -> std::vector<brain_skill> {
    return {
        {.ability = dodge_skill, .cue = skill_cue::heavy_coming},
        {.ability = "fury", .cue = skill_cue::fighting},
        {
            .ability = "charge", .cue = skill_cue::target_within, .least_range = 80.0f,
            .most_range = 180.0f,
        },
        {
            .ability = "pommel", .cue = skill_cue::target_guarding, .most_range = 45.0f,
            .instead_of_strike = true,
        },
        {
            .ability = "whirl", .cue = skill_cue::crowd_near, .most_range = 45.0f, .crowd = 2,
            .instead_of_strike = true,
        },
    };
}

inline auto archer_skills() -> std::vector<brain_skill> {
    return {
        {.ability = "backstep", .cue = skill_cue::enemy_close, .most_range = 70.0f},
        {.ability = dodge_skill, .cue = skill_cue::blow_coming},
        {.ability = "pin", .cue = skill_cue::enemy_close, .most_range = 110.0f},
        {.ability = "focus", .cue = skill_cue::fighting},
        {
            .ability = "volley", .cue = skill_cue::crowd_ahead, .most_range = 450.0f, .crowd = 2,
            .half_degrees = 20.0f, .instead_of_strike = true,
        },
    };
}

// см. docs/ENGINE.md#толпа
struct brain_crowd final {
    uint32 attackers_per_target = 2;
    uint32 ring_slots           = 8;
    float32 ring_range          = 100.0f;
    float32 ring_inner_share    = 0.65f;
    float32 ring_outer_share    = 1.6f;
    float32 ring_delay_seconds  = 0.3f;
    float32 ring_delay_spread   = 0.9f;
    float32 attack_spread_degrees   = 85.0f;
    float32 flank_tolerance_degrees = 45.0f;
    float32 token_rest_seconds  = 2.5f;
    float32 separation_range    = 34.0f;
    float32 separation_weight   = 0.8f;
    float32 follow_gap          = 44.0f;
    float32 follow_near         = 40.0f;
    float32 follow_far          = 90.0f;
    float32 follow_arc_degrees  = 100.0f;
    float32 follow_settle_range = 120.0f;
    float32 follow_spot_gap     = 30.0f;
    uint32 follow_spot_tries    = 6;
    vec2f follow_idle_seconds{3.0f, 8.0f};
    vec2f follow_shuffle_seconds{6.0f, 12.0f};
    float32 follow_shuffle_range = 25.0f;
    float32 follow_close_gap    = 26.0f;
    float32 follow_lane_width   = 16.0f;
    float32 follow_patience_seconds = 1.5f;
    float32 follow_push_seconds = 1.0f;
    float32 volley_gap_seconds  = 0.6f;
    float32 wait_before_switch_seconds = 1.0f;
    float32 trail_step          = 16.0f;
    uint32 trail_points         = 32;
    float32 yield_range         = 50.0f;
    float32 yield_aside         = 30.0f;

    [[nodiscard]] auto operator==(const brain_crowd&) const -> bool = default;
};

struct brain_wish final {
    std::optional<vec3f> go_to;
    std::optional<vec3f> face;
    bool strike = false;
    bool heavy    = false;
    bool charge   = false;
    bool guard    = false;
    bool opens_attack = false;
    bool back_off = false;
    bool draw     = false;
    std::optional<vec3f> aim_at;
    std::optional<input_action> skill;
    std::optional<vec3f> dodge_from;
};

struct brain_component final {
    [[nodiscard]] auto get_profile() const -> const brain_profile& {
        return profile_;
    }

    [[nodiscard]] auto get_state() const -> brain_state {
        return state_;
    }

    [[nodiscard]] auto get_target() const -> ecs::entity {
        return target_;
    }

    [[nodiscard]] auto get_leader() const -> ecs::entity {
        return leader_;
    }

    [[nodiscard]] auto get_strike_count() const -> uint32 {
        return strikes_;
    }

    [[nodiscard]] auto get_skill_count() const -> uint32 {
        return skills_used_;
    }

    [[nodiscard]] auto holds_token() const -> bool {
        return has_token_;
    }

    [[nodiscard]] auto comes_from_the_side() const -> bool {
        return flanks_;
    }

    [[nodiscard]] auto seeks_fire_spot() const -> bool {
        return has_fire_spot_;
    }

    [[nodiscard]] auto get_shot_count() const -> uint32 {
        return shots_;
    }

    [[nodiscard]] auto get_guard_count() const -> uint32 {
        return guards_;
    }

    [[nodiscard]] auto get_retreat_count() const -> uint32 {
        return retreats_;
    }

    [[nodiscard]] auto sees_target() const -> bool {
        return sees_;
    }

    [[nodiscard]] auto get_last_seen() const -> const vec3f& {
        return last_seen_;
    }

    [[nodiscard]] auto get_path() const -> std::span<const vec3f> {
        return path_;
    }

    [[nodiscard]] auto walks_directly() const -> bool {
        return path_direct_;
    }

private:
    friend class brain_system;

    brain_profile profile_;
    ecs::entity target_;
    ecs::entity leader_;
    uint32 follow_rank_ = 0;
    std::optional<vec3f> follow_offset_;
    std::optional<vec3f> idle_face_;
    uint32 follow_rolls_  = 0;
    uint32 idle_rolls_    = 0;
    float32 idle_left_    = 0.0f;
    float32 shuffle_left_ = 0.0f;
    bool shuffling_       = false;
    vec3f last_seen_{0.0f, 0.0f, 0.0f};
    vec3f path_goal_{0.0f, 0.0f, 0.0f};
    vec3f ring_anchor_{0.0f, 0.0f, 0.0f};
    vec3f fire_spot_{0.0f, 0.0f, 0.0f};
    std::vector<vec3f> path_;
    std::size_t path_at_      = 0;
    float32 path_wait_        = 0.0f;
    float32 follow_wait_      = 0.0f;
    float32 unseen_seconds_   = 0.0f;
    float32 sense_wait_       = 0.0f;
    float32 wait_left_        = 0.0f;
    float32 guard_left_       = 0.0f;
    float32 look_yaw_degrees_ = 0.0f;
    uint32 strikes_           = 0;
    uint32 plain_strikes_     = 0;
    uint32 series_            = 0;
    uint32 threat_id_         = 0;
    uint32 guards_            = 0;
    uint32 retreats_          = 0;
    float32 react_left_       = 0.0f;
    float32 aim_left_         = 0.0f;
    float32 draw_wait_        = 0.0f;
    float32 hold_left_        = 0.0f;
    float32 line_flip_seconds_ = 0.0f;
    bool line_clear_          = true;
    bool fleeing_             = false;
    bool closing_             = false;
    float32 look_pitch_degrees_ = 0.0f;
    uint32 shots_             = 0;
    uint32 loosed_before_     = 0;
    float32 settle_left_      = 0.0f;
    float32 spot_wait_        = 0.0f;
    float32 spacing_seconds_  = 0.0f;
    float32 token_rest_       = 0.0f;
    float32 token_wait_       = 0.0f;
    float32 charge_left_      = 0.0f;
    float32 dodge_rest_left_  = 0.0f;
    float32 retarget_left_    = 0.0f;
    float32 skill_wait_       = 0.0f;
    uint32 skills_used_       = 0;
    int32 ring_slot_          = -1;
    int32 anchored_slot_      = -1;
    float32 ring_delay_       = 0.0f;
    float32 approach_yaw_     = 0.0f;
    float32 retreat_left_     = 0.0f;
    input_action_mask held_   = 0;
    brain_state state_        = brain_state::idle;
    bool guards_this_         = false;
    bool guard_walks_         = false;
    bool has_token_           = false;
    bool ring_anchored_       = false;
    bool flanks_              = false;
    bool spacing_             = false;
    bool drawing_             = false;
    bool loosing_             = false;
    bool has_fire_spot_       = false;
    bool retreat_owed_        = false;
    bool charging_            = false;
    bool catching_up_         = false;
    bool combo_owed_          = false;
    bool sees_                = false;
    bool path_direct_         = false;
    bool path_known_          = false;
    bool path_short_          = false;
};

class brain_system final {
public:
    static constexpr std::string_view system_name = "brain";

    explicit brain_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter, const brain_profile& profile = {}) -> void;
    auto revoke(ecs::entity fighter) -> void;
    auto follow(ecs::entity fighter, ecs::entity leader) -> void;

    [[nodiscard]] auto paths() -> path_search& {
        return paths_;
    }

    [[nodiscard]] auto crowd() -> brain_crowd& {
        return crowd_;
    }

private:
    struct seen_fighter {
        ecs::entity fighter;
        vec3f position;
        vec3f facing{0.0f, 0.0f, 1.0f};
        uint8 side = 0;
    };

    enum class threat_kind : uint8 {
        none,
        strike,
        charge,
        shot,
    };

    struct threat {
        threat_kind kind = threat_kind::none;
        uint32 id        = 0;
    };

    struct turn_claim {
        brain_component* mind = nullptr;
        ecs::entity brain;
        ecs::entity target;
        vec3f position{0.0f, 0.0f, 0.0f};
        vec3f target_position{0.0f, 0.0f, 0.0f};
        float32 away = 0.0f;
    };

    struct leader_trail {
        ecs::entity leader;
        std::vector<vec3f> points;
        bool followed = false;
    };

    struct target_turns {
        ecs::entity target;
        uint32 taken = 0;
    };

    struct written_frame {
        ecs::entity fighter;
        input_frame frame;
    };

    auto sense_(ecs::entity ent, brain_component& mind, float32 delta_time) const -> void;
    [[nodiscard]] auto notices_(
        const seen_fighter& self, const seen_fighter& other, const brain_profile& profile, bool known
    ) const -> bool;
    [[nodiscard]] auto clear_between_(const vec3f& from, const vec3f& to) const -> bool;
    [[nodiscard]] auto threat_from_(
        const seen_fighter& self, const seen_fighter& target, const brain_profile& profile
    ) const -> threat;
    [[nodiscard]] auto ally_in_the_way_(
        const seen_fighter& self, const seen_fighter& target, float32 lane_width
    ) const -> bool;
    [[nodiscard]] auto walker_of_(ecs::entity ent) const -> walker_shape;
    auto share_turns_(float32 delta_time) -> void;
    auto spread_waiting_(float32 delta_time) -> void;
    auto lay_trails_() -> void;
    [[nodiscard]] auto within_leash_(const brain_component& mind, const vec3f& at) const -> bool;
    [[nodiscard]] auto follow_(ecs::entity ent, brain_component& mind, float32 delta_time) const
        -> brain_wish;
    auto choose_skill_(
        ecs::entity ent, brain_component& mind, brain_wish& wish, float32 delta_time
    ) const -> void;
    [[nodiscard]] auto trail_spot_(ecs::entity leader, uint32 rank) const -> std::optional<vec3f>;
    [[nodiscard]] auto ring_spot_(const vec3f& centre, int32 slot, ecs::entity brain) const -> vec3f;
    auto note_crowd_(ecs::entity ent) -> void;
    [[nodiscard]] auto decide_melee_(ecs::entity ent, brain_component& mind, float32 delta_time) const
        -> brain_wish;
    [[nodiscard]] auto decide_ranged_(ecs::entity ent, brain_component& mind, float32 delta_time)
        -> brain_wish;
    [[nodiscard]] auto arc_aim_(
        const seen_fighter& self, const seen_fighter& target, float32 lead_share
    ) const -> vec3f;
    [[nodiscard]] auto fire_line_(const vec3f& feet, const seen_fighter& target) const -> bool;
    [[nodiscard]] auto fire_spot_near_(
        ecs::entity ent, const seen_fighter& self, const seen_fighter& target, const brain_profile& profile,
        float32 least_range
    ) const -> std::optional<vec3f>;
    [[nodiscard]] auto steer_(
        ecs::entity ent, brain_component& mind, const brain_wish& wish, float32 delta_time
    ) -> input_frame;
    [[nodiscard]] auto way_to_(
        ecs::entity ent, brain_component& mind, const vec3f& goal, float32 delta_time
    ) -> std::optional<vec3f>;

    [[nodiscard]] auto place_of_(ecs::entity fighter) const -> const seen_fighter*;
    auto run_search_() -> void;
    [[nodiscard]] auto pace_behind_(
        ecs::entity ent, brain_component& mind, const seen_fighter& self, const vec3f& heading,
        float32 delta_time
    ) const -> float32;

    ecs::world* world_;
    path_search paths_;
    brain_crowd crowd_;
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
    std::vector<written_frame> frames_;
    ecs::tick_event_cursor blow_cursor_;
    std::span<const blow_outcome> blows_;
};

}  // namespace vw::game
