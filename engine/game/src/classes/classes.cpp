module vw.game;

import std;
import vw.core;

namespace vw::game {

namespace {

constexpr std::array<std::string_view, 3> resource_names{"none", "rage", "energy"};
constexpr std::array<std::string_view, 3> arms_names{"unarmed", "melee", "bow"};
constexpr std::array<std::string_view, 2> dodge_names{"roll", "dash"};
constexpr std::array<std::string_view, 3> poise_names{"none", "steady", "unbreakable"};
constexpr std::array<std::string_view, attribute_kind_count> attribute_names{
    "none", "strength", "agility"
};
constexpr std::array<std::string_view, 2> behavior_names{"melee", "ranged"};
constexpr std::array<std::string_view, 8> cue_names{
    "fighting",
    "target_within",
    "crowd_near",
    "crowd_ahead",
    "target_guarding",
    "enemy_close",
    "blow_coming",
    "heavy_coming",
};

using outcome = std::expected<void, std::string>;

auto failure(
    const json::cursor& at, std::string_view message
) -> std::unexpected<std::string> {
    return std::unexpected{std::format("{}: {}", at.path(), message)};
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

template <typename Kind, typename Names>
auto read_name(
    const json::cursor& at, const Names& names, Kind& into
) -> outcome {
    if (!at.exists()) {
        return {};
    }
    const auto text = at.string();
    if (!text) {
        return std::unexpected{json::describe(text.error())};
    }
    const auto found = std::ranges::find(names, *text);
    if (found == std::ranges::end(names)) {
        return failure(at, std::format("'{}' is not known here", *text));
    }
    into = static_cast<Kind>(std::distance(std::ranges::begin(names), found));
    return {};
}

auto read_number(
    const json::cursor& at, float32 lowest, float32& into
) -> outcome {
    if (!at.exists()) {
        return {};
    }
    const auto read = at.number();
    if (!read) {
        return std::unexpected{json::describe(read.error())};
    }
    if (static_cast<float32>(*read) < lowest) {
        return failure(at, std::format("a number from {}", lowest));
    }
    into = static_cast<float32>(*read);
    return {};
}

auto read_count(
    const json::cursor& at, uint32& into
) -> outcome {
    if (!at.exists()) {
        return {};
    }
    const auto read = at.integer();
    if (!read || *read < 0 || *read > 9999) {
        return failure(at, "a count from 0 to 9999");
    }
    into = static_cast<uint32>(*read);
    return {};
}

auto read_flag(
    const json::cursor& at, bool& into
) -> outcome {
    if (!at.exists()) {
        return {};
    }
    const auto read = at.boolean();
    if (!read) {
        return std::unexpected{json::describe(read.error())};
    }
    into = *read;
    return {};
}

template <typename Add>
auto each_name(
    const json::cursor& list, Add&& add
) -> outcome {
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

auto ability_named(
    std::string_view name
) -> std::optional<ability_id> {
    const auto found = std::ranges::find(ability_defs, name, &ability_def::name);
    return found != ability_defs.end() ? std::optional{found->id} : std::nullopt;
}

auto read_ability(
    const json::cursor& from, class_ability& made
) -> outcome {
    constexpr std::array<std::string_view, 5> known{
        "id", "effect", "cost", "seconds", "cooldown_seconds"
    };
    if (const auto checked = known_only(from, known, "a class ability"); !checked) {
        return checked;
    }
    const auto id = from["id"].string();
    if (!id) {
        return std::unexpected{json::describe(id.error())};
    }
    const auto ability = ability_named(*id);
    if (!ability || ability_def_of(*ability).slot != ability_slot::class_ability) {
        return failure(from["id"], std::format("'{}' is not a class ability", *id));
    }
    made.id           = *ability;
    const auto effect = from["effect"].string();
    if (!effect) {
        return std::unexpected{json::describe(effect.error())};
    }
    const auto found = std::ranges::find(effect_defs, *effect, &effect_def::name);
    if (found == effect_defs.end()) {
        return failure(from["effect"], std::format("'{}' is not an effect", *effect));
    }
    made.effect = found->kind;
    if (const auto read = read_number(from["cost"], 0.0f, made.cost); !read) {
        return read;
    }
    if (const auto read = read_number(from["seconds"], 0.0f, made.seconds); !read) {
        return read;
    }
    return read_number(from["cooldown_seconds"], 0.0f, made.cooldown_seconds);
}

auto read_skill(
    const json::cursor& from, brain_skill& made
) -> outcome {
    constexpr std::array<std::string_view, 8> known{
        "ability",
        "dodges",
        "cue",
        "least_range",
        "most_range",
        "crowd",
        "half_degrees",
        "instead_of_strike",
    };
    if (const auto checked = known_only(from, known, "a skill"); !checked) {
        return checked;
    }
    if (const auto read = read_flag(from["dodges"], made.dodges); !read) {
        return read;
    }
    if (from["ability"].exists() == made.dodges) {
        return failure(from, "a skill names an ability or dodges, one of the two");
    }
    if (!made.dodges) {
        const auto id = from["ability"].string();
        if (!id) {
            return std::unexpected{json::describe(id.error())};
        }
        const auto ability = ability_named(*id);
        if (!ability) {
            return failure(from["ability"], std::format("'{}' is not an ability", *id));
        }
        made.ability = *ability;
    }
    if (const auto read = read_name(from["cue"], cue_names, made.cue); !read) {
        return read;
    }
    if (const auto read = read_number(from["least_range"], 0.0f, made.least_range); !read) {
        return read;
    }
    if (const auto read = read_number(from["most_range"], 0.0f, made.most_range); !read) {
        return read;
    }
    if (const auto read = read_count(from["crowd"], made.crowd); !read) {
        return read;
    }
    if (const auto read = read_number(from["half_degrees"], 0.0f, made.half_degrees); !read) {
        return read;
    }
    return read_flag(from["instead_of_strike"], made.instead_of_strike);
}

auto read_brain(
    const json::cursor& from, brain_profile& made
) -> outcome {
    constexpr std::array<std::string_view, 3> known{"behavior", "charges_heavy", "skills"};
    if (const auto checked = known_only(from, known, "a class brain"); !checked) {
        return checked;
    }
    if (const auto read = read_name(from["behavior"], behavior_names, made.behavior); !read) {
        return read;
    }
    if (const auto read = read_flag(from["charges_heavy"], made.melee.charges_heavy); !read) {
        return read;
    }
    if (!from["skills"].exists()) {
        return {};
    }
    const auto listed = from["skills"].elements();
    if (!listed) {
        return std::unexpected{json::describe(listed.error())};
    }
    for (const json::cursor& one : *listed) {
        brain_skill skill;
        if (const auto read = read_skill(one, skill); !read) {
            return read;
        }
        made.skills.push_back(skill);
    }
    return {};
}

auto read_class(
    const json::cursor& from, class_def& made
) -> outcome {
    constexpr std::array<std::string_view, 13> known{
        "resource",
        "arms",
        "dodge",
        "steadiness",
        "armor",
        "health",
        "attribute",
        "carry_capacity",
        "gathers_arrows",
        "holds",
        "kit",
        "ability",
        "brain",
    };
    if (const auto checked = known_only(from, known, "a class"); !checked) {
        return checked;
    }
    if (const auto read = read_name(from["resource"], resource_names, made.resource); !read) {
        return read;
    }
    if (const auto read = read_name(from["arms"], arms_names, made.arms); !read) {
        return read;
    }
    if (const auto read = read_name(from["dodge"], dodge_names, made.dodge); !read) {
        return read;
    }
    if (const auto read = read_name(from["steadiness"], poise_names, made.steadiness); !read) {
        return read;
    }
    if (const auto read = read_number(from["armor"], 0.0f, made.armor); !read) {
        return read;
    }
    float32 health = static_cast<float32>(made.health);
    if (const auto read = read_number(from["health"], 1.0f, health); !read) {
        return read;
    }
    made.health = static_cast<int32>(health);
    if (const auto read = read_name(from["attribute"], attribute_names, made.gear.attribute);
        !read) {
        return read;
    }
    if (const auto read = read_number(from["carry_capacity"], 0.0f, made.gear.carry_capacity);
        !read) {
        return read;
    }
    if (const auto read = read_flag(from["gathers_arrows"], made.gear.gathers_arrows); !read) {
        return read;
    }
    const auto holds = each_name(from["holds"], [&](std::string_view held) {
        const auto found = std::ranges::find(held_names, held);
        if (found == held_names.end()) {
            return false;
        }
        made.gear.holds.push_back(static_cast<item_kind>(std::distance(held_names.begin(), found)));
        return true;
    });
    if (!holds) {
        return holds;
    }
    const auto kit = each_name(from["kit"], [&](std::string_view id) {
        made.gear.kit.emplace_back(id);
        return true;
    });
    if (!kit) {
        return kit;
    }
    if (from["ability"].exists()) {
        class_ability ability;
        if (const auto read = read_ability(from["ability"], ability); !read) {
            return read;
        }
        made.ability = ability;
    }
    if (from["brain"].exists()) {
        return read_brain(from["brain"], made.brain);
    }
    return {};
}

}  // namespace

class_catalog::class_catalog() : defs_(1) {}

auto class_catalog::parse(
    std::string_view text
) -> std::expected<class_catalog, std::string> {
    const auto document = json::parse(text);
    if (!document) {
        return std::unexpected{json::describe(document.error())};
    }
    const json::cursor root{*document};
    const auto listed = root["classes"].fields();
    if (!listed) {
        return std::unexpected{json::describe(listed.error())};
    }
    class_catalog made;
    for (const auto& [id, described] : *listed) {
        if (id.empty() || id == "none" || made.find(id)) {
            return failure(described, std::format("'{}' cannot name a class", id));
        }
        if (made.defs_.size() > std::numeric_limits<std::underlying_type_t<class_kind>>::max()) {
            return failure(described, "too many classes");
        }
        class_def def;
        def.id   = std::string{id};
        def.kind = static_cast<class_kind>(made.defs_.size());
        if (const auto read = read_class(described, def); !read) {
            return std::unexpected{read.error()};
        }
        made.defs_.push_back(std::move(def));
    }
    if (made.defs_.size() == 1) {
        return failure(root["classes"], "the catalog holds no classes");
    }
    return made;
}

auto class_catalog::load(
    const std::filesystem::path& file
) -> std::expected<class_catalog, std::string> {
    const auto text = vw::fs::read_text(file);
    if (!text) {
        return std::unexpected{vw::fs::describe(text.error())};
    }
    return parse(*text);
}

auto class_catalog::find(
    std::string_view id
) const -> std::optional<class_kind> {
    const auto found = std::ranges::find(defs_, id, &class_def::id);
    if (found == defs_.end() || found == defs_.begin()) {
        return std::nullopt;
    }
    return found->kind;
}

auto class_catalog::get(
    class_kind kind
) const -> const class_def& {
    const auto index = std::to_underlying(kind);
    return index < defs_.size() ? defs_[index] : defs_.front();
}

}  // namespace vw::game
