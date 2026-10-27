module vw.game;

import std;
import vw.core;

namespace vw::game {

namespace {

constexpr std::array<std::string_view, item_slot_count + 1> slot_names{
    "head", "body", "hands", "feet", "weapon", "offhand", "back", "none",
};
constexpr std::array<std::string_view, item_rarity_count> rarity_names{"common", "uncommon", "rare"};
constexpr std::array<std::string_view, armor_line_count> line_names{"none", "medium", "heavy"};
constexpr std::array<std::string_view, attribute_kind_count> attribute_names{
    "none", "strength", "agility",
};

using outcome = std::expected<void, std::string>;

auto failure(const json::cursor& at, std::string_view message) -> std::unexpected<std::string> {
    return std::unexpected{std::format("{}: {}", at.path(), message)};
}

template <std::size_t Count>
auto index_of(const std::array<std::string_view, Count>& names, std::string_view name) -> std::optional<std::size_t> {
    const auto found = std::ranges::find(names, name);
    if (found == names.end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(found - names.begin());
}

template <std::size_t Count>
auto one_of(const json::cursor& at, const std::array<std::string_view, Count>& names)
    -> std::expected<std::size_t, std::string> {
    const auto text = at.string();
    if (!text) {
        return std::unexpected{json::describe(text.error())};
    }
    const auto found = index_of(names, *text);
    if (!found) {
        return failure(at, std::format("'{}' is not known here", *text));
    }
    return *found;
}

auto number_or(const json::cursor& at, float32 fallback) -> std::expected<float32, std::string> {
    if (!at.exists()) {
        return fallback;
    }
    const auto read = at.number();
    if (!read) {
        return std::unexpected{json::describe(read.error())};
    }
    return static_cast<float32>(*read);
}

auto count_or(const json::cursor& at, uint32 fallback) -> std::expected<uint32, std::string> {
    if (!at.exists()) {
        return fallback;
    }
    const auto read = at.integer();
    if (!read) {
        return std::unexpected{json::describe(read.error())};
    }
    if (*read < 0 || *read > 9999) {
        return failure(at, "a count is 0 to 9999");
    }
    return static_cast<uint32>(*read);
}

auto read_triple(const json::cursor& at, vec3f fallback) -> std::expected<vec3f, std::string> {
    if (!at.exists()) {
        return fallback;
    }
    const auto listed = at.elements();
    if (!listed) {
        return std::unexpected{json::describe(listed.error())};
    }
    if (listed->size() != 3) {
        return failure(at, "three numbers");
    }
    std::array<float32, 3> made{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const auto read = (*listed)[axis].number();
        if (!read) {
            return std::unexpected{json::describe(read.error())};
        }
        made[axis] = static_cast<float32>(*read);
    }
    return vec3f{made[0], made[1], made[2]};
}

auto read_showcase(const json::cursor& from, item_showcase& shown) -> outcome {
    const auto fields = from.fields();
    if (!fields) {
        return std::unexpected{json::describe(fields.error())};
    }
    constexpr std::array<std::string_view, 4> known{"parts", "yaw", "pitch", "roll"};
    for (const auto& [name, field] : *fields) {
        if (!std::ranges::contains(known, name)) {
            return failure(field, std::format("'{}' is not a field of a showcase", name));
        }
    }
    const std::array<std::pair<std::string_view, float32*>, 3> angles{{
        {"yaw", &shown.yaw_degrees},
        {"pitch", &shown.pitch_degrees},
        {"roll", &shown.roll_degrees},
    }};
    for (const auto& [name, into] : angles) {
        const auto read = number_or(from[name], *into);
        if (!read) {
            return std::unexpected{read.error()};
        }
        *into = *read;
    }
    if (!from["parts"].exists()) {
        return {};
    }
    const auto listed = from["parts"].elements();
    if (!listed) {
        return std::unexpected{json::describe(listed.error())};
    }
    if (listed->empty() || listed->size() > showcase_part_limit) {
        return failure(from["parts"], std::format("a showcase holds 1 to {} parts", showcase_part_limit));
    }
    shown.parts.clear();
    for (const json::cursor& one : *listed) {
        const auto part_fields = one.fields();
        if (!part_fields) {
            return std::unexpected{json::describe(part_fields.error())};
        }
        constexpr std::array<std::string_view, 4> part_known{"prefab", "at", "turn", "mirror"};
        for (const auto& [name, field] : *part_fields) {
            if (!std::ranges::contains(part_known, name)) {
                return failure(field, std::format("'{}' is not a field of a showcase part", name));
            }
        }
        showcase_part part;
        const auto prefab = one["prefab"].string();
        if (!prefab) {
            return std::unexpected{json::describe(prefab.error())};
        }
        part.prefab = std::string{*prefab};
        const auto at = read_triple(one["at"], part.at);
        if (!at) {
            return std::unexpected{at.error()};
        }
        part.at = *at;
        const auto turn = read_triple(one["turn"], part.turn_degrees);
        if (!turn) {
            return std::unexpected{turn.error()};
        }
        part.turn_degrees = *turn;
        if (one["mirror"].exists()) {
            const auto flag = one["mirror"].boolean();
            if (!flag) {
                return std::unexpected{json::describe(flag.error())};
            }
            part.mirror = *flag;
        }
        shown.parts.push_back(std::move(part));
    }
    return {};
}

auto read_kind(std::string_view id, const json::cursor& from) -> std::expected<item_template, std::string> {
    const auto fields = from.fields();
    if (!fields) {
        return std::unexpected{json::describe(fields.error())};
    }
    constexpr std::array<std::string_view, 17> known{
        "slot", "line", "holds", "tier", "damage", "armor", "vitality", "weight",
        "block_threshold", "block_durability", "two_handed", "prefabs", "showcase",
        "stack", "pocket_stack", "use", "capacity",
    };
    for (const auto& [name, field] : *fields) {
        if (!std::ranges::contains(known, name)) {
            return failure(field, std::format("'{}' is not a field of an item", name));
        }
    }

    item_template made;
    made.id = std::string{id};

    const auto slot = one_of(from["slot"], slot_names);
    if (!slot) {
        return std::unexpected{slot.error()};
    }
    made.slot = static_cast<item_slot>(*slot);

    if (from["line"].exists()) {
        const auto line = one_of(from["line"], line_names);
        if (!line) {
            return std::unexpected{line.error()};
        }
        made.line = static_cast<armor_line>(*line);
    }
    if (from["holds"].exists()) {
        const auto held = one_of(from["holds"], held_names);
        if (!held) {
            return std::unexpected{held.error()};
        }
        made.holds = static_cast<item_kind>(*held);
    }

    const auto tier = count_or(from["tier"], made.slot == item_slot::none ? 1 : 0);
    if (!tier) {
        return std::unexpected{tier.error()};
    }
    if (*tier < 1 || *tier > item_tier_count) {
        return failure(from["tier"], std::format("a tier is 1 to {}", item_tier_count));
    }
    made.tier = *tier;

    const std::array<std::pair<std::string_view, float32*>, 6> numbers{{
        {"damage", &made.damage},
        {"armor", &made.armor},
        {"vitality", &made.vitality},
        {"weight", &made.weight},
        {"block_threshold", &made.block_threshold},
        {"block_durability", &made.block_durability},
    }};
    for (const auto& [name, into] : numbers) {
        const auto read = number_or(from[name], 0.0f);
        if (!read) {
            return std::unexpected{read.error()};
        }
        if (*read < 0.0f) {
            return failure(from[name], "a number of an item is not negative");
        }
        *into = *read;
    }

    if (from["two_handed"].exists()) {
        const auto flag = from["two_handed"].boolean();
        if (!flag) {
            return std::unexpected{json::describe(flag.error())};
        }
        made.two_handed = *flag;
    }
    if (from["prefabs"].exists()) {
        const auto listed = from["prefabs"].elements();
        if (!listed) {
            return std::unexpected{json::describe(listed.error())};
        }
        for (const json::cursor& one : *listed) {
            const auto name = one.string();
            if (!name) {
                return std::unexpected{json::describe(name.error())};
            }
            made.prefabs.emplace_back(*name);
        }
    }

    // см. docs/ENGINE.md#пачки
    const auto stack = count_or(from["stack"], made.stack);
    if (!stack) {
        return std::unexpected{stack.error()};
    }
    const auto pocket_stack = count_or(from["pocket_stack"], made.pocket_stack);
    if (!pocket_stack) {
        return std::unexpected{pocket_stack.error()};
    }
    const auto capacity = count_or(from["capacity"], made.capacity);
    if (!capacity) {
        return std::unexpected{capacity.error()};
    }
    made.stack        = *stack;
    made.pocket_stack = *pocket_stack;
    made.capacity     = *capacity;
    if (from["use"].exists()) {
        const auto use_fields = from["use"].fields();
        if (!use_fields) {
            return std::unexpected{json::describe(use_fields.error())};
        }
        if (use_fields->size() != 1 || use_fields->front().first != "heal") {
            return failure(from["use"], "a use is one of: heal");
        }
        const auto amount = from["use"]["heal"].number();
        if (!amount || *amount <= 0.0) {
            return failure(from["use"]["heal"], "health to restore, above 0");
        }
        made.use        = item_use::heal;
        made.use_amount = static_cast<float32>(*amount);
    }

    const bool loose = made.slot == item_slot::none;
    const bool held  = made.slot == item_slot::weapon || made.slot == item_slot::offhand;
    const bool pack  = made.slot == item_slot::back;
    const bool worn  = !loose && !held && !pack;
    if (worn && (made.line == armor_line::none || made.prefabs.empty() || made.prefabs.size() > 2)) {
        return failure(from, "armour names its line and one or two prefabs");
    }
    if (held && made.holds == item_kind::none) {
        return failure(from, "a weapon or a shield names what the hand holds");
    }
    if (loose && (made.prefabs.size() != 1 || made.line != armor_line::none || made.holds != item_kind::none)) {
        return failure(from, "a thing that is not worn names the one prefab it is shown by and nothing to wear");
    }
    // см. docs/ENGINE.md#рюкзак
    if (pack && (made.prefabs.size() != 1 || made.capacity == 0 || made.line != armor_line::none ||
                 made.holds != item_kind::none)) {
        return failure(from, "a backpack names one prefab and the bag slots it adds");
    }
    if (!pack && made.capacity != 0) {
        return failure(from, "only a backpack adds bag slots");
    }
    if (made.stack < 1 || (!loose && made.stack != 1)) {
        return failure(from, "a stack holds at least one, and only what is not worn stacks");
    }
    if (made.pocket_stack > made.stack || (made.pocket_stack > 0 && made.use == item_use::none)) {
        return failure(from, "a pocket holds only what can be used, and no more than a bag slot");
    }

    if (worn || loose || pack) {
        for (const std::string& prefab : made.prefabs) {
            made.showcase.parts.push_back({.prefab = prefab});
        }
    } else {
        made.showcase.parts.push_back({.prefab = std::string{held_prefab(made.holds)}});
    }
    if (from["showcase"].exists()) {
        const auto shown = read_showcase(from["showcase"], made.showcase);
        if (!shown) {
            return std::unexpected{shown.error()};
        }
    }
    return made;
}

template <std::size_t Count>
auto read_attributes(
    const json::cursor& from, const std::array<std::string_view, Count>& names,
    std::array<attribute_kind, Count>& into
) -> outcome {
    if (!from.exists()) {
        return {};
    }
    const auto fields = from.fields();
    if (!fields) {
        return std::unexpected{json::describe(fields.error())};
    }
    for (const auto& [name, field] : *fields) {
        const auto owner = index_of(names, name);
        if (!owner || *owner == 0) {
            return failure(field, std::format("'{}' is not known here", name));
        }
        const auto attribute = one_of(field, attribute_names);
        if (!attribute) {
            return std::unexpected{attribute.error()};
        }
        into[*owner] = static_cast<attribute_kind>(*attribute);
    }
    return {};
}

auto natural_of(const item_rules& rules, const item_template& kind) -> attribute_kind {
    if (kind.line != armor_line::none) {
        return rules.line_attributes[std::to_underlying(kind.line)];
    }
    return rules.held_attributes[std::to_underlying(kind.holds)];
}

auto other_than(const item_rules& rules, attribute_kind own) -> attribute_kind {
    for (const attribute_kind one : rules.line_attributes) {
        if (one != attribute_kind::none && one != own) {
            return one;
        }
    }
    return own;
}

auto read_rules(const json::cursor& from, item_rules& rules) -> outcome {
    const auto spread = number_or(from["base_spread"], rules.base_spread);
    if (!spread) {
        return std::unexpected{spread.error()};
    }
    rules.base_spread = *spread;
    for (std::size_t rarity = 0; rarity < item_rarity_count; ++rarity) {
        const json::cursor floor = from["base_floor"][rarity_names[rarity]];
        const auto read          = number_or(floor, -rules.base_spread);
        if (!read) {
            return std::unexpected{read.error()};
        }
        if (*read < -1.0f || *read > rules.base_spread) {
            return failure(floor, "a floor of the base from -1 up to the spread");
        }
        rules.base_floor[rarity] = *read;
    }

    for (std::size_t rarity = 1; rarity < item_rarity_count; ++rarity) {
        const json::cursor units = from["attribute_units"][rarity_names[rarity]];
        const auto listed        = units.elements();
        if (!listed) {
            return std::unexpected{json::describe(listed.error())};
        }
        if (listed->size() != item_tier_count) {
            return failure(units, std::format("one number for each of {} tiers", item_tier_count));
        }
        for (std::size_t tier = 0; tier < item_tier_count; ++tier) {
            const auto count = (*listed)[tier].integer();
            if (!count || *count < 0) {
                return failure((*listed)[tier], "a count of attribute units");
            }
            rules.attribute_units[rarity][tier] = static_cast<uint32>(*count);
        }

        const auto first = from["first_tier"][rarity_names[rarity]].integer();
        if (!first || *first < 1) {
            return failure(from["first_tier"][rarity_names[rarity]], "the first tier a rarity drops at");
        }
        rules.first_tier[rarity] = static_cast<uint32>(*first);

        const json::cursor range = from["crit"][rarity_names[rarity]];
        const auto low           = range[0].number();
        const auto high          = range[1].number();
        if (!low || !high || *low > *high || *low < 0.0) {
            return failure(range, "a crit range is two numbers, low then high");
        }
        rules.crit_range[rarity] = {static_cast<float32>(*low), static_cast<float32>(*high)};
    }

    const auto chance = number_or(from["crit"]["roll_chance"], rules.crit_roll_chance);
    if (!chance) {
        return std::unexpected{chance.error()};
    }
    rules.crit_roll_chance = *chance;

    const auto share = number_or(from["attribute_share"], rules.attribute_share);
    if (!share || *share < 0.0f || *share > 1.0f) {
        return failure(from["attribute_share"], "a share from 0 to 1");
    }
    rules.attribute_share = *share;
    const auto lines = read_attributes(from["line_attributes"], line_names, rules.line_attributes);
    if (!lines) {
        return std::unexpected{lines.error()};
    }
    return read_attributes(from["held_attributes"], held_names, rules.held_attributes);
}

auto read_character(const json::cursor& from, character_rules& rules) -> outcome {
    if (!from.exists()) {
        return {};
    }
    const std::array<std::pair<std::string_view, float32*>, 10> numbers{{
        {"base_health", &rules.base_health},
        {"health_per_vitality", &rules.health_per_vitality},
        {"body_vitality", &rules.body_vitality},
        {"base_crit", &rules.base_crit},
        {"crit_cap", &rules.crit_cap},
        {"carry_capacity", &rules.carry_capacity},
        {"loaded_from", &rules.loaded_from},
        {"loaded_pace", &rules.loaded_pace},
        {"overloaded_pace", &rules.overloaded_pace},
        {"dash_weight", &rules.dash_weight},
    }};
    for (const auto& [name, into] : numbers) {
        const auto read = number_or(from[name], *into);
        if (!read) {
            return std::unexpected{read.error()};
        }
        *into = *read;
    }
    const auto slots = count_or(from["bag_slots"], rules.bag_slots);
    if (!slots) {
        return std::unexpected{slots.error()};
    }
    rules.bag_slots = *slots;
    return {};
}

template <typename Add>
auto each_name(const json::cursor& list, Add&& add) -> outcome {
    if (!list.exists()) {
        return {};
    }
    const auto listed = list.elements();
    if (!listed) {
        return std::unexpected{json::describe(listed.error())};
    }
    for (const json::cursor& one : *listed) {
        const auto name = one.string();
        if (!name) {
            return std::unexpected{json::describe(name.error())};
        }
        if (!add(*name)) {
            return failure(one, std::format("'{}' is not known here", *name));
        }
    }
    return {};
}

}  // namespace

auto name_of(item_slot slot) -> std::string_view {
    return slot_names[std::to_underlying(slot)];
}

auto name_of(item_rarity rarity) -> std::string_view {
    return rarity_names[std::to_underlying(rarity)];
}

auto name_of(armor_line line) -> std::string_view {
    return line_names[std::to_underlying(line)];
}

// см. docs/ENGINE.md#предметы
auto item_catalog::parse(
    std::string_view text
) -> std::expected<item_catalog, std::string> {
    const auto document = json::parse(text);
    if (!document) {
        return std::unexpected{json::describe(document.error())};
    }
    const json::cursor root{*document};

    item_catalog made;
    if (const auto rules = read_rules(root["rules"], made.rules_); !rules) {
        return std::unexpected{rules.error()};
    }

    const auto listed = root["items"].fields();
    if (!listed) {
        return std::unexpected{json::describe(listed.error())};
    }
    for (const auto& [id, described] : *listed) {
        auto kind = read_kind(id, described);
        if (!kind) {
            return std::unexpected{kind.error()};
        }
        made.kinds_.push_back(std::move(*kind));
    }
    if (made.kinds_.empty()) {
        return failure(root["items"], "the catalog holds no items");
    }
    made.arrow_kind_ = made.find(arrow_item);

    if (const auto character = read_character(root["character"], made.character_); !character) {
        return std::unexpected{character.error()};
    }
    if (root["classes"].exists()) {
        const auto classes = root["classes"].fields();
        if (!classes) {
            return std::unexpected{json::describe(classes.error())};
        }
        for (const auto& [name, described] : *classes) {
            const auto index = index_of(gear_class_names, name);
            if (!index || *index == 0) {
                return failure(described, std::format("'{}' is not a class", name));
            }
            class_gear& gear = made.gear_[*index];
            if (described["attribute"].exists()) {
                const auto attribute = one_of(described["attribute"], attribute_names);
                if (!attribute) {
                    return std::unexpected{attribute.error()};
                }
                gear.attribute = static_cast<attribute_kind>(*attribute);
            }
            const auto carry = number_or(described["carry_capacity"], 0.0f);
            if (!carry || *carry < 0.0f) {
                return failure(described["carry_capacity"], "a carry capacity is not negative");
            }
            gear.carry_capacity = *carry;
            if (described["gathers_arrows"].exists()) {
                const auto gathers = described["gathers_arrows"].boolean();
                if (!gathers) {
                    return std::unexpected{json::describe(gathers.error())};
                }
                gear.gathers_arrows = *gathers;
            }
            auto read = each_name(described["holds"], [&](std::string_view held) {
                const auto found = index_of(held_names, held);
                if (found) {
                    gear.holds.push_back(static_cast<item_kind>(*found));
                }
                return found.has_value();
            });
            if (read) {
                read = each_name(described["kit"], [&](std::string_view id) {
                    const auto found = made.find(id);
                    if (found) {
                        gear.kit.push_back(*found);
                    }
                    return found.has_value();
                });
            }
            if (!read) {
                return std::unexpected{read.error()};
            }
        }
    }
    return made;
}

auto item_catalog::load(
    const std::filesystem::path& file
) -> std::expected<item_catalog, std::string> {
    std::ifstream stream{file, std::ios::binary};
    if (!stream) {
        return std::unexpected{std::format("cannot open {}", file.generic_string())};
    }
    const std::string text{std::istreambuf_iterator<char>{stream}, {}};
    return parse(text);
}

auto item_catalog::find(
    std::string_view id
) const -> std::optional<uint32> {
    const auto found = std::ranges::find(kinds_, id, &item_template::id);
    if (found == kinds_.end()) {
        return std::nullopt;
    }
    return static_cast<uint32>(found - kinds_.begin());
}

auto item_catalog::highest_rarity(
    uint32 tier, item_rarity wanted
) const -> item_rarity {
    item_rarity allowed = wanted;
    while (allowed != item_rarity::common && tier < rules_.first_tier[std::to_underlying(allowed)]) {
        allowed = static_cast<item_rarity>(std::to_underlying(allowed) - 1);
    }
    return allowed;
}

auto item_catalog::plain(
    uint32 kind_index
) const -> item {
    const item_template& from = kinds_[kind_index];
    return {
        .kind             = kind_index,
        .damage           = from.damage,
        .armor            = from.armor,
        .block_threshold  = from.block_threshold,
        .block_durability = from.block_durability,
        .attribute        = from.is_worn() ? natural_of(rules_, from) : attribute_kind::none,
    };
}

// см. docs/ENGINE.md#атрибут-вещи
auto item_catalog::roll(
    uint32 kind_index, item_rarity wanted, dice& dice, attribute_kind attribute
) const -> item {
    const item_template& from = kinds_[kind_index];
    item made                 = plain(kind_index);
    if (!from.is_worn() || from.slot == item_slot::back) {
        return made;
    }
    made.rarity = highest_rarity(from.tier, wanted);

    const float32 lowest = rules_.base_floor[std::to_underlying(made.rarity)];
    const float32 share  = 1.0f + dice.within(lowest, rules_.base_spread);
    made.damage           = std::round(from.damage * share);
    made.armor            = std::round(from.armor * share);
    made.block_threshold  = std::round(from.block_threshold * share);
    made.block_durability = std::round(from.block_durability * share);

    const std::size_t rarity = std::to_underlying(made.rarity);
    uint32 units             = rules_.attribute_units[rarity][from.tier - 1];
    if (from.two_handed) {
        units *= 2;
    }
    if (made.rarity == item_rarity::uncommon) {
        const bool to_main = dice.chance(0.5f);
        made.main_attribute = to_main ? units : 0;
        made.vitality_bonus = to_main ? 0 : units;
    } else if (made.rarity == item_rarity::rare && units >= 2) {
        made.main_attribute = dice.whole(1, units - 1);
        made.vitality_bonus = units - made.main_attribute;
    } else {
        made.main_attribute = units;
    }

    const bool crits = from.slot == item_slot::weapon || from.slot == item_slot::hands;
    if (crits && made.rarity != item_rarity::common && dice.chance(rules_.crit_roll_chance)) {
        const vec2f range = rules_.crit_range[rarity];
        const float32 raw = dice.within(range.x, range.y);
        made.crit_chance  = std::round(raw * 100.0f) / 100.0f;
    }

    if (attribute != attribute_kind::none) {
        made.attribute = attribute;
    } else if (from.line != armor_line::none && !dice.chance(rules_.attribute_share)) {
        made.attribute = other_than(rules_, made.attribute);
    }
    return made;
}

}  // namespace vw::game
