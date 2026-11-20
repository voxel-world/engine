#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;

using namespace vw;

namespace {

class asset_file_workspace final {
public:
    asset_file_workspace() {
        static std::atomic<uint64> sequence{};
        const auto clock = std::chrono::steady_clock::now().time_since_epoch().count();
        root_            = std::filesystem::temp_directory_path() /
            std::format("vw-asset-files-{}-{}", clock, sequence.fetch_add(1));
        path_ = root_ / std::filesystem::path{u8"ресурсы-日本語"};
        REQUIRE(std::filesystem::create_directories(path_));
    }

    ~asset_file_workspace() {
        std::error_code ignored;
        std::filesystem::remove_all(root_, ignored);
    }

    [[nodiscard]] auto path() const -> const std::filesystem::path& {
        return path_;
    }

private:
    std::filesystem::path root_;
    std::filesystem::path path_;
};

auto prefab_document() -> vw::content::vox_prefab_data {
    vw::content::vox_prefab_data data{.root_name = "body", .rig = "humanoid"};
    data.entities.push_back({.name = "body"});
    data.entities.back().add("model", "models/body.voxm");
    data.entities.back().add("socket", "hand").set_prop("pos", "1 2 3");
    return data;
}

auto machine_document() -> vw::content::voxf_data {
    vw::content::voxf_data data{.rig = "humanoid", .entry_state = "idle"};
    data.params.push_back({.name = "speed", .value = 0.5F});
    data.states.push_back({.name = "idle", .clip = vw::content::asset_ref{"animations/idle.voxa"}});
    return data;
}

auto entries_in(
    const std::filesystem::path& path
) -> uint32 {
    uint32 count = 0;
    for (const auto& entry : std::filesystem::directory_iterator{path}) {
        static_cast<void>(entry);
        ++count;
    }
    return count;
}

}  // namespace

TEST_CASE(
    "prefab file access round trips unicode paths", "[serial][files]"
) {
    const asset_file_workspace workspace;
    const auto path   = workspace.path() / std::filesystem::path{u8"персонаж.vox"};
    const auto source = prefab_document();
    vw::content::vox_writer_plain writer;
    REQUIRE(writer.write(path, source));
    vw::content::vox_parser_plain parser;
    const auto restored = parser.parse(path);
    REQUIRE(restored);
    CHECK(*restored == source);
    CHECK(entries_in(workspace.path()) == 1);
}

TEST_CASE(
    "model file access preserves palette material and pivot on unicode paths", "[serial][files]"
) {
    const asset_file_workspace workspace;
    const auto path = workspace.path() / std::filesystem::path{u8"тело.voxm"};
    vw::content::model_registry registry;
    const voxel_catalog palette;
    const auto source = registry.create_unnamed(vec3i{3, 2, 1});
    source->set_pivot(vec3f{1.5F, 0.5F, 0.0F});
    source->set_voxel(0, 0, 0, voxel{color_ids::amber[8], material_ids::lamp});
    source->set_voxel(2, 1, 0, voxel{color_ids::green[4], material_ids::leaves});
    REQUIRE(vw::content::voxm_serializer{*source}.serialize(path));
    const auto restored = vw::content::voxm_deserializer{registry, palette}.deserialize(path);
    REQUIRE(restored);
    CHECK((*restored)->size() == source->size());
    CHECK((*restored)->pivot() == source->pivot());
    for (int32 y = 0; y < 2; ++y) {
        for (int32 x = 0; x < 3; ++x) {
            CHECK((*restored)->get_voxel(x, y, 0) == source->get_voxel(x, y, 0));
        }
    }
    CHECK(entries_in(workspace.path()) == 1);
}

TEST_CASE(
    "animation file access preserves tracks events and a unicode name", "[serial][files]"
) {
    const asset_file_workspace workspace;
    const auto path = workspace.path() / std::filesystem::path{u8"взмах.voxa"};
    std::istringstream input{
        "rig humanoid\n"
        "event 0.25 footstep left\n"
        "track body 60\n"
        "  channel position\n"
        "    k 0 0 0 0 linear 0 1\n"
        "    k 1 1 2 3 linear 0 1\n"
    };
    const auto source = vw::content::voxa_deserializer{}.deserialize(input);
    REQUIRE(source);
    std::ostringstream before;
    REQUIRE(vw::content::voxa_serializer{**source}.serialize(before));
    REQUIRE(vw::content::voxa_serializer{**source}.serialize(path));
    const auto restored = vw::content::voxa_deserializer{}.deserialize(path);
    REQUIRE(restored);
    const auto name = path.stem().u8string();
    CHECK(
        (*restored)->get_name() ==
        std::string{reinterpret_cast<const char*>(name.data()), name.size()}
    );
    CHECK((*restored)->get_events() == (*source)->get_events());
    std::ostringstream after;
    REQUIRE(vw::content::voxa_serializer{**restored}.serialize(after));
    CHECK(after.str() == before.str());
    CHECK(entries_in(workspace.path()) == 1);
}

TEST_CASE(
    "state machine file access round trips unicode paths", "[serial][files]"
) {
    const asset_file_workspace workspace;
    const auto path   = workspace.path() / std::filesystem::path{u8"состояния.voxf"};
    const auto source = machine_document();
    REQUIRE(vw::content::voxf_serializer{source}.serialize(path));
    const auto restored = vw::content::voxf_deserializer{}.deserialize(path);
    REQUIRE(restored);
    CHECK(*restored == source);
    CHECK(entries_in(workspace.path()) == 1);
}

TEST_CASE(
    "asset file access reports IO failures in the existing domain", "[serial][files]"
) {
    const asset_file_workspace workspace;
    const auto path = workspace.path() / "absent" / "document";
    vw::content::model_registry registry;
    const voxel_catalog palette;
    const auto volume = registry.create_unnamed(vec3i{1, 1, 1});
    vw::content::animation_clip clip{"idle"};
    vw::content::vox_parser_plain parser;
    vw::content::vox_writer_plain writer;

    const auto vox = parser.parse(path);
    REQUIRE_FALSE(vox);
    CHECK(vox.error() == vw::content::vox_parser::error_type::file_open_failed);
    const auto voxm = vw::content::voxm_deserializer{registry, palette}.deserialize(path);
    REQUIRE_FALSE(voxm);
    CHECK(voxm.error() == vw::content::voxm_deserializer::error_type::file_open_failed);
    const auto voxa = vw::content::voxa_deserializer{}.deserialize(path);
    REQUIRE_FALSE(voxa);
    CHECK(voxa.error() == vw::content::voxa_deserializer::error_type::file_open_failed);
    const auto voxf = vw::content::voxf_deserializer{}.deserialize(path);
    REQUIRE_FALSE(voxf);
    CHECK(voxf.error() == vw::content::voxf_deserializer::error_type::file_open_failed);

    const auto written_vox = writer.write(path, prefab_document());
    REQUIRE_FALSE(written_vox);
    CHECK(written_vox.error() == vw::content::vox_writer::error_type::file_open_failed);
    const auto written_voxm = vw::content::voxm_serializer{*volume}.serialize(path);
    REQUIRE_FALSE(written_voxm);
    CHECK(written_voxm.error() == vw::content::voxm_serializer::error_type::file_open_failed);
    const auto written_voxa = vw::content::voxa_serializer{clip}.serialize(path);
    REQUIRE_FALSE(written_voxa);
    CHECK(written_voxa.error() == vw::content::voxa_serializer::error_type::file_open_failed);
    const auto written_voxf = vw::content::voxf_serializer{machine_document()}.serialize(path);
    REQUIRE_FALSE(written_voxf);
    CHECK(written_voxf.error() == vw::content::voxf_serializer::error_type::file_open_failed);
    CHECK_FALSE(std::filesystem::exists(path.parent_path()));
}

TEST_CASE(
    "asset writers preserve an existing destination when replacement fails", "[serial][files]"
) {
    const asset_file_workspace workspace;
    const auto path = workspace.path() / "document";
    REQUIRE(std::filesystem::create_directory(path));
    const auto original = path / "original";
    REQUIRE(vw::fs::write_text(original, "preserve"));
    vw::content::model_registry registry;
    const auto volume = registry.create_unnamed(vec3i{1, 1, 1});
    vw::content::animation_clip clip{"idle"};
    vw::content::vox_writer_plain writer;

    const auto vox = writer.write(path, prefab_document());
    REQUIRE_FALSE(vox);
    CHECK(vox.error() == vw::content::vox_writer::error_type::write_failed);
    const auto voxm = vw::content::voxm_serializer{*volume}.serialize(path);
    REQUIRE_FALSE(voxm);
    CHECK(voxm.error() == vw::content::voxm_serializer::error_type::write_failed);
    const auto voxa = vw::content::voxa_serializer{clip}.serialize(path);
    REQUIRE_FALSE(voxa);
    CHECK(voxa.error() == vw::content::voxa_serializer::error_type::write_failed);
    const auto voxf = vw::content::voxf_serializer{machine_document()}.serialize(path);
    REQUIRE_FALSE(voxf);
    CHECK(voxf.error() == vw::content::voxf_serializer::error_type::write_failed);

    const auto read = vw::fs::read_text(original);
    REQUIRE(read);
    CHECK(*read == "preserve");
    CHECK(entries_in(workspace.path()) == 1);
    CHECK(entries_in(path) == 1);
}

TEST_CASE(
    "animation stream serialization propagates write errors", "[serial][files]"
) {
    const vw::content::animation_clip clip{"idle"};
    std::ostringstream output;
    output.setstate(std::ios::badbit);
    const auto written = vw::content::voxa_serializer{clip}.serialize(output);
    REQUIRE_FALSE(written);
    CHECK(written.error() == vw::content::voxa_serializer::error_type::write_failed);
}

TEST_CASE(
    "asset readers still accept CRLF documents", "[serial][files]"
) {
    const asset_file_workspace workspace;
    const auto vox_path  = workspace.path() / "prefab.vox";
    const auto voxm_path = workspace.path() / "model.voxm";
    const auto voxa_path = workspace.path() / "clip.voxa";
    const auto voxf_path = workspace.path() / "machine.voxf";
    REQUIRE(
        vw::fs::write_text(vox_path, "root body\r\nentity body\r\n\tmodel models/body.voxm\r\n")
    );
    REQUIRE(vw::fs::write_text(voxm_path, "size 1 1 1\r\npivot 0 0 0\r\n"));
    REQUIRE(vw::fs::write_text(voxa_path, "rig humanoid\r\ntrack body 60\r\n"));
    REQUIRE(vw::fs::write_text(voxf_path, "entry idle\r\nstate idle\r\n"));

    vw::content::vox_parser_plain parser;
    const auto prefab = parser.parse(vox_path);
    REQUIRE(prefab);
    CHECK(prefab->root_name == "body");
    CHECK(prefab->entities.front().value_of("model") == "models/body.voxm");
    vw::content::model_registry registry;
    const voxel_catalog palette;
    const auto model = vw::content::voxm_deserializer{registry, palette}.deserialize(voxm_path);
    REQUIRE(model);
    CHECK((*model)->size() == vec3i{1, 1, 1});
    const auto clip = vw::content::voxa_deserializer{}.deserialize(voxa_path);
    REQUIRE(clip);
    CHECK((*clip)->get_rig() == "humanoid");
    CHECK((*clip)->has_track("body"));
    const auto machine = vw::content::voxf_deserializer{}.deserialize(voxf_path);
    REQUIRE(machine);
    CHECK(machine->entry_state == "idle");
    CHECK(machine->states.front().name == "idle");
}

TEST_CASE(
    "malformed assets on unicode paths return domain parse errors", "[serial][files]"
) {
    const asset_file_workspace workspace;
    const auto name = std::filesystem::path{u8"повреждённый_日本語"};
    auto vox_path   = workspace.path() / name;
    vox_path.replace_extension(".vox");
    auto voxm_path = workspace.path() / name;
    voxm_path.replace_extension(".voxm");
    auto voxa_path = workspace.path() / name;
    voxa_path.replace_extension(".voxa");
    auto voxf_path = workspace.path() / name;
    voxf_path.replace_extension(".voxf");
    REQUIRE(vw::fs::write_text(vox_path, "\t\tpos 1 2 3\n"));
    REQUIRE(vw::fs::write_text(voxm_path, "size invalid\n"));
    REQUIRE(vw::fs::write_text(voxa_path, "event invalid\n"));
    REQUIRE(vw::fs::write_text(voxf_path, "state idle\n\tto\n"));

    vw::content::vox_parser_plain parser;
    const auto prefab = parser.parse(vox_path);
    REQUIRE_FALSE(prefab);
    CHECK(prefab.error() == vw::content::vox_parser::error_type::parse_error);
    vw::content::model_registry registry;
    const voxel_catalog palette;
    const auto model = vw::content::voxm_deserializer{registry, palette}.deserialize(voxm_path);
    REQUIRE_FALSE(model);
    CHECK(model.error() == vw::content::voxm_deserializer::error_type::parse_error);
    const auto clip = vw::content::voxa_deserializer{}.deserialize(voxa_path);
    REQUIRE_FALSE(clip);
    CHECK(clip.error() == vw::content::voxa_deserializer::error_type::parse_error);
    const auto machine = vw::content::voxf_deserializer{}.deserialize(voxf_path);
    REQUIRE_FALSE(machine);
    CHECK(machine.error() == vw::content::voxf_deserializer::error_type::parse_error);
}
