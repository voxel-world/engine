export module vw.world:scene.serial;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :components;
import :systems.variant;
import :scene.codecs;

export namespace vw::ecs {

class world;

class vox_serializer final {
public:
    using entity_names_type = std::unordered_map<entity, std::string>;
    using error_type        = ::vw::content::vox_writer::error_type;

    struct options {
        std::optional<entity_names_type> entity_names;
    };

    vox_serializer(
        world& world,
        ::vw::content::vox_writer& writer,
        entity root,
        options opts                     = {},
        const component_registry& codecs = default_components()
    );

    auto serialize(const std::filesystem::path& filepath) -> std::expected<void, error_type>;

    [[nodiscard]] auto extract() const -> ::vw::content::vox_prefab_data;

private:
    auto generate_entity_names_() -> void;
    [[nodiscard]] auto extract_entity_(entity ent) const -> ::vw::content::vox_entity_data;

    world* world_;
    ::vw::content::vox_writer* writer_;
    const component_registry* codecs_;
    entity root_;
    entity_names_type entity_names_;
};

class vox_deserializer final {
public:
    using error_type = ::vw::content::vox_parser::error_type;

    struct options {
        std::vector<std::string> skip_tags;
        model_instance_mode models = model_instance_mode::library_default;
    };

    struct result {
        std::string root_name;
        std::unordered_map<std::string, entity> name_to_entity;
        std::unordered_map<entity, std::string> entity_to_name;
        std::vector<entity> entities;
    };

    vox_deserializer(
        world& world,
        ::vw::content::vox_parser& parser,
        ::vw::content::model_library& library,
        const component_registry& codecs = default_components()
    );

    auto deserialize(const std::filesystem::path& filepath) -> std::expected<result, error_type>;
    auto deserialize(const std::filesystem::path& filepath, const options& opts)
        -> std::expected<result, error_type>;

    [[nodiscard]] auto instantiate(
        const ::vw::content::vox_prefab_data& prefab, const options& opts
    ) -> result;

    auto put_variant(
        entity node,
        std::size_t index,
        model_instance_mode models = model_instance_mode::library_default
    ) -> std::expected<void, variant_error>;

private:
    auto clear_content_(entity node) -> void;
    auto create_entity_(const ::vw::content::vox_entity_data& data, result& res) -> void;
    auto link_parent_(const ::vw::content::vox_entity_data& data, result& res) -> void;
    auto attach_rig_(const ::vw::content::vox_prefab_data& prefab, const result& res) -> void;
    auto attach_machines_(const ::vw::content::vox_prefab_data& prefab, const result& res) -> void;

    world* world_;
    ::vw::content::vox_parser* parser_;
    ::vw::content::model_library* library_;
    const component_registry* codecs_;
};

}  // namespace vw::ecs
