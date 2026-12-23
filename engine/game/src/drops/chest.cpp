module vw.game;

import std;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::game {

chest_system::chest_system(
    ecs::world& w, ::vw::content::asset_storage& assets
)
    : world_{&w}, assets_{&assets} {}

auto chest_system::update(
    float32
) -> void {
    for (const interaction_use& use : world_->tick_events<interaction_use>(use_cursor_)) {
        if (world_->has<chest_component>(use.target)) {
            static_cast<void>(open(use.actor, use.target));
        }
    }
    spill_broken_();
}

auto chest_system::fill_(
    chest_component& chest, ecs::entity opener
) -> void {
    if (chest.rolled) {
        return;
    }
    chest.rolled = true;
    const loot_source source{.origin = loot_origin::chest, .who = chest.kind, .tier = chest.tier};
    std::optional<dice> seeded;
    if (chest.loot_seed) {
        seeded.emplace(*chest.loot_seed, dice_stream::loot);
    }
    const auto rolled = seeded ?
        world_->system<loot_drop_system>().roll(source, opener, *seeded) :
        world_->system<loot_drop_system>().roll(source, opener);
    for (const item& thing : rolled) {
        static_cast<void>(put_(chest, thing, std::nullopt));
    }
}

auto chest_system::spill_broken_() -> void {
    auto* grid = world_->system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return;
    }
    for (const ecs::entity broken : grid->take_broken_fixtures()) {
        auto* held         = world_->registry().try_get<chest_component>(broken);
        const auto* placed = world_->try_get<ecs::transform_component>(broken);
        if (held == nullptr || placed == nullptr) {
            continue;
        }
        fill_(*held, ecs::invalid_entity);
        std::vector<item> things;
        for (const auto& one : held->contents) {
            if (one) {
                things.push_back(*one);
            }
        }
        auto& ground = world_->system<ground_item_system>();
        ground.scatter(
            placed->get_position() + vec3f{0.0f, ground.tuning().loot_height, 0.0f}, things
        );
        std::vector<ecs::entity> parts;
        if (const auto* links = world_->try_get<ecs::hierarchy_component>(broken)) {
            parts.assign(links->children.begin(), links->children.end());
        }
        for (const ecs::entity part : parts) {
            world_->destroy(part);
        }
        world_->destroy(broken);
    }
}

auto chest_system::make_chest(
    ecs::entity chest, std::string_view prefab, uint32 tier, std::string_view kind
) -> void {
    chest_component made;
    made.kind = std::string{kind};
    made.tier = std::max(tier, 1U);
    world_->modify(chest).with<chest_component>(std::move(made));

    if (const auto* described = assets_->get_prefab(prefab)) {
        world_->modify(chest)
            .with<ecs::animation_player_component>()
            .with<ecs::animation_fsm_component>();
        for (std::size_t layer = 0; layer < described->fsm_refs.size(); ++layer) {
            if (const auto* data = assets_->get_fsm(described->fsm_refs[layer])) {
                auto& machines = world_->edit<ecs::animation_fsm_component>(chest);
                machines.add_machine(layer, assets_->make_fsm(*data));
                machines.declare_parameters(*data);
            }
        }
    }

    world_->edit<ecs::spatial_component>(chest).layer = ecs::spatial_layer::fixture;
    world_->system<interaction_system>().offer(chest);
}

auto chest_system::open(
    ecs::entity opener, ecs::entity chest
) -> bool {
    auto* held = world_->registry().try_get<chest_component>(chest);
    if (held == nullptr) {
        return false;
    }
    held->opened = true;
    show_lid_(chest, true);
    fill_(*held, opener);
    world_->post_tick_event(tick_chest_open{.opener = opener, .chest = chest});
    return true;
}

auto chest_system::close(
    ecs::entity chest
) -> void {
    if (auto* held = world_->registry().try_get<chest_component>(chest)) {
        held->opened = false;
        show_lid_(chest, false);
    }
}

auto chest_system::show_lid_(
    ecs::entity chest, bool open
) -> void {
    if (world_->has<ecs::animation_fsm_component>(chest)) {
        world_->edit<ecs::animation_fsm_component>(chest).set_parameter(
            tuning_.lid_open_parameter, open ? 1.0f : 0.0f
        );
    }
}

auto chest_system::room_in_(
    const chest_component& chest, const item& thing
) const -> uint32 {
    const uint32 limit = std::max(world_->resource<item_catalog>().kind(thing.kind).stack.bag, 1U);
    uint32 room        = 0;
    for (const auto& one : chest.contents) {
        if (!one) {
            room += limit;
        } else if (limit > 1 && one->kind == thing.kind && one->count < limit) {
            room += limit - one->count;
        }
    }
    return std::min(room, thing.count);
}

auto chest_system::put_(
    chest_component& chest, const item& thing, std::optional<std::size_t> into
) -> uint32 {
    const uint32 limit = std::max(world_->resource<item_catalog>().kind(thing.kind).stack.bag, 1U);
    uint32 left        = thing.count;
    const auto pour    = [&](std::optional<item>& slot) {
        if (left == 0) {
            return;
        }
        if (!slot) {
            item put  = thing;
            put.count = std::min(left, limit);
            slot      = put;
            left -= put.count;
        } else if (limit > 1 && slot->kind == thing.kind && slot->count < limit) {
            const uint32 moved = std::min(limit - slot->count, left);
            slot->count += moved;
            left -= moved;
        }
    };
    if (into && *into < chest.contents.size()) {
        pour(chest.contents[*into]);
    }
    if (limit > 1) {
        for (auto& slot : chest.contents) {
            if (slot) {
                pour(slot);
            }
        }
    }
    for (auto& slot : chest.contents) {
        if (!slot) {
            pour(slot);
        }
    }
    return thing.count - left;
}

auto chest_system::take(
    ecs::entity taker, ecs::entity chest, std::size_t index, std::optional<std::size_t> into
) -> uint32 {
    auto* held = world_->registry().try_get<chest_component>(chest);
    if (held == nullptr || index >= held->contents.size() || !held->contents[index]) {
        return 0;
    }
    auto& slot         = held->contents[index];
    const uint32 taken = world_->system<outfit_system>().give(taker, *slot, into);
    slot->count -= taken;
    if (slot->count == 0) {
        slot.reset();
    }
    return taken;
}

auto chest_system::store(
    ecs::entity giver, std::size_t bag_index, ecs::entity chest, std::optional<std::size_t> into
) -> uint32 {
    auto* held      = world_->registry().try_get<chest_component>(chest);
    const auto* bag = world_->try_get<inventory_component>(giver);
    if (held == nullptr || bag == nullptr || bag_index >= bag->get_bag().size() ||
        !bag->get_bag()[bag_index]) {
        return 0;
    }
    auto& outfit        = world_->system<outfit_system>();
    const auto given    = outfit.discard(giver, bag_index);
    const uint32 stored = put_(*held, *given, into);
    if (stored < given->count) {
        item back  = *given;
        back.count = given->count - stored;
        static_cast<void>(outfit.give(giver, back, bag_index));
    }
    return stored;
}

auto chest_system::store(
    ecs::entity giver, item_slot slot, ecs::entity chest, std::optional<std::size_t> into
) -> uint32 {
    auto* held         = world_->registry().try_get<chest_component>(chest);
    const auto* outfit = world_->try_get<outfit_component>(giver);
    if (held == nullptr || outfit == nullptr || !outfit->get_worn(slot)) {
        return 0;
    }
    const item& worn = *outfit->get_worn(slot);
    if (room_in_(*held, worn) < worn.count) {
        return 0;
    }
    const auto given = world_->system<outfit_system>().discard(giver, slot);
    if (!given) {
        return 0;
    }
    return put_(*held, *given, into);
}

auto chest_system::shift(
    ecs::entity chest, std::size_t from, std::size_t to
) -> bool {
    auto* held = world_->registry().try_get<chest_component>(chest);
    if (held == nullptr || from >= held->contents.size() || to >= held->contents.size() ||
        from == to || !held->contents[from]) {
        return false;
    }
    auto& source = held->contents[from];
    auto& target = held->contents[to];
    const uint32 limit =
        std::max(world_->resource<item_catalog>().kind(source->kind).stack.bag, 1U);
    if (target && limit > 1 && target->kind == source->kind && target->count < limit) {
        const uint32 moved = std::min(limit - target->count, source->count);
        target->count += moved;
        source->count -= moved;
        if (source->count == 0) {
            source.reset();
        }
    } else {
        std::swap(source, target);
    }
    return true;
}

auto chest_system::take_out(
    ecs::entity chest, std::size_t index
) -> std::optional<item> {
    auto* held = world_->registry().try_get<chest_component>(chest);
    if (held == nullptr || index >= held->contents.size()) {
        return std::nullopt;
    }
    return std::exchange(held->contents[index], std::nullopt);
}

namespace {

class state_writer {
public:
    template <typename T>
    auto put(
        T value
    ) -> void {
        const auto bits = std::bit_cast<std::array<uint8, sizeof(T)>>(value);
        bytes.insert(bytes.end(), bits.begin(), bits.end());
    }

    std::vector<uint8> bytes;
};

class state_reader {
public:
    explicit state_reader(
        std::span<const uint8> from
    )
        : bytes_{from} {}

    template <typename T>
    auto take(
        T& value
    ) -> bool {
        if (bytes_.size() - at_ < sizeof(T)) {
            return false;
        }
        std::array<uint8, sizeof(T)> bits{};
        std::ranges::copy(bytes_.subspan(at_, sizeof(T)), bits.begin());
        value = std::bit_cast<T>(bits);
        at_ += sizeof(T);
        return true;
    }

    auto take_text(
        std::string& text
    ) -> bool {
        uint16 length = 0;
        if (!take(length) || bytes_.size() - at_ < length) {
            return false;
        }
        text.assign(reinterpret_cast<const char*>(bytes_.data() + at_), length);
        at_ += length;
        return true;
    }

    [[nodiscard]] auto done() const -> bool {
        return at_ == bytes_.size();
    }

private:
    std::span<const uint8> bytes_;
    std::size_t at_ = 0;
};

}  // namespace

// см. docs/architecture/world.md#хранилище-мира
auto encode_chest_state(
    const chest_component& chest
) -> std::vector<uint8> {
    state_writer out;
    out.put(static_cast<uint16>(chest.kind.size()));
    out.bytes.insert(out.bytes.end(), chest.kind.begin(), chest.kind.end());
    out.put(chest.tier);
    const uint8 flags =
        (chest.opened ? 1U : 0U) | (chest.rolled ? 2U : 0U) | (chest.loot_seed ? 4U : 0U);
    out.put(flags);
    out.put(chest.loot_seed.value_or(0));
    for (const auto& slot : chest.contents) {
        out.put(static_cast<uint8>(slot ? 1U : 0U));
        if (!slot) {
            continue;
        }
        out.put(slot->kind);
        out.put(slot->count);
        out.put(std::to_underlying(slot->rarity));
        out.put(slot->damage);
        out.put(slot->armor);
        out.put(slot->block_threshold);
        out.put(slot->block_durability);
        out.put(std::to_underlying(slot->attribute));
        out.put(slot->main_attribute);
        out.put(slot->vitality_bonus);
        out.put(slot->crit_chance);
    }
    return std::move(out.bytes);
}

auto decode_chest_state(
    std::span<const uint8> bytes, uint16 version, chest_component& chest
) -> bool {
    if (version != chest_state_version) {
        return false;
    }
    state_reader in{bytes};
    chest_component read;
    uint8 flags = 0;
    uint64 seed = 0;
    if (!in.take_text(read.kind) || !in.take(read.tier) || !in.take(flags) || !in.take(seed)) {
        return false;
    }
    read.opened = (flags & 1U) != 0;
    read.rolled = (flags & 2U) != 0;
    if ((flags & 4U) != 0) {
        read.loot_seed = seed;
    }
    for (auto& slot : read.contents) {
        uint8 present = 0;
        if (!in.take(present)) {
            return false;
        }
        if (present == 0) {
            continue;
        }
        item thing;
        std::underlying_type_t<item_rarity> rarity       = 0;
        std::underlying_type_t<attribute_kind> attribute = 0;
        if (!in.take(thing.kind) || !in.take(thing.count) || !in.take(rarity) ||
            !in.take(thing.damage) || !in.take(thing.armor) || !in.take(thing.block_threshold) ||
            !in.take(thing.block_durability) || !in.take(attribute) ||
            !in.take(thing.main_attribute) || !in.take(thing.vitality_bonus) ||
            !in.take(thing.crit_chance)) {
            return false;
        }
        thing.rarity    = static_cast<item_rarity>(rarity);
        thing.attribute = static_cast<attribute_kind>(attribute);
        slot            = thing;
    }
    if (!in.done()) {
        return false;
    }
    chest = std::move(read);
    return true;
}

auto register_chest_state(
    ecs::fixture_state_codecs& codecs
) -> void {
    codecs.register_for<chest_component>(
        std::string{chest_state_tag}, chest_state_version, encode_chest_state, decode_chest_state
    );
}

}  // namespace vw::game
