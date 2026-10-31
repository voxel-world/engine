module vw.world;

import std;
import vw.core;

namespace vw::ecs {

layer_table::layer_table() {
    for (const auto name : builtin_layers) {
        names_.emplace_back(name);
    }
}

auto layer_table::parse(
    std::string_view text
) -> std::expected<layer_table, std::string> {
    const auto document = json::parse(text);
    if (!document) {
        return std::unexpected{json::describe(document.error())};
    }
    const json::cursor root{*document};
    const auto listed = root["layers"].elements();
    if (!listed) {
        return std::unexpected{json::describe(listed.error())};
    }
    layer_table made;
    for (const auto& one : *listed) {
        const auto name = one.string();
        if (!name) {
            return std::unexpected{json::describe(name.error())};
        }
        if (name->empty() || name->find(' ') != std::string_view::npos) {
            return std::unexpected{std::format("{}: '{}' cannot name a layer", one.path(), *name)};
        }
        if (made.bit(*name) != 0) {
            continue;
        }
        if (made.ensure(*name) == 0) {
            return std::unexpected{std::format("{}: no room for layer '{}'", one.path(), *name)};
        }
    }
    return made;
}

auto layer_table::load(
    const std::filesystem::path& file
) -> std::expected<layer_table, std::string> {
    std::ifstream in{file, std::ios::binary};
    if (!in) {
        return std::unexpected{std::format("cannot open {}", file.generic_string())};
    }
    const std::string text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    return parse(text);
}

auto layer_table::ensure(
    std::string_view name
) -> layer_mask {
    if (const layer_mask found = bit(name); found != 0) {
        return found;
    }
    if (names_.size() >= most_layers || name.empty()) {
        return 0;
    }
    names_.emplace_back(name);
    return 1U << static_cast<uint32>(names_.size() - 1);
}

auto layer_table::bit(
    std::string_view name
) const -> layer_mask {
    const auto found = std::ranges::find(names_, name);
    return found != names_.end() ? 1U << static_cast<uint32>(found - names_.begin()) : 0;
}

auto layer_table::mask_of(
    std::string_view words
) const -> layer_mask {
    layer_mask mask = 0;
    for (const auto word : std::views::split(words, ' ')) {
        mask |= bit(std::string_view{word.begin(), word.end()});
    }
    return mask;
}

auto layer_table::words_of(
    layer_mask mask
) const -> std::string {
    std::string text;
    for (std::size_t at = 0; at < names_.size(); ++at) {
        if ((mask & (1U << static_cast<uint32>(at))) != 0) {
            text += text.empty() ? "" : " ";
            text += names_[at];
        }
    }
    return text;
}

auto remap_legacy_layers(
    layer_mask mask, const layer_table& source, const collision_catalog& target
) -> std::expected<uint32, std::string> {
    std::vector<std::string> names;
    const auto source_names = source.names();
    for (uint32 index = 0; index < 32; ++index) {
        const uint32 bit = 1U << index;
        if ((mask & bit) == 0) {
            continue;
        }
        if (index >= source_names.size()) {
            return std::unexpected{std::format("legacy layer bit {} has no source name", index)};
        }
        names.push_back(source_names[index]);
    }
    return target.compile_mask(names);
}

}  // namespace vw::ecs
