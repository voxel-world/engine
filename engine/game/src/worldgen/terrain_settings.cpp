module vw.game.worldgen;

import std;
import vw.core;
import vw.world;

namespace vw::game {

namespace {

using P = terrain_params;

struct terrain_number_field {
    std::string_view key;
    std::variant<float32 terrain_params::*, int32 terrain_params::*> member;
    float32 min    = 0.0F;
    float32 max    = 1.0F;
    bool automatic = false;
};

constexpr std::array number_fields = {
    terrain_number_field{"region_spacing_voxels", &P::region_spacing_voxels, 256.0F, 4096.0F},
    terrain_number_field{"region_ring_density", &P::region_ring_density, 5.0F, 7.0F},
    terrain_number_field{"region_count_variation", &P::region_count_variation},
    terrain_number_field{"region_radial_jitter", &P::region_radial_jitter, 0.0F, 0.45F},
    terrain_number_field{"region_size_variation", &P::region_size_variation},
    terrain_number_field{"region_bend", &P::region_bend},
    terrain_number_field{"region_merge_chance", &P::region_merge_chance},
    terrain_number_field{"region_cross_ring_merge", &P::region_cross_ring_merge},
    terrain_number_field{"region_merge_limit", &P::region_merge_limit, 1.0F, 3.0F},
    terrain_number_field{"region_stretch", &P::region_stretch},
    terrain_number_field{"region_jitter", &P::region_jitter, 0.0F, 0.45F},
    terrain_number_field{"region_warp_voxels", &P::region_warp_voxels, 0.0F, 200.0F},
    terrain_number_field{"region_warp_frequency", &P::region_warp_frequency, 0.0005F, 0.02F},
    terrain_number_field{"height_scale", &P::height_scale, 0.2F, 2.0F},
    terrain_number_field{"relief_warp_frequency", &P::relief_warp_frequency, 0.0005F, 0.02F},
    terrain_number_field{"relief_warp_voxels", &P::relief_warp_voxels, 0.0F, 120.0F},
    terrain_number_field{"landscape_frequency", &P::landscape_frequency, 0.0002F, 0.01F},
    terrain_number_field{"moisture_frequency", &P::moisture_frequency, 0.0002F, 0.02F},
    terrain_number_field{"biome_blend", &P::biome_blend, 0.01F, 0.5F},
    terrain_number_field{"tone_blend", &P::tone_blend, 0.01F, 1.0F},
    terrain_number_field{"tree_density", &P::tree_density, 0.0F, 2.0F},
    terrain_number_field{"grass_density", &P::grass_density, 0.0F, 2.0F},
    terrain_number_field{"cave_density", &P::cave_density},
    terrain_number_field{"cave_branching", &P::cave_branching},
    terrain_number_field{"cave_depth_chunks", &P::dungeon_depth_chunks, 1.0F, 8.0F},
    terrain_number_field{"dungeons_min", &P::dungeons_min, 1.0F, 3.0F},
    terrain_number_field{"dungeons_max", &P::dungeons_max, 1.0F, 3.0F},
    terrain_number_field{"dungeon_floors", &P::dungeon_floors, 2.0F, 6.0F, true},
    terrain_number_field{"dungeon_rooms", &P::dungeon_rooms, 8.0F, 16.0F, true},
    terrain_number_field{"dungeon_branching", &P::dungeon_branching},
    terrain_number_field{"ruins_density", &P::ruins_density},
    terrain_number_field{"graveyard_density", &P::graveyard_density},
};

struct terrain_flag_field {
    std::string_view key;
    bool terrain_params::* member;
};

constexpr std::array flag_fields = {
    terrain_flag_field{"caves", &P::caves},
    terrain_flag_field{"plants", &P::plants},
};

auto failure(
    const json::cursor& at, std::string_view message
) -> std::unexpected<std::string> {
    return std::unexpected{std::format("{}: {}", at.path(), message)};
}

auto plain_number(
    float32 value
) -> json::value {
    float64 shortest       = 0.0;
    const std::string text = std::format("{}", value);
    std::from_chars(text.data(), text.data() + text.size(), shortest);
    return json::value{shortest};
}

auto parse_world(
    const json::cursor& world, terrain_params& out
) -> std::expected<void, std::string> {
    const auto fields = world.fields();
    if (!fields) {
        return std::unexpected{json::describe(fields.error())};
    }

    for (const auto& [key, item] : *fields) {
        if (const auto flag = std::ranges::find(flag_fields, key, &terrain_flag_field::key);
            flag != flag_fields.end()) {
            const auto value = item.boolean();
            if (!value) {
                return std::unexpected{json::describe(value.error())};
            }
            out.*(flag->member) = *value;
            continue;
        }

        const auto field = std::ranges::find(number_fields, key, &terrain_number_field::key);
        if (field == number_fields.end()) {
            return failure(item, "unknown setting");
        }
        const auto value = item.number();
        if (!value) {
            return std::unexpected{json::describe(value.error())};
        }
        if (std::abs(*value) > std::numeric_limits<float32>::max() ||
            (static_cast<float32>(*value) < field->min && !(field->automatic && *value == 0)) ||
            (std::holds_alternative<int32 P::*>(field->member) && std::trunc(*value) != *value) ||
            static_cast<float32>(*value) > field->max) {
            return failure(item, "terrain setting outside allowed bounds");
        }
        std::visit(
            [&](auto member) {
                using field_type = std::remove_reference_t<decltype(out.*member)>;
                if constexpr (std::is_same_v<field_type, int32>) {
                    out.*member = static_cast<int32>(std::lround(*value));
                } else {
                    out.*member = static_cast<float32>(*value);
                }
            },
            field->member
        );
    }
    if (out.dungeons_min > out.dungeons_max)
        return failure(world, "dungeons_min exceeds dungeons_max");
    return {};
}

auto read_value(
    const json::cursor& item, float32& out, const voxel_catalog&
) -> std::expected<void, std::string> {
    const auto value = item.number();
    if (!value) {
        return std::unexpected{json::describe(value.error())};
    }
    if (std::abs(*value) > std::numeric_limits<float32>::max())
        return failure(item, "number outside allowed bounds");
    out = static_cast<float32>(*value);
    return {};
}

auto read_value(
    const json::cursor& item, int32& out, const voxel_catalog&
) -> std::expected<void, std::string> {
    const auto value = item.number();
    if (!value) {
        return std::unexpected{json::describe(value.error())};
    }
    if (*value < std::numeric_limits<int32>::min() || *value > std::numeric_limits<int32>::max())
        return failure(item, "integer outside allowed bounds");
    out = static_cast<int32>(std::lround(*value));
    return {};
}

auto row_named(
    std::string_view name
) -> const color_group* {
    const auto found = std::ranges::find(color_ids::groups, name, &color_group::name);
    return found == color_ids::groups.end() ? nullptr : &*found;
}

auto row_name(
    const color_span& row
) -> std::string_view {
    const auto found = std::ranges::find(color_ids::groups, row.first, &color_group::first);
    return found == color_ids::groups.end() ? std::string_view{"?"} : found->name;
}

auto read_value(
    const json::cursor& item, tone_ramp& out, const voxel_catalog& voxels
) -> std::expected<void, std::string> {
    const auto fields = item.fields();
    if (!fields) {
        return std::unexpected{json::describe(fields.error())};
    }

    for (const auto& [key, value] : *fields) {
        if (key == "row") {
            const auto name = value.string();
            if (!name) {
                return std::unexpected{json::describe(name.error())};
            }
            const color_group* row = row_named(*name);
            if (row == nullptr) {
                std::string known;
                for (const auto& group : color_ids::groups) {
                    known += std::format("{}{}", known.empty() ? "" : ", ", group.name);
                }
                return failure(
                    value, std::format("no palette row named '{}', known: {}", *name, known)
                );
            }
            out.row = color_span{row->first.value, row->count};
            continue;
        }

        if (key == "material") {
            const auto name = value.string();
            if (!name) {
                return std::unexpected{json::describe(name.error())};
            }
            const auto found = voxels.materials.find(*name);
            if (!found) {
                std::string known;
                for (const material_def& row : voxels.materials.all()) {
                    if (!voxels.materials.known(row.id)) {
                        continue;
                    }
                    known += std::format("{}{}", known.empty() ? "" : ", ", row.name);
                }
                return failure(
                    value, std::format("no material named '{}', known: {}", *name, known)
                );
            }
            out.material = *found;
            continue;
        }

        float32* number = key == "from" ? &out.from :
            key == "to"                 ? &out.to :
            key == "spot_frequency"     ? &out.spot_frequency :
            key == "spot_contrast"      ? &out.spot_contrast :
                                          nullptr;
        if (number == nullptr) {
            return failure(
                value,
                "unknown ramp setting, expected row, material, from, to, spot_frequency or "
                "spot_contrast"
            );
        }
        const auto read = read_value(value, *number, voxels);
        if (!read) {
            return read;
        }
    }
    return {};
}

auto parse_biome(
    const json::cursor& entry, terrain_biome& biome, const voxel_catalog& voxels
) -> std::expected<void, std::string> {
    const auto fields = entry.fields();
    if (!fields) {
        return std::unexpected{json::describe(fields.error())};
    }

    for (const auto& [key, item] : *fields) {
        bool known = false;
        std::expected<void, std::string> read{};
        visit_biome_fields(biome, [&](std::string_view name, auto& value, auto... limits) {
            if (known || name != key) {
                return;
            }
            known = true;
            read  = read_value(item, value, voxels);
            if constexpr (sizeof...(limits) == 2) {
                if (read) {
                    const auto [low, high] = std::array{limits...};
                    const auto number      = static_cast<float64>(value);
                    if (number < low || number > high)
                        read = failure(item, "biome setting outside allowed bounds");
                }
            }
        });
        if (!known) {
            return failure(item, std::format("unknown setting of biome '{}'", biome_name(biome)));
        }
        if (!read) {
            return read;
        }
    }
    return {};
}

auto parse_biomes(
    const json::cursor& section, std::vector<terrain_biome>& biomes, const voxel_catalog& voxels
) -> std::expected<void, std::string> {
    const auto entries = section.fields();
    if (!entries) {
        return std::unexpected{json::describe(entries.error())};
    }

    for (const auto& [key, entry] : *entries) {
        const auto biome = std::ranges::find(biomes, key, biome_name);
        if (biome == biomes.end()) {
            std::string known;
            for (const auto& each : biomes) {
                known += std::format("{}{}", known.empty() ? "" : ", ", biome_name(each));
            }
            return failure(entry, std::format("no biome named '{}', known: {}", key, known));
        }
        const auto parsed = parse_biome(entry, *biome, voxels);
        if (!parsed) {
            return parsed;
        }
    }
    return {};
}

auto write_value(
    float32 value, const voxel_catalog&
) -> json::value {
    return plain_number(value);
}

auto write_value(
    int32 value, const voxel_catalog&
) -> json::value {
    return json::value{value};
}

auto write_value(
    const tone_ramp& ramp, const voxel_catalog& voxels
) -> json::value {
    json::object out;
    out.set("row", json::value{std::string{row_name(ramp.row)}});
    out.set("material", json::value{std::string{voxels.materials.get(ramp.material).name}});
    out.set("from", plain_number(ramp.from));
    out.set("to", plain_number(ramp.to));
    out.set("spot_frequency", plain_number(ramp.spot_frequency));
    out.set("spot_contrast", plain_number(ramp.spot_contrast));
    return json::value{std::move(out)};
}

auto dump_biome(
    const terrain_biome& biome, const voxel_catalog& voxels
) -> std::optional<json::value> {
    const terrain_biome stock = stock_biome(biome);

    std::vector<std::string> stock_values;
    visit_biome_fields(stock, [&](std::string_view, const auto& value, auto...) {
        stock_values.push_back(json::dump(write_value(value, voxels), {}));
    });

    json::object entry;
    bool changed      = false;
    std::size_t index = 0;
    visit_biome_fields(biome, [&](std::string_view key, const auto& value, auto...) {
        json::value written = write_value(value, voxels);
        if (json::dump(written, {}) != stock_values[index]) {
            entry.set(std::string{key}, std::move(written));
            changed = true;
        }
        ++index;
    });

    if (!changed) {
        return std::nullopt;
    }
    return json::value{std::move(entry)};
}

}  // namespace

auto terrain_number_count() -> std::size_t {
    return number_fields.size();
}

auto terrain_number(
    terrain_params& params, std::size_t index
) -> terrain_number_slot {
    const auto& field = number_fields[index];
    return {
        .key   = field.key,
        .value = std::visit(
            [&params](auto member) -> std::variant<float32*, int32*> { return &(params.*member); },
            field.member
        ),
        .min       = field.min,
        .max       = field.max,
        .automatic = field.automatic,
    };
}

auto terrain_flag_count() -> std::size_t {
    return flag_fields.size();
}

auto terrain_flag_key(
    std::size_t index
) -> std::string_view {
    return flag_fields[index].key;
}

auto terrain_flag(
    terrain_params& params, std::size_t index
) -> bool& {
    return params.*(flag_fields[index].member);
}

auto parse_terrain_settings(
    std::string_view text, const voxel_catalog& voxels, terrain_params base
) -> std::expected<terrain_params, std::string> {
    const auto document = json::parse(text);
    if (!document) {
        return std::unexpected{json::describe(document.error())};
    }

    const json::cursor root{*document};
    const auto sections = root.fields();
    if (!sections) {
        return std::unexpected{json::describe(sections.error())};
    }

    for (const auto& [key, section] : *sections) {
        if (key == "world") {
            const auto parsed = parse_world(section, base);
            if (!parsed) {
                return std::unexpected{parsed.error()};
            }
            continue;
        }

        if (key == "biomes") {
            const auto parsed = parse_biomes(section, base.biomes, voxels);
            if (!parsed) {
                return std::unexpected{parsed.error()};
            }
            continue;
        }

        return failure(section, "unknown section, expected 'world' or 'biomes'");
    }

    return base;
}

auto load_terrain_settings(
    const std::filesystem::path& file, const voxel_catalog& voxels, terrain_params base
) -> std::expected<terrain_params, std::string> {
    const auto text = vw::fs::read_text(file);
    if (!text) {
        return std::unexpected{text.error().describe()};
    }
    auto params = parse_terrain_settings(*text, voxels, std::move(base));
    if (!params) {
        const auto path = file.generic_u8string();
        return std::unexpected{
            std::format("{}: {}", std::string{path.begin(), path.end()}, params.error())
        };
    }
    return params;
}

auto dump_terrain_settings(
    const terrain_params& params, const voxel_catalog& voxels
) -> std::string {
    const bool prototype = std::ranges::any_of(params.biomes, [](const terrain_biome& biome) {
        return std::holds_alternative<landform_biome>(biome);
    });
    const auto stock     = prototype ? prototype_terrain() : terrain_params{};

    json::object world;
    for (const auto& flag : flag_fields) {
        if (params.*(flag.member) != stock.*(flag.member)) {
            world.set(std::string{flag.key}, json::value{params.*(flag.member)});
        }
    }
    for (const auto& field : number_fields) {
        std::visit(
            [&](auto member) {
                if (params.*member != stock.*member) {
                    world.set(std::string{field.key}, write_value(params.*member, voxels));
                }
            },
            field.member
        );
    }

    json::object biomes;
    for (const auto& biome : params.biomes) {
        if (auto entry = dump_biome(biome, voxels)) {
            biomes.set(std::string{biome_name(biome)}, std::move(*entry));
        }
    }

    json::object root;
    root.set("world", json::value{std::move(world)});
    root.set("biomes", json::value{std::move(biomes)});
    return json::dump(json::value{std::move(root)}, {.indent = 2});
}

auto save_terrain_settings(
    const std::filesystem::path& file, const terrain_params& params, const voxel_catalog& voxels
) -> std::expected<void, std::string> {
    const auto saved =
        fs::write_text(file, dump_terrain_settings(params, voxels) + '\n', fs::write_mode::replace);
    if (!saved) {
        return std::unexpected{saved.error().describe()};
    }
    return {};
}

}  // namespace vw::game
