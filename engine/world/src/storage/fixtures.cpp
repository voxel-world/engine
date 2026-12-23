module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

namespace {

constexpr log::log_category lc_fixtures{"fixtures"};

auto mix(
    uint64 seed, uint64 value
) -> uint64 {
    return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U));
}

auto mix_text(
    uint64 seed, std::string_view text
) -> uint64 {
    return mix(seed, std::hash<std::string_view>{}(text));
}

}  // namespace

auto fixture_kinds::add(
    std::string key, spawn_fn spawn
) -> void {
    const auto found = std::ranges::find(kinds_, key, &std::pair<std::string, spawn_fn>::first);
    if (found != kinds_.end()) {
        found->second = std::move(spawn);
        return;
    }
    kinds_.emplace_back(std::move(key), std::move(spawn));
}

auto fixture_kinds::find(
    std::string_view key
) const -> const spawn_fn* {
    const auto found = std::ranges::find(kinds_, key, &std::pair<std::string, spawn_fn>::first);
    return found != kinds_.end() ? &found->second : nullptr;
}

auto fixture_state_codecs::find(
    std::string_view tag
) const -> const fixture_state_codec* {
    const auto found = std::ranges::find(codecs_, tag, &fixture_state_codec::tag);
    return found != codecs_.end() ? &*found : nullptr;
}

auto fixture_state_codecs::blocks_of(
    const registry& reg, entity ent, std::span<const ::vw::content::fixture_block> previous
) const -> std::vector<::vw::content::fixture_block> {
    std::vector<::vw::content::fixture_block> blocks;
    for (const auto& codec : codecs_) {
        const auto unread = std::ranges::find_if(previous, [&](const auto& block) {
            return block.tag == codec.tag && block.version != codec.version;
        });
        if (unread != previous.end()) {
            blocks.push_back(*unread);
            continue;
        }
        if (auto bytes = codec.write(reg, ent)) {
            blocks.push_back(
                {.tag = codec.tag, .version = codec.version, .bytes = std::move(*bytes)}
            );
        }
    }
    for (const auto& kept : previous) {
        if (find(kept.tag) == nullptr) {
            blocks.push_back(kept);
        }
    }
    return blocks;
}

auto fixture_state_codecs::restore(
    registry& reg, entity ent, std::span<const ::vw::content::fixture_block> blocks
) const -> void {
    for (const auto& block : blocks) {
        const auto* codec = find(block.tag);
        if (codec == nullptr) {
            log::warn(
                lc_fixtures, "fixture state '{}' has no codec and is kept as bytes", block.tag
            );
            continue;
        }
        if (!codec->read(reg, ent, block.version, block.bytes)) {
            log::warn(
                lc_fixtures,
                "fixture state '{}' version {} was not restored",
                block.tag,
                block.version
            );
        }
    }
}

auto fixture_records_hash(
    std::span<const ::vw::content::fixture_record> records
) -> uint64 {
    uint64 seed = records.size();
    for (const auto& record : records) {
        seed = mix_text(seed, record.kind);
        seed = mix(seed, static_cast<uint64>(static_cast<uint32>(record.cell.x)));
        seed = mix(seed, static_cast<uint64>(static_cast<uint32>(record.cell.y)));
        seed = mix(seed, static_cast<uint64>(static_cast<uint32>(record.cell.z)));
        seed = mix(seed, (uint64{record.rotation} << 8U) | record.variant);
        for (const auto& block : record.blocks) {
            seed = mix_text(seed, block.tag);
            seed = mix(seed, block.version);
            seed = mix_text(
                seed,
                std::string_view{
                    reinterpret_cast<const char*>(block.bytes.data()), block.bytes.size()
                }
            );
        }
    }
    return seed;
}

}  // namespace vw::ecs
