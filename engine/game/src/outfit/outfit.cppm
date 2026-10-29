export module vw.game:outfit;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import :equipment;
import :input.mapper;
import :items;
import :spawn.fighter;
import :classes;

// см. docs/ENGINE.md#сумка-и-надетое
export namespace vw::game {

class outfit_system;

struct inventory_component final {
    static constexpr std::size_t most_slots = 16;

    [[nodiscard]] auto get_bag() const -> std::span<const std::optional<item>> {
        return {bag_.data(), open_count_};
    }

    [[nodiscard]] auto free_slots() const -> std::size_t {
        return static_cast<std::size_t>(
            std::ranges::count_if(get_bag(), [](const std::optional<item>& one) { return !one.has_value(); })
        );
    }

private:
    friend class outfit_system;

    [[nodiscard]] auto slots_() -> std::span<std::optional<item>> {
        return {bag_.data(), open_count_};
    }

    std::array<std::optional<item>, most_slots> bag_{};
    std::size_t open_count_ = 0;
};

struct outfit_component final {
    static constexpr std::size_t pocket_count = 4;
    static constexpr std::array<input_action, pocket_count> pocket_actions{
        input_action::pocket_1, input_action::pocket_2, input_action::pocket_3, input_action::pocket_4,
    };

    [[nodiscard]] auto get_worn(item_slot slot) const -> const std::optional<item>& {
        return worn_[std::to_underlying(slot)];
    }

    // см. docs/ENGINE.md#карманы
    [[nodiscard]] auto get_pocket(std::size_t index) const -> const std::optional<item>& {
        return pockets_[index];
    }

    [[nodiscard]] auto get_open_pockets() const -> std::size_t {
        return open_pockets_;
    }

    [[nodiscard]] auto get_load() const -> float32 {
        return load_;
    }

    [[nodiscard]] auto get_capacity() const -> float32 {
        return capacity_;
    }

    [[nodiscard]] auto get_vitality() const -> float32 {
        return vitality_;
    }

    [[nodiscard]] auto get_pace() const -> float32 {
        return pace_;
    }

private:
    friend class outfit_system;

    std::array<std::optional<item>, item_slot_count> worn_{};
    std::array<std::array<ecs::entity, 2>, item_slot_count> shown_{};
    std::array<std::optional<uint32>, item_slot_count> shown_kinds_{};
    std::optional<held_kit> held_;
    std::array<std::optional<item>, pocket_count> pockets_{};
    std::size_t open_pockets_ = 1;
    float32 load_     = 0.0f;
    float32 capacity_ = 0.0f;
    float32 vitality_ = 0.0f;
    float32 pace_     = 1.0f;
};

enum class wear_refusal : uint8 {
    nothing_there,
    not_for_class,
    no_room,
    not_a_wearer,
    not_worn,
    not_pocketable,
    locked,
};

enum class pocket_refusal : uint8 {
    locked,
    empty,
    full_health,
    cannot_act,
};

class outfit_system final {
public:
    static constexpr std::string_view system_name = "outfit";
    using outcome = std::expected<void, wear_refusal>;

    outfit_system(ecs::world& w, item_catalog catalog);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter) -> void;
    auto give(ecs::entity fighter, const item& given, std::optional<std::size_t> into = std::nullopt) -> uint32;
    [[nodiscard]] auto room_for(ecs::entity fighter, const item& given) const -> uint32;
    [[nodiscard]] auto count_of(ecs::entity fighter, uint32 kind) const -> uint32;
    auto spend(ecs::entity fighter, uint32 kind, uint32 count) -> bool;
    auto wear(ecs::entity fighter, std::size_t bag_index) -> outcome;
    auto take_off(ecs::entity fighter, item_slot slot, std::optional<std::size_t> into = std::nullopt) -> outcome;
    auto shift(ecs::entity fighter, std::size_t from, std::size_t to) -> bool;
    auto discard(ecs::entity fighter, std::size_t bag_index) -> std::optional<item>;
    auto discard(ecs::entity fighter, item_slot slot) -> std::expected<item, wear_refusal>;
    auto open_pockets(ecs::entity fighter, std::size_t count) -> void;
    auto stow(ecs::entity fighter, std::size_t bag_index, std::size_t pocket) -> outcome;
    auto unstow(ecs::entity fighter, std::size_t pocket, std::optional<std::size_t> into = std::nullopt) -> outcome;
    auto shift_pocket(ecs::entity fighter, std::size_t from, std::size_t to) -> outcome;
    auto discard_pocket(ecs::entity fighter, std::size_t pocket) -> std::optional<item>;
    auto use_pocket(ecs::entity fighter, std::size_t pocket) -> std::expected<void, pocket_refusal>;
    auto start_as(ecs::entity fighter, class_kind cls) -> void;
    auto spill(ecs::entity fighter) -> std::vector<item>;
    auto dress_as(ecs::entity fighter, class_kind cls) -> void;
    auto refresh(ecs::entity fighter) -> void;

    [[nodiscard]] auto catalog() const -> const item_catalog& {
        return catalog_;
    }

private:
    auto show_(ecs::entity fighter, outfit_component& outfit) -> void;
    [[nodiscard]] auto slots_with_(const std::optional<item>& pack) const -> std::size_t;
    auto shrink_(inventory_component& bag, std::size_t open) -> void;
    auto top_up_pockets_(outfit_component& outfit, const item& given) const -> uint32;
    auto give_to_bag_(ecs::entity fighter, const item& given, std::optional<std::size_t> into) -> uint32;
    [[nodiscard]] auto gear_of_(class_kind cls) const -> const class_gear&;

    struct pocket_press final {
        ecs::entity fighter;
        std::size_t pocket = 0;
    };

    ecs::world* world_;
    item_catalog catalog_;
    std::vector<pocket_press> pressed_;
};

}  // namespace vw::game
