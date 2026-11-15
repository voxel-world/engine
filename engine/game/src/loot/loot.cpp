module vw.game;

import std;
import vw.core;

namespace vw::game {

namespace {

constexpr std::array<std::string_view, 2> origin_names{"creature", "chest"};
constexpr std::array<std::string_view, 3> rank_names{"common", "elite", "boss"};

using outcome = std::expected<void, std::string>;

auto failure(
    const json::cursor& at, std::string_view message
) -> std::unexpected<std::string> {
    return std::unexpected{std::format("{}: {}", at.path(), message)};
}

template <std::size_t Count>
auto one_of(
    const json::cursor& at, const std::array<std::string_view, Count>& names
) -> std::expected<std::size_t, std::string> {
    const auto text = at.string();
    if (!text) {
        return std::unexpected{json::describe(text.error())};
    }
    const auto found = std::ranges::find(names, *text);
    if (found == names.end()) {
        return failure(at, std::format("'{}' is not known here", *text));
    }
    return static_cast<std::size_t>(found - names.begin());
}

auto known_only(
    const json::cursor& from, std::span<const std::string_view> known, std::string_view owner
) -> outcome {
    const auto fields = from.fields();
    if (!fields) {
        return std::unexpected{json::describe(fields.error())};
    }
    for (const auto& [name, field] : *fields) {
        if (!std::ranges::contains(known, name)) {
            return failure(field, std::format("'{}' is not a field of {}", name, owner));
        }
    }
    return {};
}

auto read_span(
    const json::cursor& at, uint32 lowest, uint32 highest, uint32& from, uint32& to
) -> outcome {
    if (!at.exists()) {
        return {};
    }
    const auto whole = [&](const json::cursor& one) -> std::expected<uint32, std::string> {
        const auto read = one.integer();
        if (!read) {
            return std::unexpected{json::describe(read.error())};
        }
        if (*read < static_cast<int64>(lowest) || *read > static_cast<int64>(highest)) {
            return failure(one, std::format("a number from {} to {}", lowest, highest));
        }
        return static_cast<uint32>(*read);
    };
    if (const auto listed = at.elements()) {
        if (listed->size() != 2) {
            return failure(at, "one number or two: from and to");
        }
        const auto low  = whole((*listed)[0]);
        const auto high = whole((*listed)[1]);
        if (!low || !high) {
            return std::unexpected{!low ? low.error() : high.error()};
        }
        if (*low > *high) {
            return failure(at, "from is not above to");
        }
        from = *low;
        to   = *high;
        return {};
    }
    const auto single = whole(at);
    if (!single) {
        return std::unexpected{single.error()};
    }
    from = *single;
    to   = *single;
    return {};
}

auto read_entry(
    const json::cursor& from, const item_catalog& items, const class_catalog& classes
) -> std::expected<loot_entry, std::string> {
    constexpr std::array<std::string_view, 6> known{
        "chance",
        "older_chance",
        "class_chance",
        "count",
        "item",
        "gear",
    };
    if (const auto checked = known_only(from, known, "a loot entry"); !checked) {
        return std::unexpected{checked.error()};
    }

    loot_entry made;
    if (from["chance"].exists()) {
        const auto chance = from["chance"].number();
        if (!chance || *chance <= 0.0 || *chance > 1.0) {
            return failure(from["chance"], "a chance above 0 and up to 1");
        }
        made.chance = static_cast<float32>(*chance);
    }
    if (from["older_chance"].exists()) {
        const auto older = from["older_chance"].number();
        if (!older || *older < 0.0 || *older > 1.0) {
            return failure(from["older_chance"], "a chance from 0 to 1");
        }
        if (!from["gear"].exists()) {
            return failure(from["older_chance"], "an older tier is for gear only");
        }
        made.older_chance = static_cast<float32>(*older);
    }
    if (from["class_chance"].exists()) {
        const auto chances = from["class_chance"].fields();
        if (!chances) {
            return std::unexpected{json::describe(chances.error())};
        }
        for (const auto& [name, field] : *chances) {
            const auto found = classes.find(name);
            if (!found) {
                return failure(field, std::format("'{}' is not a class", name));
            }
            const auto chance = field.number();
            if (!chance || *chance < 0.0 || *chance > 1.0) {
                return failure(field, "a chance from 0 to 1");
            }
            made.class_chance.emplace_back(*found, static_cast<float32>(*chance));
        }
    }
    if (const auto count = read_span(from["count"], 1, 9999, made.least, made.most); !count) {
        return std::unexpected{count.error()};
    }

    if (from["item"].exists() == from["gear"].exists()) {
        return failure(from, "a loot entry names either an item or gear");
    }
    if (from["item"].exists()) {
        const auto id = from["item"].string();
        if (!id) {
            return std::unexpected{json::describe(id.error())};
        }
        const auto found = items.find(*id);
        if (!found) {
            return failure(from["item"], std::format("'{}' is not an item", *id));
        }
        made.kind = *found;
        return made;
    }

    made.gear         = true;
    const auto listed = from["gear"].elements();
    if (!listed) {
        return std::unexpected{json::describe(listed.error())};
    }
    if (listed->size() != item_rarity_count) {
        return failure(
            from["gear"], std::format("one weight for each of {} rarities", item_rarity_count)
        );
    }
    float32 total = 0.0f;
    for (std::size_t rarity = 0; rarity < item_rarity_count; ++rarity) {
        const auto weight = (*listed)[rarity].number();
        if (!weight || *weight < 0.0) {
            return failure((*listed)[rarity], "a weight is not negative");
        }
        made.rarity_weights[rarity] = static_cast<float32>(*weight);
        total += made.rarity_weights[rarity];
    }
    if (total <= 0.0f) {
        return failure(from["gear"], "at least one rarity has a weight");
    }
    return made;
}

auto read_rule(
    const json::cursor& from, std::span<const loot_table> tables
) -> std::expected<loot_rule, std::string> {
    constexpr std::array<std::string_view, 9> known{
        "origin",
        "who",
        "arms",
        "rank",
        "tier",
        "floor",
        "region",
        "extra",
        "table",
    };
    if (const auto checked = known_only(from, known, "a loot rule"); !checked) {
        return std::unexpected{checked.error()};
    }

    loot_rule made;
    if (from["origin"].exists()) {
        const auto origin = one_of(from["origin"], origin_names);
        if (!origin) {
            return std::unexpected{origin.error()};
        }
        made.origin = static_cast<loot_origin>(*origin);
    }
    if (from["arms"].exists()) {
        const auto arms = one_of(from["arms"], held_names);
        if (!arms) {
            return std::unexpected{arms.error()};
        }
        made.arms = static_cast<item_kind>(*arms);
    }
    if (from["rank"].exists()) {
        const auto rank = one_of(from["rank"], rank_names);
        if (!rank) {
            return std::unexpected{rank.error()};
        }
        made.rank = static_cast<loot_rank>(*rank);
    }
    const std::array<std::pair<std::string_view, std::string*>, 2> names{{
        {"who", &made.who},
        {"region", &made.region},
    }};
    for (const auto& [name, into] : names) {
        if (!from[name].exists()) {
            continue;
        }
        const auto text = from[name].string();
        if (!text) {
            return std::unexpected{json::describe(text.error())};
        }
        *into = std::string{*text};
    }
    if (const auto tier = read_span(from["tier"], 1, item_tier_count, made.tier_from, made.tier_to);
        !tier) {
        return std::unexpected{tier.error()};
    }
    if (const auto floor = read_span(from["floor"], 0, 9999, made.floor_from, made.floor_to);
        !floor) {
        return std::unexpected{floor.error()};
    }
    if (from["extra"].exists()) {
        const auto flag = from["extra"].boolean();
        if (!flag) {
            return std::unexpected{json::describe(flag.error())};
        }
        made.extra = *flag;
    }

    const auto table = from["table"].string();
    if (!table) {
        return std::unexpected{json::describe(table.error())};
    }
    const auto found = std::ranges::find(tables, *table, &loot_table::id);
    if (found == tables.end()) {
        return failure(from["table"], std::format("'{}' is not a loot table", *table));
    }
    made.table = static_cast<uint32>(found - tables.begin());
    return made;
}

}  // namespace

auto loot_catalog::parse(
    std::string_view text, const item_catalog& items, const class_catalog& classes
) -> std::expected<loot_catalog, std::string> {
    const auto document = json::parse(text);
    if (!document) {
        return std::unexpected{json::describe(document.error())};
    }
    const json::cursor root{*document};

    loot_catalog made;
    if (root["gear"].exists()) {
        constexpr std::array<std::string_view, 2> known{"class_share", "last_common_tier"};
        if (const auto checked = known_only(root["gear"], known, "the gear rules"); !checked) {
            return std::unexpected{checked.error()};
        }
        if (root["gear"]["class_share"].exists()) {
            const auto share = root["gear"]["class_share"].number();
            if (!share || *share < 0.0 || *share > 1.0) {
                return failure(root["gear"]["class_share"], "a share from 0 to 1");
            }
            made.class_share_ = static_cast<float32>(*share);
        }
        if (root["gear"]["last_common_tier"].exists()) {
            const auto tier = root["gear"]["last_common_tier"].integer();
            if (!tier || *tier < 0 || *tier > static_cast<int64>(item_tier_count)) {
                return failure(
                    root["gear"]["last_common_tier"],
                    std::format("a tier from 0 to {}", item_tier_count)
                );
            }
            made.last_common_tier_ = static_cast<uint32>(*tier);
        }
    }

    const auto tables = root["tables"].fields();
    if (!tables) {
        return std::unexpected{json::describe(tables.error())};
    }
    for (const auto& [id, described] : *tables) {
        const auto listed = described.elements();
        if (!listed) {
            return std::unexpected{json::describe(listed.error())};
        }
        loot_table table;
        table.id = std::string{id};
        for (const json::cursor& one : *listed) {
            auto entry = read_entry(one, items, classes);
            if (!entry) {
                return std::unexpected{entry.error()};
            }
            table.entries.push_back(*entry);
        }
        made.tables_.push_back(std::move(table));
    }

    const auto rules = root["rules"].elements();
    if (!rules) {
        return std::unexpected{json::describe(rules.error())};
    }
    for (const json::cursor& one : *rules) {
        auto rule = read_rule(one, made.tables_);
        if (!rule) {
            return std::unexpected{rule.error()};
        }
        made.rules_.push_back(std::move(*rule));
    }
    return made;
}

auto loot_catalog::load(
    const std::filesystem::path& file, const item_catalog& items, const class_catalog& classes
) -> std::expected<loot_catalog, std::string> {
    const auto text = vw::fs::read_text(file);
    if (!text) {
        return std::unexpected{vw::fs::describe(text.error())};
    }
    return parse(*text, items, classes);
}

auto loot_catalog::tables_for(
    const loot_source& source, std::vector<uint32>& chosen
) const -> void {
    chosen.clear();
    bool has_main = false;
    for (const loot_rule& rule : rules_) {
        if (!rule.suits(source) || (!rule.extra && has_main)) {
            continue;
        }
        has_main = has_main || !rule.extra;
        chosen.push_back(rule.table);
    }
}

auto loot_catalog::roll(
    const loot_source& source,
    const item_catalog& items,
    const class_def& wearer,
    dice& dice,
    std::vector<item>& into
) const -> void {
    const class_gear* gear = wearer.kind != class_kind::none ? &wearer.gear : nullptr;
    std::vector<uint32> chosen;
    tables_for(source, chosen);
    for (const uint32 table : chosen) {
        for (const loot_entry& entry : tables_[table].entries) {
            const float32 chance = entry.chance_for(wearer.kind);
            if (chance < 1.0f && !dice.chance(chance)) {
                continue;
            }
            uint32 count = dice.whole(entry.least, entry.most);
            if (entry.gear) {
                for (; count > 0; --count) {
                    roll_gear_(entry, source.tier, items, gear, dice, into);
                }
                continue;
            }
            const uint32 stack = std::max(items.kind(entry.kind).stack.bag, 1U);
            while (count > 0) {
                item made  = items.plain(entry.kind);
                made.count = std::min(count, stack);
                count -= made.count;
                into.push_back(made);
            }
        }
    }
}

auto loot_catalog::roll_gear_(
    const loot_entry& entry,
    uint32 tier,
    const item_catalog& items,
    const class_gear* wearer,
    dice& dice,
    std::vector<item>& into
) const -> void {
    if (entry.older_chance > 0.0f && tier > 1 && dice.chance(entry.older_chance)) {
        --tier;
    }
    const item_rules& rules = items.rules();
    const auto other        = [&](attribute_kind own) {
        for (const attribute_kind one : rules.line_attributes) {
            if (one != attribute_kind::none && one != own) {
                return one;
            }
        }
        return own;
    };
    std::vector<uint32> pool;
    std::vector<float32> weights;
    const auto kinds       = items.kinds();
    const auto styles_like = [&](const item_template& kind) {
        return std::ranges::count_if(kinds, [&](const item_template& other) {
            return other.wear.slot == kind.wear.slot && other.wear.line == kind.wear.line &&
                other.wear.holds == kind.wear.holds && other.stats.tier == kind.stats.tier;
        });
    };
    const auto gather = [&](attribute_kind wanted, bool own) {
        pool.clear();
        weights.clear();
        for (std::size_t index = 0; index < kinds.size(); ++index) {
            const item_template& kind = kinds[index];
            if (!kind.is_worn() || kind.wear.slot == item_slot::back || kind.stats.tier != tier) {
                continue;
            }
            float32 weight = 1.0f;
            if (kind.wear.line != armor_line::none) {
                const bool natural =
                    rules.line_attributes[std::to_underlying(kind.wear.line)] == wanted;
                weight = wanted == attribute_kind::none ?
                    1.0f :
                    (natural ? rules.attribute_share : 1.0f - rules.attribute_share);
            } else if (wanted != attribute_kind::none) {
                const bool held =
                    rules.held_attributes[std::to_underlying(kind.wear.holds)] == wanted;
                weight = held && (!own || wearer->allows(kind)) ? 1.0f : 0.0f;
            }
            if (weight > 0.0f) {
                pool.push_back(static_cast<uint32>(index));
                weights.push_back(weight / static_cast<float32>(styles_like(kind)));
            }
        }
    };

    attribute_kind wanted = attribute_kind::none;
    if (wearer != nullptr && wearer->attribute != attribute_kind::none) {
        const bool own = dice.chance(class_share_);
        wanted         = own ? wearer->attribute : other(wearer->attribute);
        gather(wanted, own);
        if (pool.empty()) {
            wanted = own ? other(wearer->attribute) : wearer->attribute;
            gather(wanted, !own);
        }
    } else {
        gather(wanted, false);
    }
    if (pool.empty()) {
        return;
    }
    const uint32 kind = pool[dice.weighted(weights)];

    auto rarity = static_cast<item_rarity>(dice.weighted(entry.rarity_weights));
    if (rarity == item_rarity::common && tier > last_common_tier_) {
        rarity = item_rarity::uncommon;
    }
    into.push_back(items.roll(kind, rarity, dice, wanted));
}

}  // namespace vw::game
