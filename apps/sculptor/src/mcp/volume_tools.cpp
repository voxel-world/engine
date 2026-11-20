module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

namespace vw::sculptor::mcp {

namespace {

constexpr std::size_t max_cells_in_layers = 40'000;
constexpr std::size_t max_cells_in_write  = 2'000'000;

constexpr char air_symbol = '.';
constexpr std::string_view voxel_symbols =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+*#@";

constexpr std::string_view get_schema = R"({
    "type": "object",
    "properties": {
        "node": {"type": "string", "description": "Name of the node whose volume to read."},
        "min": {"type": "array", "items": {"type": "integer"}, "minItems": 3, "maxItems": 3, "description": "Low corner [x, y, z] of the region to return as layers. Defaults to the low corner of the occupied voxels."},
        "max": {"type": "array", "items": {"type": "integer"}, "minItems": 3, "maxItems": 3, "description": "High corner [x, y, z] of the region, inclusive. Defaults to the high corner of the occupied voxels."}
    },
    "required": ["node"],
    "additionalProperties": false
})";

constexpr std::string_view write_schema = R"({
    "type": "object",
    "properties": {
        "node": {"type": "string", "description": "Name of the node whose volume to write."},
        "recolor": {
            "description": "Voxels to repaint, applied before everything else and in order: every voxel of one kind becomes another, the shape stays. Each entry reads the volume as it stands before the call.",
            "type": "array",
            "items": {
                "type": "object",
                "properties": {
                    "from": {"description": "Voxel to replace: a name from palette_list or its index.", "type": ["string", "integer"]},
                    "to": {"description": "Voxel it becomes: a name, an index, or 'air' to remove it.", "type": ["string", "integer", "null"]},
                    "min": {"type": "array", "items": {"type": "integer"}, "minItems": 3, "maxItems": 3, "description": "Low corner of the region to repaint. Default the whole volume."},
                    "max": {"type": "array", "items": {"type": "integer"}, "minItems": 3, "maxItems": 3, "description": "High corner of the region, inclusive. Default the whole volume."}
                },
                "required": ["from", "to"],
                "additionalProperties": false
            }
        },
        "symmetry": {"enum": ["x", "y", "z"], "description": "Write every cell twice: where it is given and at its mirror image across the plane through the pivot that this axis is normal to. Both halves of a symmetric part are drawn by drawing one."},
        "boxes": {
            "description": "Solid boxes, applied after recolor and in order. Corners are inclusive.",
            "type": "array",
            "items": {
                "type": "object",
                "properties": {
                    "min": {"type": "array", "items": {"type": "integer"}, "minItems": 3, "maxItems": 3},
                    "max": {"type": "array", "items": {"type": "integer"}, "minItems": 3, "maxItems": 3},
                    "voxel": {"description": "Voxel name from palette_list, its index, or 'air' to erase.", "type": ["string", "integer", "null"]},
                    "material": {"type": "string", "description": "Material name from material_list. Default 'inert'."}
                },
                "required": ["min", "max", "voxel"],
                "additionalProperties": false
            }
        },
        "points": {
            "description": "Single voxels, applied after the boxes.",
            "type": "array",
            "items": {
                "type": "object",
                "properties": {
                    "voxel": {"description": "Voxel name from palette_list, its index, or 'air' to erase.", "type": ["string", "integer", "null"]},
                    "material": {"type": "string", "description": "Material name from material_list. Default 'inert'."},
                    "at": {"type": "array", "items": {"type": "array", "items": {"type": "integer"}, "minItems": 3, "maxItems": 3}, "description": "Positions [x, y, z] to set to this voxel."}
                },
                "required": ["voxel", "at"],
                "additionalProperties": false
            }
        },
        "layers": {
            "description": "Voxels drawn as text, applied last; the shape volume_get returns. slices[k] is the layer y = origin.y + k, its row j is z = origin.z + j, and the character i of a row is x = origin.x + i. '.' is air; every other character must be in the legend.",
            "type": "object",
            "properties": {
                "origin": {"type": "array", "items": {"type": "integer"}, "minItems": 3, "maxItems": 3, "description": "Position of the first character of the first row of the first slice. Default [0, 0, 0]."},
                "legend": {"type": "object", "description": "Maps a character to a voxel name or index.", "additionalProperties": {"type": ["string", "integer"]}},
                "slices": {"type": "array", "items": {"type": "array", "items": {"type": "string"}}},
                "material_legend": {"type": "object", "description": "Maps a character of material_slices to a material name from material_list.", "additionalProperties": {"type": "string"}},
                "material_slices": {"type": "array", "items": {"type": "array", "items": {"type": "string"}}, "description": "Materials of the same cells, laid out exactly as slices; '.' and cells beyond a row are inert. Without it every voxel drawn is inert."},
                "air": {"enum": ["erase", "keep"], "description": "What '.' does: 'erase' clears the cell (default), 'keep' leaves it as it is."}
            },
            "required": ["legend", "slices"],
            "additionalProperties": false
        }
    },
    "required": ["node"],
    "additionalProperties": false
})";

constexpr std::string_view set_material_schema = R"({
    "type": "object",
    "properties": {
        "node": {"type": "string", "description": "Name of the node whose volume to change."},
        "material": {"type": "string", "description": "Material name from material_list."},
        "min": {"type": "array", "items": {"type": "integer"}, "minItems": 3, "maxItems": 3, "description": "Low corner [x, y, z] of the region. Default the whole volume."},
        "max": {"type": "array", "items": {"type": "integer"}, "minItems": 3, "maxItems": 3, "description": "High corner of the region, inclusive. Default the whole volume."},
        "at": {"type": "array", "items": {"type": "array", "items": {"type": "integer"}, "minItems": 3, "maxItems": 3}, "description": "Single positions [x, y, z] instead of a region."}
    },
    "required": ["node", "material"],
    "additionalProperties": false
})";

constexpr std::string_view reshape_schema = R"({
    "type": "object",
    "properties": {
        "node": {"type": "string", "description": "Name of the node whose volume to reshape."},
        "resize": {
            "description": "Add cells at the low and the high side of each axis; a negative amount removes them. Growing at the low side moves every voxel and the pivot up by that amount.",
            "type": "object",
            "properties": {
                "min": {"type": "array", "items": {"type": "integer"}, "minItems": 3, "maxItems": 3, "description": "Cells to add before x, y and z = 0. Default [0, 0, 0]."},
                "max": {"type": "array", "items": {"type": "integer"}, "minItems": 3, "maxItems": 3, "description": "Cells to add after the last x, y and z. Default [0, 0, 0]."}
            },
            "additionalProperties": false
        },
        "trim": {"type": "boolean", "description": "true cuts the volume down to its occupied voxels."},
        "rotate": {
            "type": "object",
            "description": "Turn the voxels about an axis through the pivot, in quarter turns.",
            "properties": {
                "axis": {"enum": ["x", "y", "z"]},
                "quarter_turns": {"type": "integer", "description": "1 is 90 degrees, -1 the other way, 2 is 180."}
            },
            "required": ["axis", "quarter_turns"],
            "additionalProperties": false
        },
        "mirror": {"enum": ["x", "y", "z"], "description": "Flip the voxels along this axis through the pivot."}
    },
    "required": ["node"],
    "additionalProperties": false
})";

constexpr std::string_view pivot_schema = R"({
    "type": "object",
    "properties": {
        "node": {"type": "string", "description": "Name of the node whose volume to change."},
        "pivot": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "The point of the volume, in voxel coordinates, that sits at the origin of the node. May be fractional."}
    },
    "required": ["node", "pivot"],
    "additionalProperties": false
})";

constexpr std::string_view rename_schema = R"({
    "type": "object",
    "properties": {
        "node": {"type": "string", "description": "Name of a node that holds the volume."},
        "name": {"type": "string", "description": "New file name of the volume, without folder or extension."},
        "overwrite": {"type": "boolean", "description": "Replace a stray volume file of that name. Default false."}
    },
    "required": ["node", "name"],
    "additionalProperties": false
})";

[[nodiscard]] auto label_of(
    const voxel_catalog& registry, color_id value
) -> json::value {
    if (value.is_empty()) {
        return "air";
    }
    if (registry.colors.known(value) && !registry.colors.get(value).name.empty()) {
        return registry.colors.get(value).name;
    }
    return value.value;
}

[[nodiscard]] auto known_materials(
    const voxel_catalog& catalog
) -> std::string {
    std::string names;
    for (const material_def& row : catalog.materials.all()) {
        if (!catalog.materials.known(row.id)) {
            continue;
        }
        names += names.empty() ? "" : ", ";
        names += row.name;
    }
    return names;
}

[[nodiscard]] auto material_named(
    const voxel_catalog& catalog, std::string_view path, std::string_view name
) -> std::expected<material_id, std::string> {
    if (const auto found = catalog.materials.find(name)) {
        return *found;
    }
    return std::unexpected(
        std::format(
            "{}: there is no material named '{}'; there are: {}",
            path,
            name,
            known_materials(catalog)
        )
    );
}

[[nodiscard]] auto read_material(
    const voxel_catalog& catalog, const json::cursor& at
) -> std::expected<material_id, std::string> {
    const json::value* given = at.get();
    if (given == nullptr || given->is_null()) {
        return material_ids::inert;
    }
    if (const std::string* name = given->as_string()) {
        return material_named(catalog, at.path(), *name);
    }
    return std::unexpected(
        std::format(
            "{}: expected a material name; there are: {}", at.path(), known_materials(catalog)
        )
    );
}

[[nodiscard]] auto cells_of(
    const vw::content::voxel_bounds& region
) -> std::size_t {
    const vec3i size = region.size();
    return static_cast<std::size_t>(size.x) * static_cast<std::size_t>(size.y) *
        static_cast<std::size_t>(size.z);
}

[[nodiscard]] auto describe_bounds(
    const vw::content::voxel_bounds& bounds
) -> json::value {
    return json::object{{"min", json_of(bounds.min)}, {"max", json_of(bounds.max)}};
}

[[nodiscard]] auto count_solid(
    const vw::content::content_read_view& model
) -> std::size_t {
    const vec3i size = model.size();

    std::size_t count = 0;
    vec3i at;
    for (at.x = 0; at.x < size.x; ++at.x) {
        for (at.y = 0; at.y < size.y; ++at.y) {
            for (at.z = 0; at.z < size.z; ++at.z) {
                count += model.is_empty(at.x, at.y, at.z) ? 0 : 1;
            }
        }
    }
    return count;
}

[[nodiscard]] auto describe_volume(
    const editor_bindings& bindings, std::string_view node
) -> json::object {
    const auto held = bindings.volumes->find(node);
    if (!held) {
        return json::object{{"node", node}};
    }

    const auto model = held->read();

    const auto ent    = bindings.state->scene.name_to_entity.at(std::string{node});
    const auto source = bindings.engine->get_world().get<ecs::model_component>(ent).source;

    const auto occupied = vw::content::occupied_bounds(*held);

    json::object summary{
        {"node", node},
        {"ref", json_or_null(source.str())},
        {"size", json_of(model.size())},
        {"pivot", json_of(model.pivot())},
        {"occupied", occupied ? describe_bounds(*occupied) : json::value{}},
        {"voxel_count", count_solid(model)},
    };
    return summary;
}

[[nodiscard]] auto describe_layers(
    const voxel_catalog& registry,
    const vw::content::content_read_view& model,
    const vw::content::voxel_bounds& region
) -> json::value {
    std::array<std::size_t, color_capacity> counts{};

    vec3i at;
    for (at.y = region.min.y; at.y <= region.max.y; ++at.y) {
        for (at.z = region.min.z; at.z <= region.max.z; ++at.z) {
            for (at.x = region.min.x; at.x <= region.max.x; ++at.x) {
                ++counts[model.get_color(at).value];
            }
        }
    }

    std::vector<uint8> used;
    for (std::size_t value = 1; value < counts.size(); ++value) {
        if (counts[value] > 0) {
            used.push_back(static_cast<uint8>(value));
        }
    }
    std::ranges::sort(used, [&counts](uint8 left, uint8 right) {
        return counts[left] != counts[right] ? counts[left] > counts[right] : left < right;
    });

    std::array<char, color_capacity> symbol_of{};
    symbol_of.fill('?');
    symbol_of[0] = air_symbol;

    json::object legend;
    for (std::size_t rank = 0; rank < used.size() && rank < voxel_symbols.size(); ++rank) {
        symbol_of[used[rank]] = voxel_symbols[rank];
        legend.set(std::string(1, voxel_symbols[rank]), label_of(registry, color_id{used[rank]}));
    }

    json::array slices;
    for (at.y = region.min.y; at.y <= region.max.y; ++at.y) {
        json::array rows;
        for (at.z = region.min.z; at.z <= region.max.z; ++at.z) {
            std::string row;
            for (at.x = region.min.x; at.x <= region.max.x; ++at.x) {
                row.push_back(symbol_of[model.get_color(at).value]);
            }
            rows.emplace_back(std::move(row));
        }
        slices.emplace_back(std::move(rows));
    }

    json::object layers{
        {"origin", json_of(region.min)},
        {"legend", std::move(legend)},
        {"slices", std::move(slices)},
    };

    std::array<bool, material_capacity> used_materials{};
    bool any_material = false;
    for (at.y = region.min.y; at.y <= region.max.y; ++at.y) {
        for (at.z = region.min.z; at.z <= region.max.z; ++at.z) {
            for (at.x = region.min.x; at.x <= region.max.x; ++at.x) {
                const material_id held     = model.get_material(at);
                used_materials[held.value] = true;
                any_material               = any_material || held != material_ids::inert;
            }
        }
    }
    if (!any_material) {
        return layers;
    }

    const material_catalog& table = registry.materials;

    std::array<char, material_capacity> material_symbol{};
    material_symbol.fill('?');
    material_symbol[0] = air_symbol;

    json::object material_legend;
    std::size_t rank = 0;
    for (std::size_t row = 1; row < used_materials.size() && rank < voxel_symbols.size(); ++row) {
        if (!used_materials[row]) {
            continue;
        }
        const std::string_view name = table.get(material_id{static_cast<uint8>(row)}).name;
        material_symbol[row]        = voxel_symbols[rank];
        material_legend.set(
            std::string(1, voxel_symbols[rank]),
            name.empty() ? json::value{static_cast<int64>(row)} : json::value{name}
        );
        ++rank;
    }

    json::array material_slices;
    for (at.y = region.min.y; at.y <= region.max.y; ++at.y) {
        json::array rows;
        for (at.z = region.min.z; at.z <= region.max.z; ++at.z) {
            std::string row;
            for (at.x = region.min.x; at.x <= region.max.x; ++at.x) {
                row.push_back(material_symbol[model.get_material(at).value]);
            }
            rows.emplace_back(std::move(row));
        }
        material_slices.emplace_back(std::move(rows));
    }

    layers.set("material_legend", std::move(material_legend));
    layers.set("material_slices", std::move(material_slices));
    return layers;
}

[[nodiscard]] auto read_position(
    const json::cursor& at
) -> std::expected<vec3i, std::string> {
    const auto elements = at.elements();
    if (!elements) {
        return std::unexpected(json::describe(elements.error()));
    }
    if (elements->size() != 3) {
        return std::unexpected(
            std::format(
                "{}: expected three integers [x, y, z], found {}", at.path(), elements->size()
            )
        );
    }

    std::array<int32, 3> axes{};
    for (std::size_t axis = 0; axis < axes.size(); ++axis) {
        const auto number = (*elements)[axis].integer();
        if (!number) {
            return std::unexpected(json::describe(number.error()));
        }
        axes[axis] = static_cast<int32>(std::clamp<int64>(
            *number, std::numeric_limits<int32>::min(), std::numeric_limits<int32>::max()
        ));
    }
    return vec3i{axes[0], axes[1], axes[2]};
}

[[nodiscard]] auto read_voxel(
    const voxel_catalog& registry, const json::cursor& at
) -> std::expected<color_id, std::string> {
    const json::value* given = at.get();
    if (given == nullptr) {
        return std::unexpected(
            std::format("{}: missing, expected a voxel name or index", at.path())
        );
    }
    if (given->is_null()) {
        return color_id{};
    }

    if (const std::string* name = given->as_string()) {
        if (*name == "air") {
            return color_id{};
        }
        if (const auto found = registry.colors.find(*name)) {
            return *found;
        }
        return std::unexpected(
            std::format(
                "{}: there is no voxel named '{}'; palette_list names them", at.path(), *name
            )
        );
    }

    if (const auto index = given->as_integer()) {
        if (*index == 0) {
            return color_id{};
        }
        if (*index > 0 && *index < static_cast<int64>(color_capacity) &&
            registry.colors.known(color_id{static_cast<uint8>(*index)})) {
            return color_id{static_cast<uint8>(*index)};
        }
        return std::unexpected(
            std::format(
                "{}: there is no voxel with index {}; palette_list names them", at.path(), *index
            )
        );
    }

    return std::unexpected(std::format("{}: expected a voxel name or index", at.path()));
}

[[nodiscard]] auto outside(
    const json::cursor& at, vec3i position, vec3i size
) -> std::string {
    return std::format(
        "{}: [{}, {}, {}] is outside the volume, which spans [0, 0, 0] to [{}, {}, {}]; grow it "
        "with volume_reshape first",
        at.path(),
        position.x,
        position.y,
        position.z,
        size.x - 1,
        size.y - 1,
        size.z - 1
    );
}

class edit_collector final {
public:
    edit_collector(
        const voxel_catalog& registry, vec3i size
    )
        : registry_(&registry), size_(size) {}

    auto add_boxes(
        const json::cursor& boxes
    ) -> void {
        const auto elements = boxes.elements();
        if (!elements) {
            fail_(json::describe(elements.error()));
            return;
        }

        for (const json::cursor& box : *elements) {
            argument_reader fields{box};
            fields.allow({"min", "max", "voxel", "material"});
            if (fields.failed()) {
                fail_(fields.error());
                return;
            }

            const auto low      = read_position(box["min"]);
            const auto high     = read_position(box["max"]);
            const auto value    = read_voxel(*registry_, box["voxel"]);
            const auto material = read_material(*registry_, box["material"]);
            if (!low || !high || !value || !material) {
                fail_(
                    !low       ? low.error() :
                        !high  ? high.error() :
                        !value ? value.error() :
                                 material.error()
                );
                return;
            }
            if (low->x > high->x || low->y > high->y || low->z > high->z) {
                fail_(std::format("{}: min must not exceed max on any axis", box.path()));
                return;
            }
            if (!vw::content::contains(size_, *low)) {
                fail_(outside(box["min"], *low, size_));
                return;
            }
            if (!vw::content::contains(size_, *high)) {
                fail_(outside(box["max"], *high, size_));
                return;
            }

            const vw::content::voxel_bounds region{.min = *low, .max = *high};
            if (!reserve_(cells_of(region))) {
                return;
            }

            vec3i at;
            for (at.x = low->x; at.x <= high->x; ++at.x) {
                for (at.y = low->y; at.y <= high->y; ++at.y) {
                    for (at.z = low->z; at.z <= high->z; ++at.z) {
                        edits_.push_back(
                            vw::content::voxel_edit{
                                .position = at, .value = voxel{*value, *material}
                            }
                        );
                    }
                }
            }
        }
    }

    auto add_materials(
        const json::cursor& positions,
        const vw::content::voxel_bounds& region,
        material_id material,
        const vw::content::content_read_view& held
    ) -> void {
        const auto mark = [&](vec3i at) -> void {
            const voxel there = held.get_voxel(at);
            if (there.is_empty()) {
                ++skipped_air_;
                return;
            }
            if (there.material == material || !reserve_(1)) {
                return;
            }
            edits_.push_back(
                vw::content::voxel_edit{.position = at, .value = voxel{there.color, material}}
            );
        };

        if (positions.get() != nullptr) {
            const auto entries = positions.elements();
            if (!entries) {
                fail_(json::describe(entries.error()));
                return;
            }
            for (const json::cursor& entry : *entries) {
                const auto position = read_position(entry);
                if (!position) {
                    fail_(position.error());
                    return;
                }
                if (!vw::content::contains(size_, *position)) {
                    fail_(outside(entry, *position, size_));
                    return;
                }
                mark(*position);
            }
            return;
        }

        vec3i at;
        for (at.x = region.min.x; at.x <= region.max.x && !failed(); ++at.x) {
            for (at.y = region.min.y; at.y <= region.max.y; ++at.y) {
                for (at.z = region.min.z; at.z <= region.max.z; ++at.z) {
                    mark(at);
                }
            }
        }
    }

    [[nodiscard]] auto skipped_air() const -> std::size_t {
        return skipped_air_;
    }

    auto add_recolors(
        const json::cursor& recolors, const vw::content::content_read_view& painted
    ) -> void {
        const auto entries = recolors.elements();
        if (!entries) {
            fail_(json::describe(entries.error()));
            return;
        }

        for (const json::cursor& entry : *entries) {
            argument_reader fields{entry};
            fields.allow({"from", "to", "min", "max"});

            const vec3i low = fields.optional_vec3i("min").value_or(vec3i{});
            const vec3i high =
                fields.optional_vec3i("max").value_or(vec3i{size_.x - 1, size_.y - 1, size_.z - 1});
            const auto from = read_voxel(*registry_, entry["from"]);
            const auto to   = read_voxel(*registry_, entry["to"]);
            if (fields.failed() || !from || !to) {
                fail_(fields.failed() ? fields.error() : !from ? from.error() : to.error());
                return;
            }
            if (from->is_empty()) {
                fail_(
                    std::format(
                        "{}: air cannot be repainted; fill it with boxes", entry["from"].path()
                    )
                );
                return;
            }
            for (const vec3i corner : {low, high}) {
                if (!vw::content::contains(size_, corner)) {
                    fail_(outside(entry, corner, size_));
                    return;
                }
            }

            vec3i at;
            for (at.x = low.x; at.x <= high.x; ++at.x) {
                for (at.y = low.y; at.y <= high.y; ++at.y) {
                    for (at.z = low.z; at.z <= high.z; ++at.z) {
                        if (painted.get_color(at) != *from) {
                            continue;
                        }
                        if (!reserve_(1)) {
                            return;
                        }
                        edits_.push_back(
                            vw::content::voxel_edit{
                                .position = at, .value = voxel{*to, painted.get_material(at)}
                            }
                        );
                    }
                }
            }
        }
    }

    auto add_points(
        const json::cursor& points
    ) -> void {
        const auto groups = points.elements();
        if (!groups) {
            fail_(json::describe(groups.error()));
            return;
        }

        for (const json::cursor& group : *groups) {
            argument_reader fields{group};
            fields.allow({"voxel", "material", "at"});
            if (fields.failed()) {
                fail_(fields.error());
                return;
            }

            const auto value     = read_voxel(*registry_, group["voxel"]);
            const auto material  = read_material(*registry_, group["material"]);
            const auto positions = group["at"].elements();
            if (!value || !material || !positions) {
                fail_(
                    !value        ? value.error() :
                        !material ? material.error() :
                                    json::describe(positions.error())
                );
                return;
            }
            if (!reserve_(positions->size())) {
                return;
            }

            for (const json::cursor& entry : *positions) {
                const auto position = read_position(entry);
                if (!position) {
                    fail_(position.error());
                    return;
                }
                if (!vw::content::contains(size_, *position)) {
                    fail_(outside(entry, *position, size_));
                    return;
                }
                edits_.push_back(
                    vw::content::voxel_edit{
                        .position = *position, .value = voxel{*value, *material}
                    }
                );
            }
        }
    }

    auto add_layers(
        const json::cursor& layers
    ) -> void {
        argument_reader fields{layers};
        fields.allow({"origin", "legend", "slices", "material_legend", "material_slices", "air"});

        const vec3i origin  = fields.optional_vec3i("origin").value_or(vec3i{});
        const auto air_mode = fields.optional_text("air").value_or(std::string{"erase"});
        const auto legend   = layers["legend"].fields();
        const auto slices   = layers["slices"].elements();
        if (fields.failed() || !legend || !slices) {
            fail_(
                fields.failed() ? fields.error() :
                    !legend     ? json::describe(legend.error()) :
                                  json::describe(slices.error())
            );
            return;
        }
        if (air_mode != "erase" && air_mode != "keep") {
            fail_(
                std::format(
                    "{}: expected 'erase' or 'keep', found '{}'", layers["air"].path(), air_mode
                )
            );
            return;
        }

        std::array<std::optional<color_id>, 256> voxel_of{};
        for (const auto& [symbol, entry] : *legend) {
            if (symbol.size() != 1 || symbol.front() == air_symbol) {
                fail_(
                    std::format(
                        "{}: a legend key is one character other than '.', found '{}'",
                        layers["legend"].path(),
                        symbol
                    )
                );
                return;
            }
            const auto value = read_voxel(*registry_, entry);
            if (!value) {
                fail_(value.error());
                return;
            }
            voxel_of[static_cast<uint8>(symbol.front())] = *value;
        }

        std::array<std::optional<material_id>, 256> material_of{};
        std::vector<std::vector<std::string>> material_rows;
        if (layers["material_slices"].get() != nullptr) {
            if (layers["material_legend"].get() != nullptr) {
                const auto named = layers["material_legend"].fields();
                if (!named) {
                    fail_(json::describe(named.error()));
                    return;
                }
                for (const auto& [symbol, entry] : *named) {
                    if (symbol.size() != 1 || symbol.front() == air_symbol) {
                        fail_(
                            std::format(
                                "{}: a legend key is one character other than '.', found '{}'",
                                layers["material_legend"].path(),
                                symbol
                            )
                        );
                        return;
                    }
                    const auto material = read_material(*registry_, entry);
                    if (!material) {
                        fail_(material.error());
                        return;
                    }
                    material_of[static_cast<uint8>(symbol.front())] = *material;
                }
            }

            const auto drawn = layers["material_slices"].elements();
            if (!drawn) {
                fail_(json::describe(drawn.error()));
                return;
            }
            for (const json::cursor& slice : *drawn) {
                const auto rows = slice.elements();
                if (!rows) {
                    fail_(json::describe(rows.error()));
                    return;
                }
                auto& kept = material_rows.emplace_back();
                for (const json::cursor& row_at : *rows) {
                    const auto row = row_at.string();
                    if (!row) {
                        fail_(json::describe(row.error()));
                        return;
                    }
                    for (const char symbol : *row) {
                        if (symbol != air_symbol && !material_of[static_cast<uint8>(symbol)]) {
                            fail_(
                                std::format(
                                    "{}: the character '{}' is not in material_legend",
                                    row_at.path(),
                                    symbol
                                )
                            );
                            return;
                        }
                    }
                    kept.emplace_back(*row);
                }
            }
        }

        const auto material_at =
            [&](std::size_t slice, std::size_t row, std::size_t column) -> material_id {
            if (slice >= material_rows.size() || row >= material_rows[slice].size() ||
                column >= material_rows[slice][row].size()) {
                return material_ids::inert;
            }
            const char symbol = material_rows[slice][row][column];
            return symbol == air_symbol ?
                material_ids::inert :
                *material_of[static_cast<uint8>(symbol)];
        };

        for (std::size_t slice_index = 0; slice_index < slices->size(); ++slice_index) {
            const auto rows = (*slices)[slice_index].elements();
            if (!rows) {
                fail_(json::describe(rows.error()));
                return;
            }

            for (std::size_t row_index = 0; row_index < rows->size(); ++row_index) {
                const json::cursor& row_at = (*rows)[row_index];
                const auto row             = row_at.string();
                if (!row) {
                    fail_(json::describe(row.error()));
                    return;
                }
                if (!reserve_(row->size())) {
                    return;
                }

                for (std::size_t column = 0; column < row->size(); ++column) {
                    const char symbol = (*row)[column];
                    const vec3i position{
                        origin.x + static_cast<int32>(column),
                        origin.y + static_cast<int32>(slice_index),
                        origin.z + static_cast<int32>(row_index),
                    };

                    std::optional<color_id> value;
                    if (symbol == air_symbol) {
                        if (air_mode == "keep") {
                            continue;
                        }
                        value = color_id{};
                    } else {
                        value = voxel_of[static_cast<uint8>(symbol)];
                    }

                    if (!value) {
                        fail_(
                            std::format(
                                "{}: the character '{}' at column {} is not in the legend",
                                row_at.path(),
                                symbol,
                                column
                            )
                        );
                        return;
                    }
                    if (!vw::content::contains(size_, position)) {
                        fail_(outside(row_at, position, size_));
                        return;
                    }
                    edits_.push_back(
                        vw::content::voxel_edit{
                            .position = position,
                            .value    = voxel{*value, material_at(slice_index, row_index, column)},
                        }
                    );
                }
            }
        }
    }

    [[nodiscard]] auto failed() const -> bool {
        return !error_.empty();
    }

    [[nodiscard]] auto error() const -> const std::string& {
        return error_;
    }

    [[nodiscard]] auto take() -> std::vector<vw::content::voxel_edit> {
        return std::move(edits_);
    }

private:
    auto fail_(
        std::string message
    ) -> void {
        if (error_.empty()) {
            error_ = std::move(message);
        }
    }

    [[nodiscard]] auto reserve_(
        std::size_t more
    ) -> bool {
        if (edits_.size() + more > max_cells_in_write) {
            fail_(
                std::format(
                    "one call may write at most {} cells; split the work into several calls",
                    max_cells_in_write
                )
            );
            return false;
        }
        edits_.reserve(edits_.size() + more);
        return true;
    }

    const voxel_catalog* registry_;
    vec3i size_;
    std::vector<vw::content::voxel_edit> edits_;
    std::string error_;
    std::size_t skipped_air_ = 0;
};

[[nodiscard]] auto axis_of(
    std::string_view text
) -> std::optional<vw::content::voxel_axis> {
    if (text == "x") {
        return vw::content::voxel_axis::x;
    }
    if (text == "y") {
        return vw::content::voxel_axis::y;
    }
    if (text == "z") {
        return vw::content::voxel_axis::z;
    }
    return std::nullopt;
}

[[nodiscard]] auto read_volume(
    const editor_bindings& bindings, const json::value& arguments
) -> tool_outcome {
    argument_reader in{arguments};
    in.allow({"node", "min", "max"});
    const std::string node = in.text("node");
    const auto low         = in.optional_vec3i("min");
    const auto high        = in.optional_vec3i("max");
    if (in.failed()) {
        return tool_failure(in.error());
    }

    const auto held = bindings.volumes->find(node);
    if (!held) {
        return tool_failure(held.error());
    }

    const auto model = held->read();
    const vec3i size = model.size();

    json::object described = describe_volume(bindings, node);

    const auto occupied = vw::content::occupied_bounds(*held);
    if (!occupied && !low && !high) {
        described.set("layers", json::value{});
        return tool_success(described);
    }

    const vw::content::voxel_bounds whole{.min = {}, .max = {size.x - 1, size.y - 1, size.z - 1}};
    const vw::content::voxel_bounds fallback = occupied.value_or(whole);
    const vw::content::voxel_bounds region{
        .min = low.value_or(fallback.min), .max = high.value_or(fallback.max)
    };

    if (!vw::content::contains(size, region.min) || !vw::content::contains(size, region.max) ||
        region.min.x > region.max.x || region.min.y > region.max.y || region.min.z > region.max.z) {
        return tool_failure(
            std::format(
                "the region [{}, {}, {}]..[{}, {}, {}] does not fit the volume, which spans [0, 0, "
                "0] "
                "to [{}, {}, {}]",
                region.min.x,
                region.min.y,
                region.min.z,
                region.max.x,
                region.max.y,
                region.max.z,
                size.x - 1,
                size.y - 1,
                size.z - 1
            )
        );
    }

    if (cells_of(region) > max_cells_in_layers) {
        described.set(
            "truncated",
            std::format(
                "the region holds {} cells, more than {} in one answer; ask for a part of it with "
                "min and max",
                cells_of(region),
                max_cells_in_layers
            )
        );
        return tool_success(described);
    }

    described.set("layers", describe_layers(bindings.engine->get_catalog(), model, region));
    return tool_success(described);
}

[[nodiscard]] auto write_volume(
    const editor_bindings& bindings, const json::value& arguments
) -> tool_outcome {
    argument_reader in{arguments};
    in.allow({"node", "recolor", "symmetry", "boxes", "points", "layers"});
    const std::string node    = in.text("node");
    const auto symmetry_named = in.optional_text("symmetry");
    if (in.failed()) {
        return tool_failure(in.error());
    }
    if (!in.has("recolor") && !in.has("boxes") && !in.has("points") && !in.has("layers")) {
        return tool_failure("give at least one of recolor, boxes, points and layers");
    }

    std::optional<vw::content::voxel_axis> symmetry;
    if (symmetry_named) {
        symmetry = axis_of(*symmetry_named);
        if (!symmetry) {
            return tool_failure(
                std::format("arguments.symmetry: expected x, y or z, found '{}'", *symmetry_named)
            );
        }
    }

    const auto held = bindings.volumes->find(node);
    if (!held) {
        return tool_failure(held.error());
    }

    edit_collector collected{bindings.engine->get_catalog(), held->read().size()};
    if (in.has("recolor")) {
        collected.add_recolors(in.at("recolor"), held->read());
    }
    if (in.has("boxes") && !collected.failed()) {
        collected.add_boxes(in.at("boxes"));
    }
    if (in.has("points") && !collected.failed()) {
        collected.add_points(in.at("points"));
    }
    if (in.has("layers") && !collected.failed()) {
        collected.add_layers(in.at("layers"));
    }
    if (collected.failed()) {
        return tool_failure(collected.error());
    }

    auto edits = collected.take();
    if (edits.empty() && in.has("recolor")) {
        json::object described = describe_volume(bindings, node);
        described.set("cells_written", 0);
        described.set("note", "nothing matched: no voxel of the kinds named in 'recolor' is there");
        return tool_success(described);
    }

    const std::size_t cells = edits.size() * (symmetry ? 2 : 1);
    const auto written      = bindings.volumes->write(node, std::move(edits), symmetry);
    if (!written) {
        return tool_failure(written.error());
    }

    json::object described = describe_volume(bindings, node);
    described.set("cells_written", cells);
    return tool_success(described);
}

[[nodiscard]] auto set_volume_material(
    const editor_bindings& bindings, const json::value& arguments
) -> tool_outcome {
    argument_reader in{arguments};
    in.allow({"node", "material", "min", "max", "at"});
    const std::string node = in.text("node");
    const std::string name = in.text("material");
    const auto low         = in.optional_vec3i("min");
    const auto high        = in.optional_vec3i("max");
    if (in.failed()) {
        return tool_failure(in.error());
    }
    if (in.has("at") && (low || high)) {
        return tool_failure("give either 'at' or a region with min and max, not both");
    }

    const auto material =
        material_named(bindings.engine->get_catalog(), "arguments.material", name);
    if (!material) {
        return tool_failure(material.error());
    }

    const auto held = bindings.volumes->find(node);
    if (!held) {
        return tool_failure(held.error());
    }

    const vec3i size = held->read().size();
    const vw::content::voxel_bounds region{
        .min = low.value_or(vec3i{}),
        .max = high.value_or(vec3i{size.x - 1, size.y - 1, size.z - 1})
    };
    if (!vw::content::contains(size, region.min) || !vw::content::contains(size, region.max) ||
        region.min.x > region.max.x || region.min.y > region.max.y || region.min.z > region.max.z) {
        return tool_failure(
            std::format(
                "the region [{}, {}, {}]..[{}, {}, {}] does not fit the volume, which spans [0, 0, "
                "0] "
                "to [{}, {}, {}]",
                region.min.x,
                region.min.y,
                region.min.z,
                region.max.x,
                region.max.y,
                region.max.z,
                size.x - 1,
                size.y - 1,
                size.z - 1
            )
        );
    }

    edit_collector collected{bindings.engine->get_catalog(), size};
    collected.add_materials(in.at("at"), region, *material, held->read());
    if (collected.failed()) {
        return tool_failure(collected.error());
    }

    auto edits              = collected.take();
    const std::size_t cells = edits.size();
    if (cells > 0) {
        const auto written = bindings.volumes->write(node, std::move(edits));
        if (!written) {
            return tool_failure(written.error());
        }
    }

    json::object described = describe_volume(bindings, node);
    described.set("cells_written", cells);
    if (collected.skipped_air() > 0) {
        described.set("cells_of_air_skipped", collected.skipped_air());
    }
    if (cells == 0) {
        described.set("note", "nothing changed: no occupied cell there holds another material");
    }
    return tool_success(described);
}

[[nodiscard]] auto reshape_volume(
    const editor_bindings& bindings, const json::value& arguments
) -> tool_outcome {
    argument_reader in{arguments};
    in.allow({"node", "resize", "trim", "rotate", "mirror"});
    const std::string node = in.text("node");
    const bool trims       = in.flag_or("trim", false);
    if (in.failed()) {
        return tool_failure(in.error());
    }

    const int32 actions = static_cast<int32>(in.has("resize")) + static_cast<int32>(trims) +
        static_cast<int32>(in.has("rotate")) + static_cast<int32>(in.has("mirror"));
    if (actions != 1) {
        return tool_failure("give exactly one of resize, trim, rotate and mirror");
    }

    const auto held = bindings.volumes->find(node);
    if (!held) {
        return tool_failure(held.error());
    }

    volume_service::outcome done;
    json::value shift;

    if (in.has("resize")) {
        argument_reader resize{in.at("resize")};
        resize.allow({"min", "max"});
        const vec3i at_min = resize.optional_vec3i("min").value_or(vec3i{});
        const vec3i at_max = resize.optional_vec3i("max").value_or(vec3i{});
        if (resize.failed()) {
            return tool_failure(resize.error());
        }

        done  = bindings.volumes->resize(node, at_min, at_max);
        shift = json_of(at_min);
    } else if (trims) {
        const auto occupied = vw::content::occupied_bounds(*held);
        done                = bindings.volumes->trim(node);
        if (occupied) {
            shift = json_of(vec3i{-occupied->min.x, -occupied->min.y, -occupied->min.z});
        }
    } else if (in.has("rotate")) {
        argument_reader rotate{in.at("rotate")};
        rotate.allow({"axis", "quarter_turns"});
        const auto axis  = axis_of(rotate.text("axis"));
        const auto turns = rotate.at("quarter_turns").integer();
        if (rotate.failed() || !axis || !turns) {
            return tool_failure(
                rotate.failed() ? rotate.error() :
                    !axis       ? std::format("{}: expected x, y or z", rotate.at("axis").path()) :
                                  json::describe(turns.error())
            );
        }

        done = bindings.volumes->reorient(
            node, vw::content::rotated_orientation(*axis, static_cast<int32>(*turns % 4))
        );
    } else {
        const auto axis = axis_of(in.text("mirror"));
        if (in.failed() || !axis) {
            return tool_failure(
                in.failed() ? in.error() : std::string{"arguments.mirror: expected x, y or z"}
            );
        }

        done = bindings.volumes->reorient(node, vw::content::mirrored_orientation(*axis));
    }

    if (!done) {
        return tool_failure(done.error());
    }

    json::object described = describe_volume(bindings, node);
    if (shift.is_null()) {
        described.set("note", "the voxels were rearranged; read the volume again before writing");
    } else {
        described.set("shift", std::move(shift));
    }
    return tool_success(described);
}

}  // namespace

auto append_volume_tools(
    std::vector<tool>& tools, const editor_bindings& bindings
) -> void {
    tools.push_back(
        tool{
            .name = "volume_get",
            .description =
                "Read the voxel volume of a node: its size, pivot, the box of occupied voxels and "
                "the voxels themselves as text layers. x and z lie in the layer, y is up. In "
                "layers.slices[k] row j character i is the voxel at x = origin.x + i, y = origin.y "
                "+ k, z = origin.z + j; '.' is air and layers.legend names the other characters. "
                "Without min and max the layers cover the occupied voxels. When a voxel there is "
                "of a material other than inert, layers.material_slices draws the materials of the "
                "same cells and layers.material_legend names its characters.",
            .input_schema = get_schema,
            .run          = [bindings](const json::value& arguments) -> tool_outcome {
                return read_volume(bindings, arguments);
            },
        }
    );

    tools.push_back(
        tool{
            .name = "volume_write",
            .description =
                "Set voxels of a node's volume as one undo step: recolor first, then boxes, then "
                "points, then layers, each overriding what came before. 'symmetry' draws the "
                "mirror "
                "image along with what is given. A voxel written here is inert unless a material "
                "is named for it; recolor keeps the material of what it repaints. Every position "
                "must lie inside the "
                "volume; grow it with volume_reshape first if it does not. Changes this node only "
                "and opens its volume in the editor.",
            .input_schema = write_schema,
            .run = when_idle(bindings, [bindings](const json::value& arguments) -> tool_outcome {
                return write_volume(bindings, arguments);
            }),
        }
    );

    tools.push_back(
        tool{
            .name = "volume_set_material",
            .description =
                "Set the material of occupied cells of a node's volume as one undo step, leaving "
                "their colour as it is: the whole volume, a region given by min and max, or the "
                "positions in 'at'. Air is skipped. material_list names the materials; volume_get "
                "shows them as layers.material_slices.",
            .input_schema = set_material_schema,
            .run = when_idle(bindings, [bindings](const json::value& arguments) -> tool_outcome {
                return set_volume_material(bindings, arguments);
            }),
        }
    );

    tools.push_back(
        tool{
            .name = "volume_reshape",
            .description =
                "Change the shape of a node's volume: resize it, trim it to its voxels, rotate it "
                "in quarter turns or mirror it. Exactly one action per call. The pivot follows the "
                "voxels, so the model stays where it was on the node. 'shift' in the answer is how "
                "far every voxel coordinate moved.",
            .input_schema = reshape_schema,
            .run = when_idle(bindings, [bindings](const json::value& arguments) -> tool_outcome {
                return reshape_volume(bindings, arguments);
            }),
        }
    );

    tools.push_back(
        tool{
            .name = "volume_set_pivot",
            .description =
                "Move the pivot of a node's volume: the point of the volume that sits at the "
                "origin "
                "of the node and that the node rotates about. Moving it changes this node only.",
            .input_schema = pivot_schema,
            .run = when_idle(bindings, [bindings](const json::value& arguments) -> tool_outcome {
                argument_reader in{arguments};
                in.allow({"node", "pivot"});
                const std::string node = in.text("node");
                const auto pivot       = in.optional_vec3f("pivot");
                if (in.failed() || !pivot) {
                    return tool_failure(
                        in.failed() ? in.error() :
                                      std::string{"arguments.pivot: missing, expected [x, y, z]"}
                    );
                }

                const auto moved = bindings.volumes->set_pivot(node, *pivot);
                if (!moved) {
                    return tool_failure(moved.error());
                }
                return tool_success(describe_volume(bindings, node));
            }),
        }
    );

    tools.push_back(
        tool{
            .name = "volume_rename",
            .description =
                "Rename the file of a node's volume inside the folder of the prefab. Writes the "
                "volume and the prefab at once and clears the undo history.",
            .input_schema = rename_schema,
            .run = when_idle(bindings, [bindings](const json::value& arguments) -> tool_outcome {
                argument_reader in{arguments};
                in.allow({"node", "name", "overwrite"});
                const std::string node = in.text("node");
                const std::string name = in.text("name");
                const bool overwrite   = in.flag_or("overwrite", false);
                if (in.failed()) {
                    return tool_failure(in.error());
                }

                const auto renamed = bindings.volumes->rename(node, name, overwrite);
                if (!renamed) {
                    return tool_failure(renamed.error());
                }
                return tool_success(describe_volume(bindings, node));
            }),
        }
    );
}

}  // namespace vw::sculptor::mcp
