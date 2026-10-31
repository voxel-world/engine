module vw.world;

import std;
import vw.core;
import vw.physics;

namespace vw::ecs {
namespace {

constexpr std::array<std::string_view, 3> catalog_fields{"schema_version", "layers", "profiles"};
constexpr std::array<std::string_view, 6> profile_fields{
    "category", "block_mask", "overlap_mask", "mode", "overlap_events", "contact_events"
};

class json_key_check final {
public:
    explicit json_key_check(
        std::string_view text
    )
        : text_{text} {}

    auto run() -> std::expected<void, std::string> {
        return value_("$");
    }

private:
    auto space_() -> void {
        while (
            at_ < text_.size() &&
            (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\r' || text_[at_] == '\n')
        ) {
            ++at_;
        }
    }

    auto string_() -> std::string {
        const std::size_t start = at_++;
        while (at_ < text_.size()) {
            const char one = text_[at_++];
            if (one == '\\') {
                ++at_;
            } else if (one == '"') {
                break;
            }
        }
        const auto decoded = json::parse(text_.substr(start, at_ - start));
        return *decoded->as_string();
    }

    auto value_(
        const std::string& path
    ) -> std::expected<void, std::string> {
        space_();
        if (text_[at_] == '{') {
            ++at_;
            space_();
            std::vector<std::string> keys;
            while (text_[at_] != '}') {
                const std::string key   = string_();
                const std::string child = path + "." + key;
                if (std::ranges::contains(keys, key)) {
                    return std::unexpected{child + ": duplicate JSON key"};
                }
                keys.push_back(key);
                space_();
                ++at_;
                if (const auto checked = value_(child); !checked) {
                    return checked;
                }
                space_();
                if (text_[at_] != ',') {
                    break;
                }
                ++at_;
                space_();
            }
            ++at_;
        } else if (text_[at_] == '[') {
            ++at_;
            space_();
            std::size_t index = 0;
            while (text_[at_] != ']') {
                if (const auto checked = value_(std::format("{}[{}]", path, index++)); !checked) {
                    return checked;
                }
                space_();
                if (text_[at_] != ',') {
                    break;
                }
                ++at_;
                space_();
            }
            ++at_;
        } else if (text_[at_] == '"') {
            static_cast<void>(string_());
        } else {
            while (at_ < text_.size() && text_[at_] != ',' && text_[at_] != '}' &&
                   text_[at_] != ']' && text_[at_] != ' ' && text_[at_] != '\t' &&
                   text_[at_] != '\r' && text_[at_] != '\n') {
                ++at_;
            }
        }
        return {};
    }

    std::string_view text_;
    std::size_t at_ = 0;
};

auto valid_name(
    std::string_view name
) -> bool {
    if (name.empty() || name.size() > 63 || name.front() < 'a' || name.front() > 'z') {
        return false;
    }
    return std::ranges::all_of(name, [](char one) {
        return (one >= 'a' && one <= 'z') || (one >= '0' && one <= '9') || one == '_';
    });
}

auto check_fields(
    const json::cursor& at, std::span<const std::string_view> allowed
) -> std::expected<void, std::string> {
    const auto fields = at.fields();
    if (!fields) {
        return std::unexpected{json::describe(fields.error())};
    }
    for (const auto& [name, value] : *fields) {
        if (!std::ranges::contains(allowed, name)) {
            return std::unexpected{value.path() + ": unknown field"};
        }
    }
    for (const auto name : allowed) {
        if (!at[name].exists()) {
            return std::unexpected{at[name].path() + ": required field"};
        }
    }
    return {};
}

auto compile_names(
    std::span<const std::string> names, const collision_catalog& catalog, std::string_view path
) -> std::expected<uint32, std::string> {
    uint32 mask = 0;
    for (std::size_t index = 0; index < names.size(); ++index) {
        const uint32 bit = catalog.bit(names[index]);
        if (bit == 0) {
            return std::unexpected{
                std::format("{}[{}]: unknown category '{}'", path, index, names[index])
            };
        }
        if ((mask & bit) != 0) {
            return std::unexpected{
                std::format("{}[{}]: duplicate category '{}'", path, index, names[index])
            };
        }
        mask |= bit;
    }
    return mask;
}

auto read_mask(
    const json::cursor& at, const collision_catalog& catalog
) -> std::expected<uint32, std::string> {
    const auto values = at.elements();
    if (!values) {
        return std::unexpected{json::describe(values.error())};
    }
    std::vector<std::string> names;
    names.reserve(values->size());
    for (const auto& one : *values) {
        const auto name = one.string();
        if (!name) {
            return std::unexpected{json::describe(name.error())};
        }
        names.emplace_back(*name);
    }
    return compile_names(names, catalog, at.path());
}

auto read_mode(
    const json::cursor& at
) -> std::expected<physics::collision_mode, std::string> {
    const auto name = at.string();
    if (!name) {
        return std::unexpected{json::describe(name.error())};
    }
    if (*name == "disabled") {
        return physics::collision_mode::disabled;
    }
    if (*name == "queries") {
        return physics::collision_mode::queries;
    }
    if (*name == "physics") {
        return physics::collision_mode::physics;
    }
    if (*name == "both") {
        return physics::collision_mode::both;
    }
    return std::unexpected{at.path() + ": unknown collision mode"};
}

auto validate_filter(
    const physics::collision_filter& filter, std::string_view path
) -> std::expected<void, std::string> {
    const auto checked = physics::validate_collision_filter(filter);
    if (checked) {
        return {};
    }
    switch (checked.error()) {
        case physics::collision_filter_error::invalid_category:
            return std::unexpected{std::format("{}.category: expected one category", path)};
        case physics::collision_filter_error::overlapping_masks:
            return std::unexpected{std::format("{}.overlap_mask: conflicts with block_mask", path)};
        case physics::collision_filter_error::invalid_mode:
            return std::unexpected{std::format("{}.mode: invalid collision mode", path)};
        case physics::collision_filter_error::overlap_events_without_queries:
            return std::unexpected{
                std::format("{}.overlap_events: requires queries or both mode", path)
            };
        case physics::collision_filter_error::contact_events_without_physics:
            return std::unexpected{
                std::format("{}.contact_events: requires physics or both mode", path)
            };
    }
    return std::unexpected{std::format("{}: invalid collision filter", path)};
}

auto read_profile(
    const json::cursor& at, const collision_catalog& catalog
) -> std::expected<physics::collision_filter, std::string> {
    if (const auto checked = check_fields(at, profile_fields); !checked) {
        return std::unexpected{checked.error()};
    }
    const auto category = at["category"].string();
    if (!category) {
        return std::unexpected{json::describe(category.error())};
    }
    const uint32 category_bit = catalog.bit(*category);
    if (category_bit == 0) {
        return std::unexpected{
            std::format("{}.category: unknown category '{}'", at.path(), *category)
        };
    }
    const auto block = read_mask(at["block_mask"], catalog);
    if (!block) {
        return std::unexpected{block.error()};
    }
    const auto overlap = read_mask(at["overlap_mask"], catalog);
    if (!overlap) {
        return std::unexpected{overlap.error()};
    }
    const auto mode = read_mode(at["mode"]);
    if (!mode) {
        return std::unexpected{mode.error()};
    }
    const auto overlap_events = at["overlap_events"].boolean();
    if (!overlap_events) {
        return std::unexpected{json::describe(overlap_events.error())};
    }
    const auto contact_events = at["contact_events"].boolean();
    if (!contact_events) {
        return std::unexpected{json::describe(contact_events.error())};
    }
    const physics::collision_filter made{
        .category       = category_bit,
        .block_mask     = *block,
        .overlap_mask   = *overlap,
        .mode           = *mode,
        .overlap_events = *overlap_events,
        .contact_events = *contact_events,
    };
    if (const auto checked = validate_filter(made, at.path()); !checked) {
        return std::unexpected{checked.error()};
    }
    return made;
}

}  // namespace

collision_catalog::collision_catalog(
    std::vector<std::string> names, std::vector<collision_profile> profiles
)
    : names_{std::move(names)}, profiles_{std::move(profiles)} {}

auto collision_catalog::parse(
    std::string_view text
) -> std::expected<collision_catalog, std::string> {
    const auto document = json::parse(text);
    if (!document) {
        return std::unexpected{json::describe(document.error())};
    }
    if (const auto checked = json_key_check{text}.run(); !checked) {
        return std::unexpected{checked.error()};
    }
    const json::cursor root{*document};
    if (const auto checked = check_fields(root, catalog_fields); !checked) {
        return std::unexpected{checked.error()};
    }
    const auto version = root["schema_version"].integer();
    if (!version) {
        return std::unexpected{json::describe(version.error())};
    }
    if (*version != 1) {
        return std::unexpected{"$.schema_version: expected integer 1"};
    }
    const auto layers = root["layers"].elements();
    if (!layers) {
        return std::unexpected{json::describe(layers.error())};
    }
    if (layers->empty() || layers->size() > 32) {
        return std::unexpected{"$.layers: expected 1 to 32 categories including terrain"};
    }
    std::vector<std::string> names;
    names.reserve(layers->size());
    for (const auto& one : *layers) {
        const auto name = one.string();
        if (!name) {
            return std::unexpected{json::describe(name.error())};
        }
        if (!valid_name(*name)) {
            return std::unexpected{
                one.path() + ": expected 1 to 63 ASCII bytes matching [a-z][a-z0-9_]*"
            };
        }
        if (std::ranges::contains(names, *name)) {
            return std::unexpected{one.path() + ": duplicate category"};
        }
        names.emplace_back(*name);
    }
    if (!std::ranges::contains(names, "terrain")) {
        return std::unexpected{"$.layers: reserved category terrain is required"};
    }
    collision_catalog made{std::move(names), {}};
    const auto profiles = root["profiles"].fields();
    if (!profiles) {
        return std::unexpected{json::describe(profiles.error())};
    }
    made.profiles_.reserve(profiles->size());
    for (const auto& [name, at] : *profiles) {
        if (!valid_name(name)) {
            return std::unexpected{
                at.path() + ": expected profile name matching [a-z][a-z0-9_]*, 1 to 63 ASCII bytes"
            };
        }
        const auto filter = read_profile(at, made);
        if (!filter) {
            return std::unexpected{filter.error()};
        }
        made.profiles_.push_back({.name = std::string{name}, .filter = *filter});
    }
    return made;
}

auto collision_catalog::load(
    const std::filesystem::path& file
) -> std::expected<collision_catalog, std::string> {
    std::ifstream input{file, std::ios::binary};
    if (!input) {
        return std::unexpected{
            std::format("{}: cannot open collision catalog", file.generic_string())
        };
    }
    const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    if (input.bad()) {
        return std::unexpected{
            std::format("{}: cannot read collision catalog", file.generic_string())
        };
    }
    auto loaded = parse(text);
    if (!loaded) {
        return std::unexpected{std::format("{}: {}", file.generic_string(), loaded.error())};
    }
    return loaded;
}

auto collision_catalog::minimal() -> collision_catalog {
    return collision_catalog{{"terrain"}, {}};
}

auto collision_catalog::bit(
    std::string_view name
) const -> uint32 {
    const auto found = std::ranges::find(names_, name);
    return found != names_.end() ? uint32{1} << static_cast<uint32>(found - names_.begin()) : 0;
}

auto collision_catalog::profile(
    std::string_view name
) const -> const collision_profile* {
    const auto found = std::ranges::find(profiles_, name, &collision_profile::name);
    return found != profiles_.end() ? std::addressof(*found) : nullptr;
}

auto collision_catalog::compile_mask(
    std::span<const std::string> names
) const -> std::expected<uint32, std::string> {
    return compile_names(names, *this, "mask");
}

auto collision_catalog::remap_mask(
    uint32 mask, const collision_catalog& source
) const -> std::expected<uint32, std::string> {
    uint32 remapped = 0;
    for (std::size_t index = 0; index < source.names_.size(); ++index) {
        const uint32 old_bit = uint32{1} << static_cast<uint32>(index);
        if ((mask & old_bit) == 0) {
            continue;
        }
        const uint32 new_bit = bit(source.names_[index]);
        if (new_bit == 0) {
            return std::unexpected{
                std::format("mask: target catalog has no category '{}'", source.names_[index])
            };
        }
        remapped |= new_bit;
        mask &= ~old_bit;
    }
    if (mask != 0) {
        return std::unexpected{"mask: bits outside source catalog"};
    }
    return remapped;
}

auto collision_catalog::resolve(
    std::string_view name, const collision_overrides& overrides, collision_target target
) const -> std::expected<physics::collision_filter, std::string> {
    const auto* chosen = profile(name);
    if (chosen == nullptr) {
        return std::unexpected{std::format("profile '{}': unknown profile", name)};
    }
    physics::collision_filter made = chosen->filter;
    const std::string path         = std::format("profile '{}'", name);
    if (overrides.category) {
        made.category = bit(*overrides.category);
        if (made.category == 0) {
            return std::unexpected{
                path + ".override_category: unknown category '" + *overrides.category + "'"
            };
        }
    }
    if (overrides.block_mask) {
        const auto mask =
            compile_names(*overrides.block_mask, *this, path + ".override_block_mask");
        if (!mask) {
            return std::unexpected{mask.error()};
        }
        made.block_mask = *mask;
    }
    if (overrides.overlap_mask) {
        const auto mask =
            compile_names(*overrides.overlap_mask, *this, path + ".override_overlap_mask");
        if (!mask) {
            return std::unexpected{mask.error()};
        }
        made.overlap_mask = *mask;
    }
    if (overrides.mode) {
        made.mode = *overrides.mode;
    }
    if (overrides.overlap_events) {
        made.overlap_events = *overrides.overlap_events;
    }
    if (overrides.contact_events) {
        made.contact_events = *overrides.contact_events;
    }
    if (const auto checked = validate_filter(made, path); !checked) {
        return std::unexpected{checked.error()};
    }
    if (target == collision_target::collider && made.category == bit("terrain")) {
        return std::unexpected{path + ".category: terrain is reserved for the voxel field"};
    }
    if (target == collision_target::field && made.category != bit("terrain")) {
        return std::unexpected{path + ".category: the voxel field requires terrain"};
    }
    if (target != collision_target::collider && target != collision_target::field &&
        target != collision_target::query) {
        return std::unexpected{path + ": invalid collision target"};
    }
    return made;
}

}  // namespace vw::ecs
