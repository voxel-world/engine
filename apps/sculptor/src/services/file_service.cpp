module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

namespace {
constexpr log::log_category lc_file{"file_service"};

constexpr std::string_view prefab_extension  = ".vox";
constexpr std::string_view forbidden_in_stem = "/\\:*?\"<>|";

auto make_prefab_ref(
    std::string_view filename
) -> vw::content::asset_ref {
    return vw::content::asset_ref{std::format("{}/{}", vw::content::dirs::prefabs, filename)};
}
}  // namespace

auto prefab_filename(
    std::string_view name
) -> std::optional<std::string> {
    std::string_view stem = name;
    if (stem.ends_with(prefab_extension)) {
        stem.remove_suffix(prefab_extension.size());
    }

    const bool has_edge_space = stem.starts_with(' ') || stem.ends_with(' ');
    if (stem.empty() || stem == "." || stem == ".." || has_edge_space ||
        stem.find_first_of(forbidden_in_stem) != std::string_view::npos) {
        return std::nullopt;
    }

    return std::format("{}{}", stem, prefab_extension);
}

auto ensure_asset_directory(
    const std::filesystem::path& path
) -> std::expected<void, fs::file_error> {
    if (path.empty()) {
        return {};
    }
    const auto parent = path.parent_path();
    if (parent != path) {
        if (const auto created = ensure_asset_directory(parent); !created) {
            return created;
        }
    }
    const auto created = fs::create_directory(path);
    if (!created) {
        return std::unexpected{created.error()};
    }
    return {};
}

auto read_asset_tree(
    const std::filesystem::path& path
) -> std::expected<std::vector<fs::directory_entry>, fs::file_error> {
    std::vector<fs::directory_entry> files;
    std::vector<std::filesystem::path> pending{path};
    while (!pending.empty()) {
        auto directory = std::move(pending.back());
        pending.pop_back();
        auto entries = fs::read_directory(directory);
        if (!entries) {
            return std::unexpected{entries.error()};
        }
        for (auto& entry : *entries) {
            if (entry.type == std::filesystem::file_type::directory) {
                pending.push_back(entry.path);
            }
            files.push_back(std::move(entry));
        }
    }
    return files;
}

auto list_prefabs() -> std::vector<std::string> {
    namespace fs = std::filesystem;

    std::vector<std::string> filenames;

    const auto entries = vw::fs::read_directory(app_state::prefab_dir());
    if (!entries) {
        log::warn(lc_file, "{}", entries.error().describe());
        return {};
    }
    for (const auto& entry : *entries) {
        if (entry.type == fs::file_type::regular && entry.path.extension() == prefab_extension) {
            filenames.emplace_back(entry.path.filename().string());
        }
    }

    std::ranges::sort(filenames);
    return filenames;
}

file_service::file_service(
    engine_type& eng,
    app_state& state,
    vw::content::model_library& library,
    operation_manager& op_manager
)
    : engine_(&eng), state_(&state), library_(&library), op_manager_(&op_manager) {}

auto file_service::create(
    std::string_view name, bool overwrite
) -> std::expected<void, prefab_error> {
    namespace fs = std::filesystem;

    const auto filename = prefab_filename(name);
    if (!filename) {
        return std::unexpected(prefab_error::invalid_name);
    }

    const fs::path filepath = app_state::prefab_dir() / *filename;

    if (!overwrite) {
        const auto exists = vw::fs::exists(filepath);
        if (!exists) {
            log::warn(lc_file, "{}", exists.error().describe());
            return std::unexpected(prefab_error::write_failed);
        }
        if (*exists) {
            return std::unexpected(prefab_error::already_exists);
        }
    }

    const auto written = vw::fs::write_text(
        filepath,
        std::format("# Vox File Version {}\n", vw::content::vox_file_version),
        vw::fs::write_mode::replace
    );
    if (!written) {
        log::warn(lc_file, "{}", written.error().describe());
        return std::unexpected(prefab_error::write_failed);
    }

    reset_document_();

    state_->ui.need_startup_modal = false;
    state_->file.filename         = *filename;
    return {};
}

auto file_service::open(
    std::string_view name
) -> std::expected<void, prefab_error> {
    namespace fs = std::filesystem;

    const auto filename = prefab_filename(name);
    if (!filename) {
        return std::unexpected(prefab_error::invalid_name);
    }

    const fs::path filepath = app_state::prefab_dir() / *filename;

    const auto status = vw::fs::status(filepath);
    if (!status) {
        log::warn(lc_file, "{}", status.error().describe());
        return std::unexpected(prefab_error::read_failed);
    }
    if (status->type() != fs::file_type::regular) {
        return std::unexpected(prefab_error::not_found);
    }

    vw::content::vox_parser_plain parser;
    const auto prefab = parser.parse(filepath);
    if (!prefab.has_value()) {
        return std::unexpected(prefab_error::read_failed);
    }

    reset_document_();

    ecs::vox_deserializer deserializer{engine_->get_world(), parser, *library_};
    auto loaded = deserializer.instantiate(*prefab, {});

    state_->ui.need_startup_modal = false;
    state_->file.filename         = *filename;
    state_->scene.root_name       = loaded.root_name;
    state_->scene.selected_name   = loaded.root_name;
    state_->scene.name_to_entity  = std::move(loaded.name_to_entity);
    state_->scene.entity_to_name  = std::move(loaded.entity_to_name);
    state_->scene.entities        = std::move(loaded.entities);
    return {};
}

auto file_service::save() -> bool {
    if (state_->file.filename.empty()) {
        return false;
    }

    return write_(make_prefab_ref(state_->file.filename));
}

auto file_service::save_as(
    std::string_view filename
) -> bool {
    const auto normalized = prefab_filename(filename);
    if (!normalized || !write_(make_prefab_ref(*normalized), true)) {
        return false;
    }
    op_manager_->clear();
    state_->file.filename = *normalized;
    return true;
}

auto file_service::close() -> void {
    reset_document_();
}

auto file_service::reset_document_() -> void {
    auto& world = engine_->get_world();
    state_->reset(world);
    op_manager_->clear();
    library_->clear_resources();
    world.resource<vw::content::animation_clip_registry>().clear();
}

auto file_service::rename_model(
    std::string_view node, std::string_view stem, bool overwrite
) -> std::expected<void, rename_model_error> {
    const auto found = state_->scene.name_to_entity.find(std::string{node});
    auto& world      = engine_->get_world();
    if (state_->file.filename.empty() || found == state_->scene.name_to_entity.end()) {
        return std::unexpected(rename_model_error::write_failed);
    }
    const auto ent   = found->second;
    const auto* held = world.try_get<ecs::model_component>(ent);
    if (held == nullptr || !held->has_model()) {
        return std::unexpected(rename_model_error::write_failed);
    }
    remember_candidate(*engine_, *state_, ent);
    const auto original = held->source;
    const auto target   = vw::content::renamed_model_ref(
        vw::content::default_model_ref(make_prefab_ref(state_->file.filename), node), stem
    );
    if (!target) {
        return std::unexpected(rename_model_error::invalid_name);
    }
    if (*target == original) {
        return {};
    }
    if (is_model_referenced_(*target)) {
        return std::unexpected(rename_model_error::name_in_use);
    }
    if (!overwrite) {
        const auto exists = fs::exists(library_->path_of(*target));
        if (!exists) {
            log::warn(lc_file, "{}", exists.error().describe());
            return std::unexpected(rename_model_error::write_failed);
        }
        if (*exists) {
            return std::unexpected(rename_model_error::file_exists);
        }
    }
    if (!library_->save_resource(*target, held->resource)) {
        return std::unexpected(rename_model_error::write_failed);
    }
    std::vector<vw::content::asset_ref> candidates;
    if (const auto* slot = world.try_get<ecs::variant_slot_component>(ent)) {
        candidates   = slot->candidates;
        auto& edited = world.registry().get<ecs::variant_slot_component>(ent);
        if (edited.selected < edited.candidates.size() &&
            edited.candidates[edited.selected] == original) {
            edited.candidates[edited.selected] = *target;
        }
    }
    std::vector<std::size_t> cached;
    for (std::size_t index = 0; index < state_->file.candidate_versions.size(); ++index) {
        auto& version = state_->file.candidate_versions[index];
        if (version.node == ent && version.source == original) {
            cached.push_back(index);
            version.source = *target;
        }
    }
    world.edit<ecs::model_component>(ent).source = *target;
    state_->file.dirty_models.insert(ent);
    library_->forget(*target);
    if (!write_(make_prefab_ref(state_->file.filename), false, ent)) {
        world.edit<ecs::model_component>(ent).source = original;
        if (auto* slot = world.registry().try_get<ecs::variant_slot_component>(ent)) {
            slot->candidates = std::move(candidates);
        }
        for (const auto index : cached) {
            state_->file.candidate_versions[index].source = original;
        }
        return std::unexpected(rename_model_error::write_failed);
    }
    op_manager_->clear();
    return {};
}

auto file_service::free_model_ref(
    std::string_view stem, bool overwrite
) const -> std::expected<vw::content::asset_ref, rename_model_error> {
    if (state_->file.filename.empty()) {
        return std::unexpected(rename_model_error::write_failed);
    }

    const auto prefab_ref = make_prefab_ref(state_->file.filename);
    const auto wanted =
        vw::content::renamed_model_ref(vw::content::default_model_ref(prefab_ref, "volume"), stem);
    if (!wanted.has_value()) {
        return std::unexpected(rename_model_error::invalid_name);
    }
    if (is_model_referenced_(*wanted)) {
        return std::unexpected(rename_model_error::name_in_use);
    }

    if (!overwrite) {
        const auto exists = fs::exists(library_->path_of(*wanted));
        if (!exists) {
            log::warn(lc_file, "{}", exists.error().describe());
            return std::unexpected(rename_model_error::write_failed);
        }
        if (*exists) {
            return std::unexpected(rename_model_error::file_exists);
        }
    }
    return *wanted;
}

auto file_service::is_model_referenced_(
    const vw::content::asset_ref& ref
) const -> bool {
    auto& world = engine_->get_world();

    for (const auto ent : state_->scene.name_to_entity | std::views::values) {
        if (world.has<ecs::model_component>(ent) &&
            world.get<ecs::model_component>(ent).source == ref) {
            return true;
        }

        if (world.has<ecs::variant_slot_component>(ent) &&
            std::ranges::contains(world.get<ecs::variant_slot_component>(ent).candidates, ref)) {
            return true;
        }
    }

    return false;
}

auto file_service::collect_dirty_models() -> void {
    auto& world = engine_->get_world();
    world.system<ecs::model_system>().settle_edits();
    for (const auto ent : world.changed<ecs::model_component>()) {
        state_->file.dirty_models.insert(ent);
    }
    for (const auto ent : world.registry().requested<ecs::model_component>()) {
        state_->file.dirty_models.insert(ent);
    }
}

auto file_service::write_(
    const vw::content::asset_ref& prefab_ref, bool copy_all, std::optional<ecs::entity> fixed_ref
) -> bool {
    auto& world = engine_->get_world();
    if (state_->scene.root_name.empty() ||
        !state_->scene.name_to_entity.contains(state_->scene.root_name) || state_->paste.active()) {
        return false;
    }
    collect_dirty_models();
    for (const auto ent : state_->scene.name_to_entity | std::views::values) {
        if (const auto* slot = world.try_get<ecs::variant_slot_component>(ent);
            slot != nullptr && slot->selected_ref().extension() == ".voxm") {
            remember_candidate(*engine_, *state_, ent);
        }
    }
    const auto previous_prefab = make_prefab_ref(state_->file.filename);
    struct reference_state {
        ecs::entity node;
        vw::content::asset_ref source;
        std::vector<vw::content::asset_ref> candidates;
    };
    struct write_item {
        vw::content::asset_ref target;
        vw::content::content_read_view content;
    };
    std::vector<std::pair<std::string, ecs::entity>> nodes;
    for (const auto& [name, ent] : state_->scene.name_to_entity) {
        nodes.emplace_back(name, ent);
    }
    std::ranges::sort(nodes, {}, &std::pair<std::string, ecs::entity>::first);
    std::vector<reference_state> before;
    std::vector<std::pair<vw::content::asset_ref, std::vector<vw::content::asset_ref>>>
        cache_before;
    std::unordered_map<ecs::entity, std::vector<std::size_t>> cached_by_node;
    std::unordered_map<vw::content::asset_ref, uint32> usages;
    std::unordered_set<vw::content::asset_ref> reserved;
    std::unordered_set<vw::content::asset_ref> external;
    for (std::size_t index = 0; index < state_->file.candidate_versions.size(); ++index) {
        const auto& version = state_->file.candidate_versions[index];
        cache_before.emplace_back(version.source, version.aliases);
        cached_by_node[version.node].push_back(index);
    }
    for (const auto& [name, ent] : nodes) {
        reference_state saved{.node = ent};
        std::unordered_set<vw::content::asset_ref> refs;
        if (const auto* model = world.try_get<ecs::model_component>(ent)) {
            saved.source = model->source;
            if (!model->source.empty()) {
                refs.insert(model->source);
            }
        }
        if (const auto* slot = world.try_get<ecs::variant_slot_component>(ent)) {
            saved.candidates = slot->candidates;
            for (const auto& ref : slot->candidates) {
                refs.insert(ref);
            }
        }
        for (const auto index : cached_by_node[ent]) {
            const auto& version = state_->file.candidate_versions[index];
            if (!version.source.empty()) {
                refs.insert(version.source);
            }
        }
        for (const auto& ref : refs) {
            ++usages[ref];
            reserved.insert(ref);
        }
        before.push_back(std::move(saved));
    }
    bool references_known    = true;
    const auto prefab_folder = library_->root() / std::string{vw::content::dirs::prefabs};
    const auto files         = read_asset_tree(prefab_folder);
    if (!files) {
        log::warn(lc_file, "{}", files.error().describe());
        return false;
    }
    for (const auto& entry : *files) {
        if (entry.type == std::filesystem::file_type::regular &&
            entry.path.extension() == prefab_extension &&
            entry.path != library_->path_of(previous_prefab) &&
            entry.path != library_->path_of(prefab_ref)) {
            vw::content::vox_parser_plain parser;
            const auto parsed = parser.parse(entry.path);
            if (!parsed) {
                references_known = false;
            } else {
                for (const auto& entity : parsed->entities) {
                    for (const auto& tag : entity.tags) {
                        if (tag.name == "model") {
                            external.emplace(tag.value);
                        }
                        if (tag.name == "variant") {
                            for (const auto& [key, value] : tag.props) {
                                if (key == "candidate") {
                                    external.emplace(value);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    const auto rollback = [&] {
        for (const auto& saved : before) {
            if (world.has<ecs::model_component>(saved.node)) {
                world.edit<ecs::model_component>(saved.node).source = saved.source;
            }
            if (auto* slot = world.registry().try_get<ecs::variant_slot_component>(saved.node)) {
                slot->candidates = saved.candidates;
            }
        }
        for (std::size_t index = 0; index < cache_before.size(); ++index) {
            state_->file.candidate_versions[index].source  = cache_before[index].first;
            state_->file.candidate_versions[index].aliases = cache_before[index].second;
        }
    };
    const auto free_ref = [&](std::string_view name, const vw::content::asset_ref& old) {
        auto desired = vw::content::default_model_ref(prefab_ref, name);
        if (copy_all) {
            if (const auto moved =
                    vw::content::rehomed_model_ref(old, previous_prefab, prefab_ref)) {
                desired = *moved;
            }
        }
        auto candidate = desired;
        for (uint32 suffix = 2;; ++suffix) {
            const auto exists = fs::exists(library_->path_of(candidate));
            if (!exists) {
                log::warn(lc_file, "{}", exists.error().describe());
                return vw::content::asset_ref{};
            }
            if (!reserved.contains(candidate) && !external.contains(candidate) && !*exists) {
                reserved.insert(candidate);
                return candidate;
            }
            candidate = *vw::content::renamed_model_ref(
                desired, std::format("{}_{}", desired.stem(), suffix)
            );
        }
    };
    std::vector<write_item> writes;
    const auto retarget_cached = [&](std::size_t index, const vw::content::asset_ref& target) {
        auto& version = state_->file.candidate_versions[index];
        if (version.source != target && !std::ranges::contains(version.aliases, version.source)) {
            version.aliases.push_back(version.source);
        }
        version.source = target;
    };
    for (const auto& [name, ent] : nodes) {
        std::unordered_map<vw::content::asset_ref, vw::content::asset_ref> moves;
        auto* model = world.registry().try_get<ecs::model_component>(ent);
        const auto plan_content =
            [&](const vw::content::asset_ref& source,
                vw::content::content_read_view content,
                std::string_view label,
                bool dirty) {
                auto target = source;
                const bool owned =
                    vw::content::rehomed_model_ref(source, prefab_ref, prefab_ref).has_value();
                const bool fixed = fixed_ref == ent && model != nullptr && source == model->source;
                if (!fixed &&
                    (copy_all || source.empty() || !owned || usages[source] > 1 ||
                     external.contains(source) || !references_known)) {
                    target = free_ref(label, source);
                }
                if (target.empty()) {
                    return target;
                }
                if (!source.empty()) {
                    moves.insert_or_assign(source, target);
                }
                if (dirty || target != source || copy_all) {
                    writes.push_back({target, content});
                }
                return target;
            };
        if (model != nullptr && model->has_model()) {
            const auto target = plan_content(
                model->source, model->read(), name, state_->file.dirty_models.contains(ent)
            );
            if (target.empty()) {
                rollback();
                return false;
            }
            world.edit<ecs::model_component>(ent).source = target;
            if (const auto* slot = world.try_get<ecs::variant_slot_component>(ent);
                slot != nullptr && slot->selected_ref().extension() == ".voxm") {
                moves.insert_or_assign(slot->selected_ref(), target);
            }
        }
        for (const auto index : cached_by_node[ent]) {
            auto& version = state_->file.candidate_versions[index];
            if (!version.version.valid()) {
                continue;
            }
            const auto active = moves.find(version.source);
            if (active != moves.end()) {
                retarget_cached(index, active->second);
                continue;
            }
            const auto target = plan_content(
                version.source,
                version.version.view(),
                std::format("{}_{}", name, version.source.stem()),
                true
            );
            if (target.empty()) {
                rollback();
                return false;
            }
        }
        if (auto* slot = world.registry().try_get<ecs::variant_slot_component>(ent)) {
            for (auto& ref : slot->candidates) {
                if (const auto moved = moves.find(ref); moved != moves.end()) {
                    ref = moved->second;
                    continue;
                }
                if (!copy_all || ref.extension() != ".voxm" ||
                    !vw::content::rehomed_model_ref(ref, previous_prefab, prefab_ref)) {
                    continue;
                }
                const auto loaded = library_->load_resource(ref);
                if (!loaded) {
                    rollback();
                    return false;
                }
                const auto target = free_ref(std::format("{}_{}", name, ref.stem()), ref);
                if (target.empty()) {
                    rollback();
                    return false;
                }
                writes.push_back({target, loaded->read()});
                ref = target;
            }
        }
        for (const auto index : cached_by_node[ent]) {
            auto& version = state_->file.candidate_versions[index];
            if (const auto moved = moves.find(version.source); moved != moves.end()) {
                retarget_cached(index, moved->second);
            }
        }
    }
    for (const auto& item : writes) {
        vw::content::voxm_serializer serializer{item.content};
        const auto path      = library_->path_of(item.target);
        const auto directory = ensure_asset_directory(path.parent_path());
        if (!directory) {
            log::warn(lc_file, "{}", directory.error().describe());
            rollback();
            return false;
        }
        if (!serializer.serialize(path)) {
            rollback();
            return false;
        }
        library_->forget(item.target);
    }
    vw::content::vox_writer_plain writer;
    ecs::vox_serializer serializer{
        world,
        writer,
        state_->scene.name_to_entity.at(state_->scene.root_name),
        {.entity_names = state_->scene.entity_to_name}
    };
    if (!serializer.serialize(library_->path_of(prefab_ref))) {
        rollback();
        return false;
    }
    state_->file.dirty_models.clear();
    state_->file.has_unsaved_changes = false;
    return true;
}

}  // namespace vw::sculptor
