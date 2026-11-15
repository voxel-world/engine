module vw.world;

import std;

import vw.core;
import vw.world.content;
import :ecs;

namespace vw::ecs {

namespace detail {
constexpr log::log_category component_codec_lc{"component_codec"};
}  // namespace detail

namespace {

auto write_vec3f(
    const vec3f& value
) -> std::string {
    return std::format("{} {} {}", value.x, value.y, value.z);
}

auto read_vec3f(
    std::string_view text, vec3f fallback
) -> vec3f {
    std::array<float32, 3> values{};
    return ::vw::content::parse_floats(text, values) ?
        vec3f{values[0], values[1], values[2]} :
        fallback;
}

auto register_transform(
    component_registry& codecs
) -> void {
    component_codec codec;
    codec.tag   = "transform";
    codec.phase = apply_phase::transform;

    codec.read = [](const component_read& in) {
        std::array<float32, 9> values{};
        if (!::vw::content::parse_floats(in.tags.front()->value, values)) {
            log::warn(
                detail::component_codec_lc, "node '{}' has a malformed transform", in.node_name
            );
            return;
        }

        in.target.edit<ecs::transform_component>(in.ent).set_position(
            vec3f{values[0], values[1], values[2]}
        );
        in.target.edit<ecs::transform_component>(in.ent).set_rotation_euler(
            vec3f{values[3], values[4], values[5]}
        );
        in.target.edit<ecs::transform_component>(in.ent).set_scale(
            vec3f{values[6], values[7], values[8]}
        );
    };

    codec.write = [](const component_write& out) {
        const auto& transform_comp = out.source.get<transform_component>(out.ent);

        const auto position = transform_comp.get_position();
        const auto rotation = transform_comp.get_rotation_euler();
        const auto scale    = transform_comp.get_scale();

        out.out.add(
            "transform",
            std::format(
                "{} {} {}\t{} {} {}\t{} {} {}",
                position.x,
                position.y,
                position.z,
                rotation.x,
                rotation.y,
                rotation.z,
                scale.x,
                scale.y,
                scale.z
            )
        );
    };

    codecs.register_for<transform_component>(std::move(codec));
}

auto register_model(
    component_registry& codecs
) -> void {
    component_codec codec;
    codec.tag = "model";

    codec.read = [](const component_read& in) {
        const auto ref = ::vw::content::asset_ref{in.tags.front()->value};

        auto loaded = in.models == model_instance_mode::static_instance ?
            in.library.load_static_resource(ref) :
            in.library.load_resource(ref);
        if (!loaded.has_value()) {
            log::warn(
                detail::component_codec_lc,
                "node '{}' refers to a missing model '{}'",
                in.node_name,
                ref.str()
            );
            return;
        }

        const bool editable = in.models == model_instance_mode::editable_instance ||
            (in.models == model_instance_mode::library_default &&
             in.library.mode() == ::vw::content::model_library_mode::editor_document);
        const auto bound = editable ?
            in.target.system<model_system>().assign_copy(in.ent, *loaded, ref) :
            in.target.system<model_system>().bind(in.ent, *loaded, ref);
        if (!bound) {
            log::warn(
                detail::component_codec_lc,
                "node '{}' cannot bind model '{}'",
                in.node_name,
                ref.str()
            );
        }
    };

    codec.write = [](const component_write& out) {
        const auto& source = out.source.get<model_component>(out.ent).source;
        if (!source.empty()) {
            out.out.add("model", source.str());
        }
    };

    codecs.register_for<model_component>(std::move(codec));
}

auto register_anim_target(
    component_registry& codecs
) -> void {
    component_codec codec;
    codec.tag = "anim_target";

    codec.read = [](const component_read& in) {
        in.target.modify(in.ent).with<animation_target_component>();

        auto& target_mod = in.target.edit<ecs::animation_target_component>(in.ent);
        target_mod.name  = in.tags.front()->value;

        if (in.target.has<transform_component>(in.ent)) {
            target_mod.rest = in.target.get<transform_component>(in.ent);
        }
    };

    codec.write = [](const component_write& out) {
        out.out.add("anim_target", out.source.get<animation_target_component>(out.ent).name);
    };

    codecs.register_for<animation_target_component>(std::move(codec));
}

auto register_variant(
    component_registry& codecs
) -> void {
    component_codec codec;
    codec.tag = "variant";

    codec.read = [](const component_read& in) {
        in.target.modify(in.ent).with<variant_slot_component>();

        const auto* tag = in.tags.front();
        auto& slot      = in.target.edit<variant_slot_component>(in.ent);
        slot.name       = std::string{tag->value};

        std::vector<::vw::content::asset_ref> candidates;
        std::vector<std::string> targets;
        std::vector<std::string> sockets;
        std::size_t selected = 0;

        for (const auto& [key, value] : tag->props) {
            if (key == "candidate") {
                candidates.emplace_back(value);
            } else if (key == "selected") {
                std::from_chars(value.data(), value.data() + value.size(), selected);
            } else if (key == "target") {
                targets.push_back(value);
            } else if (key == "socket") {
                sockets.push_back(value);
            }
        }

        replace_candidates(slot, std::move(candidates));
        slot.required_targets = std::move(targets);
        slot.required_sockets = std::move(sockets);
        slot.selected         = selected;
    };

    codec.write = [](const component_write& out) {
        const auto& slot = out.source.get<variant_slot_component>(out.ent);

        auto& tag = out.out.add("variant", slot.name);
        for (const auto& ref : slot.candidates) {
            tag.set_prop("candidate", ref.str());
        }

        tag.set_prop("selected", std::format("{}", slot.selected));

        for (const auto& target : slot.required_targets) {
            tag.set_prop("target", target);
        }

        for (const auto& socket : slot.required_sockets) {
            tag.set_prop("socket", socket);
        }
    };

    codecs.register_for<variant_slot_component>(std::move(codec));
}

auto split_words(
    std::string_view text
) -> std::vector<std::string> {
    std::vector<std::string> words;

    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto start = text.find_first_not_of(' ', pos);
        if (start == std::string_view::npos) {
            break;
        }

        const auto end = text.find(' ', start);
        words.emplace_back(
            text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start)
        );
        pos = end == std::string_view::npos ? text.size() : end;
    }

    return words;
}

auto size_to_text(
    structure_size size
) -> std::string_view {
    switch (size) {
        case structure_size::small:
            return "S";
        case structure_size::medium:
            return "M";
        case structure_size::large:
            return "L";
        case structure_size::extra_large:
            return "XL";
        case structure_size::unspecified:
            break;
    }

    return {};
}

auto size_from_text(
    std::string_view text
) -> structure_size {
    if (text == "S") {
        return structure_size::small;
    }
    if (text == "M") {
        return structure_size::medium;
    }
    if (text == "L") {
        return structure_size::large;
    }
    if (text == "XL") {
        return structure_size::extra_large;
    }

    return structure_size::unspecified;
}

auto register_structure(
    component_registry& codecs
) -> void {
    component_codec codec;
    codec.tag = "structure";

    codec.read = [](const component_read& in) {
        in.target.modify(in.ent).with<structure_component>();

        const auto* tag = in.tags.front();
        auto structure  = in.target.system<structure_system>().modify(in.ent);

        structure.set_type(tag->prop("type"));
        structure.set_races(split_words(tag->prop("race")));
        structure.set_size(size_from_text(tag->prop("size")));

        const auto tier = tag->prop("tier");
        uint32 value    = 0;
        if (std::from_chars(tier.data(), tier.data() + tier.size(), value).ec == std::errc{}) {
            structure.set_tier(static_cast<uint8>(value));
        }
    };

    codec.write = [](const component_write& out) {
        const auto& structure = out.source.get<structure_component>(out.ent);

        auto& tag = out.out.add("structure");

        if (!structure.get_type().empty()) {
            tag.set_prop("type", structure.get_type());
        }

        if (!structure.get_races().empty()) {
            std::string races;
            for (const auto& race : structure.get_races()) {
                if (!races.empty()) {
                    races += ' ';
                }
                races += race;
            }
            tag.set_prop("race", std::move(races));
        }

        if (structure.get_tier() != 0) {
            tag.set_prop("tier", std::format("{}", structure.get_tier()));
        }

        const auto size = size_to_text(structure.get_size());
        if (!size.empty()) {
            tag.set_prop("size", std::string{size});
        }
    };

    codecs.register_for<structure_component>(std::move(codec));
}

auto register_furniture(
    component_registry& codecs
) -> void {
    component_codec codec;
    codec.tag = "furniture";

    codec.read = [](const component_read& in) {
        in.target.modify(in.ent).with<furniture_point_component>();
        in.target.system<structure_system>().set_furniture_category(in.ent, in.tags.front()->value);
    };

    codec.write = [](const component_write& out) {
        out.out.add("furniture", out.source.get<furniture_point_component>(out.ent).get_category());
    };

    codecs.register_for<furniture_point_component>(std::move(codec));
}

auto register_connection(
    component_registry& codecs
) -> void {
    component_codec codec;
    codec.tag = "connection";

    codec.read = [](const component_read& in) {
        in.target.modify(in.ent).with<connection_point_component>();
        in.target.system<structure_system>().set_connection_profile(in.ent, in.tags.front()->value);
    };

    codec.write = [](const component_write& out) {
        out.out.add(
            "connection", out.source.get<connection_point_component>(out.ent).get_profile()
        );
    };

    codecs.register_for<connection_point_component>(std::move(codec));
}

auto register_socket(
    component_registry& codecs
) -> void {
    component_codec codec;
    codec.tag = "socket";

    codec.read = [](const component_read& in) {
        in.target.modify(in.ent).with<socket_component>();

        auto& socket_sys = in.target.system<socket_system>();
        for (const auto* tag : in.tags) {
            socket_sys.add_socket(
                in.ent,
                tag->value,
                read_vec3f(tag->prop("pos"), vec3f{}),
                math::euler_to_quat(read_vec3f(tag->prop("rot"), vec3f{})),
                read_vec3f(tag->prop("scale"), vec3f{1.0F, 1.0F, 1.0F})
            );
        }
    };

    codec.write = [](const component_write& out) {
        for (const auto& sp : out.source.get<socket_component>(out.ent).sockets) {
            const auto rotation = math::quat_to_euler(sp.rotation);

            out.out.add("socket", sp.name)
                .set_prop("pos", write_vec3f(sp.position))
                .set_prop("rot", write_vec3f(rotation))
                .set_prop("scale", write_vec3f(sp.scale));
        }
    };

    codecs.register_for<socket_component>(std::move(codec));
}

constexpr std::array<std::pair<std::string_view, std::string_view>, 3> former_collider_flags{{
    {"solid", "solid"},
    {"takes_hits", "hurtbox"},
    {"deals_hits", "hitbox"},
}};

auto read_collider_layers(
    const ::vw::content::vox_tag& tag, layer_table& table
) -> layer_mask {
    layer_mask mask = 0;
    for (const auto word : std::views::split(tag.prop("layers"), ' ')) {
        mask |= table.ensure(std::string_view{word.begin(), word.end()});
    }
    for (const auto word : std::views::split(tag.prop("flags"), ' ')) {
        const std::string_view name{word.begin(), word.end()};
        const auto former = std::ranges::find(
            former_collider_flags, name, &std::pair<std::string_view, std::string_view>::first
        );
        if (former != former_collider_flags.end()) {
            mask |= table.ensure(former->second);
        }
    }
    return mask;
}

auto register_collider(
    component_registry& codecs
) -> void {
    component_codec codec;
    codec.tag        = "collider";
    codec.former_tag = "hitbox";

    codec.read = [](const component_read& in) {
        in.target.modify(in.ent).with<collider_component>();
        auto& table = in.target.resource<layer_table>();
        for (const auto* tag : in.tags) {
            in.target.edit<ecs::collider_component>(in.ent).add_box({
                .name     = tag->value,
                .position = read_vec3f(tag->prop("pos"), vec3f{}),
                .rotation = math::euler_to_quat(read_vec3f(tag->prop("rot"), vec3f{})),
                .size     = read_vec3f(tag->prop("size"), vec3f{1.0F, 1.0F, 1.0F}),
                .layers   = read_collider_layers(*tag, table),
            });
        }
    };

    codec.write = [](const component_write& out) {
        const auto& table = out.source.resource<layer_table>();
        for (const auto& box : out.source.get<collider_component>(out.ent).boxes) {
            out.out.add("collider", box.name)
                .set_prop("pos", write_vec3f(box.position))
                .set_prop("rot", write_vec3f(math::quat_to_euler(box.rotation)))
                .set_prop("size", write_vec3f(box.size))
                .set_prop("layers", table.words_of(box.layers));
        }
    };

    codecs.register_for<collider_component>(std::move(codec));
}

}  // namespace

component_registry::component_registry() {
    register_transform(*this);
    register_model(*this);
    register_anim_target(*this);
    register_socket(*this);
    register_collider(*this);
    register_variant(*this);
    register_structure(*this);
    register_furniture(*this);
    register_connection(*this);
}

auto component_registry::find(
    std::string_view tag
) const -> const component_codec* {
    const auto it = std::ranges::find(codecs_, tag, &component_codec::tag);
    return it != codecs_.end() ? &(*it) : nullptr;
}

auto has_component(
    world& target, entity ent, uint32 component
) -> bool {
    const auto* pool = target.registry().try_pool(component);
    return pool != nullptr && pool->has(ent);
}

auto default_components() -> component_registry& {
    static component_registry registry;
    return registry;
}

auto apply_node_phase(
    world& target,
    entity ent,
    const ::vw::content::vox_entity_data& data,
    ::vw::content::model_library& library,
    const component_registry& codecs,
    apply_phase phase,
    std::span<const std::string> skip_tags,
    model_instance_mode models
) -> void {
    std::vector<const ::vw::content::vox_tag*> tags;

    for (const auto& codec : codecs.all()) {
        if (codec.phase != phase) {
            continue;
        }

        if (std::ranges::find(skip_tags, codec.tag) != skip_tags.end()) {
            continue;
        }

        tags.clear();
        for (const auto& tag : data.tags) {
            if (tag.name == codec.tag ||
                (!codec.former_tag.empty() && tag.name == codec.former_tag)) {
                tags.push_back(&tag);
            }
        }

        if (tags.empty()) {
            continue;
        }

        codec.read(
            component_read{
                .target    = target,
                .ent       = ent,
                .library   = library,
                .node_name = data.name,
                .tags      = tags,
                .models    = models,
            }
        );
    }
}

auto apply_node(
    world& target,
    entity ent,
    const ::vw::content::vox_entity_data& data,
    ::vw::content::model_library& library,
    const component_registry& codecs,
    std::span<const std::string> skip_tags,
    model_instance_mode models
) -> void {
    for (const auto phase : {apply_phase::transform, apply_phase::general}) {
        apply_node_phase(target, ent, data, library, codecs, phase, skip_tags, models);
    }
}

auto extract_node(
    world& source, entity ent, ::vw::content::vox_entity_data& out, const component_registry& codecs
) -> void {
    for (const auto& codec : codecs.all()) {
        if (!has_component(source, ent, codec.component)) {
            continue;
        }

        codec.write(component_write{.source = source, .ent = ent, .out = out});
    }
}

}  // namespace vw::ecs
