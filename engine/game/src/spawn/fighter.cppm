export module vw.game:spawn.fighter;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :humanoid.body;
import :humanoid.dodge;
import :effects;
import :equipment;
import :loot;
import :moves.table;
import :moves.sword;
import :moves.shield;
import :moves.unarmed;
import :moves.bow;
import :combat.rules;
import :combat.resource;

// см. docs/ENGINE.md#слои-бойца
export namespace vw::game {

class fighter_system;

enum class loadout : uint8 {
    unarmed,
    melee,
    bow,
};

enum class class_kind : uint8 {
    none,
    warrior,
    archer,
};

// см. docs/ENGINE.md#класс
struct class_spec final {
    resource_kind resource = resource_kind::none;
    loadout arms           = loadout::unarmed;
    dodge_kind dodge       = dodge_kind::roll;
    poise steadiness       = poise::none;
    float32 armor          = 0.0f;
    int32 health           = 100;

    [[nodiscard]] auto operator==(const class_spec&) const -> bool = default;
};

struct class_table final {
    class_spec warrior{
        .resource   = resource_kind::rage,
        .arms       = loadout::melee,
        .dodge      = dodge_kind::dash,
        .steadiness = poise::steady,
        .armor      = 28.0f,
        .health     = 100,
    };
    class_spec archer{
        .resource   = resource_kind::energy,
        .arms       = loadout::bow,
        .dodge      = dodge_kind::roll,
        .steadiness = poise::none,
        .armor      = 17.0f,
        .health     = 100,
    };

    [[nodiscard]] auto operator==(const class_table&) const -> bool = default;
};

struct class_component final {
    [[nodiscard]] auto get_kind() const -> class_kind {
        return kind_;
    }

private:
    friend class fighter_system;

    class_kind kind_ = class_kind::none;
};

struct fighter_recipe final {
    std::string_view body = humanoid_prefab;
    loadout arms          = loadout::unarmed;
    bool dodges           = true;
    faction side          = faction::players;
    int32 health          = 100;
    float32 shield_block  = 30.0f;
    float32 shield_guard  = 120.0f;
    bool parries          = true;
    move_table moves;
    combat_stats_component stats{
        .weapon_damage  = 10.0f,
        .main_attribute = 0.0f,
        .armor          = 28.0f,
        .crit_chance    = 0.05f,
        .tier           = 1,
        .steadiness     = poise::steady,
        .aims_at_zones  = true,
    };
    // см. docs/ENGINE.md#смерть-и-попадание
    voxel innards = voxels::red[5];
    // см. docs/ENGINE.md#выпадение-с-убитого
    std::string_view kind;
    loot_rank rank = loot_rank::common;
    // см. docs/physics-plan.md#7-существа-в-решателе
    float32 mass = 60.0f;
};

inline constexpr fighter_recipe skeleton_recipe{
    .body   = "p_skeleton",
    .arms   = loadout::melee,
    .dodges = false,
    .side   = faction::undead,
    .health = 40,
    .shield_block = 8.0f,
    .shield_guard = 40.0f,
    .parries = false,
    .moves  = skeleton_moves,
    .stats  = {
        .weapon_damage  = 26.0f,
        .main_attribute = 0.0f,
        .armor          = 0.0f,
        .crit_chance    = 0.0f,
        .tier           = 1,
        .steadiness     = poise::none,
        .aims_at_zones  = false,
    },
    .innards = voxels::gray[16],
    .kind    = "skeleton",
};

inline constexpr fighter_recipe skeleton_archer_recipe{
    .body   = "p_skeleton",
    .arms   = loadout::bow,
    .dodges = false,
    .side   = faction::undead,
    .health = 32,
    .parries = false,
    .moves  = skeleton_moves,
    .stats  = {
        .weapon_damage  = 10.0f,
        .main_attribute = 0.0f,
        .armor          = 0.0f,
        .crit_chance    = 0.0f,
        .tier           = 1,
        .steadiness     = poise::none,
        .aims_at_zones  = false,
    },
    .innards = voxels::gray[16],
    .kind    = "skeleton",
};

struct fighter_component final {
    [[nodiscard]] auto get_loadout() const -> loadout {
        return loadout_;
    }

    [[nodiscard]] auto get_innards() const -> voxel {
        return innards_;
    }

    [[nodiscard]] auto get_kind() const -> std::string_view {
        return kind_;
    }

    [[nodiscard]] auto get_rank() const -> loot_rank {
        return rank_;
    }

    [[nodiscard]] auto get_mass() const -> float32 {
        return mass_;
    }

private:
    friend class fighter_system;

    voxel innards_ = voxels::red[5];
    std::string kind_;
    loot_rank rank_ = loot_rank::common;
    float32 mass_   = 60.0f;

    loadout loadout_      = loadout::unarmed;
    float32 shield_block_ = 0.0f;
    float32 shield_guard_ = 0.0f;
    bool parries_         = true;
    move_table moves_;
};

// см. docs/ENGINE.md#числа-из-вещей
struct held_kit final {
    item_kind weapon         = item_kind::none;
    item_kind offhand        = item_kind::none;
    float32 block_threshold  = 0.0f;
    float32 block_durability = 0.0f;

    [[nodiscard]] auto operator==(const held_kit&) const -> bool = default;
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

    [[nodiscard]] auto resource() const -> const resource_component& {
        return part_<resource_component>();
    }

    [[nodiscard]] auto cooldowns() const -> const cooldown_component& {
        return part_<cooldown_component>();
    }

    [[nodiscard]] auto cls() const -> class_kind {
        return part_<class_component>().get_kind();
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

    [[nodiscard]] auto effects() const -> const effects_component& {
        return part_<effects_component>();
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
    auto hold(ecs::entity fighter, const held_kit& kit) -> void;
    auto become(ecs::entity fighter, class_kind wanted) -> void;

    [[nodiscard]] auto classes() -> class_table& {
        return classes_;
    }

private:
    ecs::world* world_;
    class_table classes_;
};

}  // namespace vw::game
