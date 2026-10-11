export module vw.game:spawn.fighter;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :humanoid.body;
import :humanoid.dodge;
import :equipment;
import :moves.sword;
import :moves.shield;
import :moves.unarmed;
import :moves.bow;
import :combat.rules;

// см. docs/ENGINE.md#слои-бойца
export namespace vw::game {

class fighter_system;

enum class loadout : uint8 {
    unarmed,
    melee,
    bow,
};

struct fighter_recipe final {
    std::string_view body = humanoid_prefab;
    loadout arms          = loadout::unarmed;
    bool dodges           = true;
    faction side          = faction::players;
    int32 health          = 100;
    float32 shield_block  = 30.0f;
    float32 shield_guard  = 120.0f;
    combat_stats_component stats{
        .weapon_damage  = 10.0f,
        .main_attribute = 0.0f,
        .armor          = 28.0f,
        .crit_chance    = 0.05f,
        .tier           = 1,
        .steadiness     = poise::steady,
        .aims_at_zones  = true,
    };
};

inline constexpr fighter_recipe skeleton_recipe{
    .body   = "p_skeleton",
    .arms   = loadout::melee,
    .dodges = false,
    .side   = faction::undead,
    .health = 40,
    .shield_block = 8.0f,
    .shield_guard = 40.0f,
    .stats  = {
        .weapon_damage  = 26.0f,
        .main_attribute = 0.0f,
        .armor          = 0.0f,
        .crit_chance    = 0.0f,
        .tier           = 1,
        .steadiness     = poise::none,
        .aims_at_zones  = false,
    },
};

struct fighter_component final {
    [[nodiscard]] auto get_loadout() const -> loadout {
        return loadout_;
    }

private:
    friend class fighter_system;

    loadout loadout_      = loadout::unarmed;
    float32 shield_block_ = 0.0f;
    float32 shield_guard_ = 0.0f;
};

struct fighter_view final {
    fighter_view(const ecs::world& w, ecs::entity ent) : world_{&w}, fighter_{ent} {}

    [[nodiscard]] auto body() const -> const humanoid_component& {
        return part_<humanoid_component>();
    }

    [[nodiscard]] auto dodge() const -> const dodge_component& {
        return part_<dodge_component>();
    }

    [[nodiscard]] auto hands() const -> const equipment_component& {
        return part_<equipment_component>();
    }

    [[nodiscard]] auto sword() const -> const sword_moves_component& {
        return part_<sword_moves_component>();
    }

    [[nodiscard]] auto guard() const -> const guard_component& {
        return part_<guard_component>();
    }

    [[nodiscard]] auto fists() const -> const unarmed_moves_component& {
        return part_<unarmed_moves_component>();
    }

    [[nodiscard]] auto shield() const -> const shield_moves_component& {
        return part_<shield_moves_component>();
    }

    [[nodiscard]] auto bow() const -> const bow_moves_component& {
        return part_<bow_moves_component>();
    }

    [[nodiscard]] auto kit() const -> const fighter_component& {
        return part_<fighter_component>();
    }

    [[nodiscard]] auto vigor() const -> const health_component& {
        return part_<health_component>();
    }

private:
    template <typename Part>
    [[nodiscard]] auto part_() const -> const Part& {
        static const Part absent{};
        const auto* found = world_->try_get<Part>(fighter_);
        return found != nullptr ? *found : absent;
    }

    const ecs::world* world_;
    ecs::entity fighter_;
};

struct fighter_tuning final {
    explicit fighter_tuning(ecs::world& w) : world_{&w} {}

    [[nodiscard]] auto body() const -> humanoid_tuning&;
    [[nodiscard]] auto dodge() const -> dodge_tuning&;
    [[nodiscard]] auto sword() const -> sword_tuning&;
    [[nodiscard]] auto bow() const -> bow_tuning&;

private:
    ecs::world* world_;
};

class fighter_system final {
public:
    static constexpr std::string_view system_name = "fighter";

    explicit fighter_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    [[nodiscard]] auto spawn(const fighter_recipe& recipe = {}) -> ecs::entity;
    auto arm(ecs::entity fighter, loadout wanted) -> void;
    auto give(ecs::entity fighter, item_kind item) -> void;

private:
    struct pending_loadout {
        ecs::entity fighter;
        loadout wanted;
    };

    ecs::world* world_;
    std::vector<pending_loadout> arming_;
};

}  // namespace vw::game
