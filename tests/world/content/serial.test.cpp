#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.testing.scratch;

using namespace vw;

namespace {

auto parse_vox(
    std::string_view text
) {
    std::istringstream input{std::string{text}};
    vw::content::vox_parser_plain parser;
    return parser.parse(input);
}

auto parse_voxa(
    std::string_view text
) {
    std::istringstream input{std::string{text}};
    vw::content::voxa_deserializer deserializer;
    return deserializer.deserialize(input);
}

}  // namespace

TEST_CASE(
    "the vox parser reads a prefab out of a stream", "[serial]"
) {
    const auto prefab = parse_vox(
        "# Vox File Version 4.0\n"
        "rig humanoid\n"
        "root root\n"
        "entity root\n"
        "\ttransform 0 0 0\t-0 -0 -0\t1 1 1\n"
        "entity hand_right\n"
        "\tparent root\n"
        "\ttransform 10 2 0\t1.5707963 -0 -0\t1 1 1\n"
        "\tmodel models/m_human/hand_right.voxm\n"
        "\tanim_target hand_right\n"
        "\tsocket hand_right\n"
        "\t\tpos 0 0 0\n"
        "\t\trot -1.570796 -0 -0\n"
        "\t\tscale 0.99 0.99 0.99\n"
    );

    REQUIRE(prefab.has_value());
    REQUIRE(prefab->root_name == "root");
    REQUIRE(prefab->rig == "humanoid");
    REQUIRE(prefab->entities.size() == 2);

    const auto& root = prefab->entities.front();
    REQUIRE(root.value_of("transform") == "0 0 0\t-0 -0 -0\t1 1 1");
    REQUIRE(root.find("model") == nullptr);

    const auto& hand = prefab->entities.back();
    REQUIRE(hand.parent_name == "root");
    REQUIRE(hand.value_of("transform") == "10 2 0\t1.5707963 -0 -0\t1 1 1");
    REQUIRE(hand.value_of("model") == "models/m_human/hand_right.voxm");
    REQUIRE(hand.value_of("anim_target") == "hand_right");

    const auto* socket = hand.find("socket");
    REQUIRE(socket != nullptr);
    REQUIRE(socket->value == "hand_right");
    REQUIRE(socket->prop("pos") == "0 0 0");
    REQUIRE(socket->prop("scale") == "0.99 0.99 0.99");
}

TEST_CASE(
    "an unknown tag is carried through untouched", "[serial]"
) {
    const auto first = parse_vox(
        "root body\n"
        "entity body\n"
        "\tlight point\n"
        "\t\tcolor 255 200 120\n"
        "\t\trange 12\n"
    );

    REQUIRE(first.has_value());

    std::ostringstream written;
    vw::content::vox_writer_plain writer;
    REQUIRE(writer.write(written, *first).has_value());

    const auto second = parse_vox(written.str());
    REQUIRE(second.has_value());
    REQUIRE(*second == *first);

    const auto* light = second->entities.front().find("light");
    REQUIRE(light != nullptr);
    REQUIRE(light->value == "point");
    REQUIRE(light->prop("range") == "12");
}

TEST_CASE(
    "a repeated tag is a list", "[serial]"
) {
    const auto prefab = parse_vox(
        "root body\n"
        "entity body\n"
        "\tsocket hand_right\n"
        "\t\tpos 1 0 0\n"
        "\tsocket hand_left\n"
        "\t\tpos -1 0 0\n"
    );

    REQUIRE(prefab.has_value());

    const auto& tags = prefab->entities.front().tags;
    REQUIRE(tags.size() == 2);
    REQUIRE(tags.front().value == "hand_right");
    REQUIRE(tags.front().prop("pos") == "1 0 0");
    REQUIRE(tags.back().value == "hand_left");
    REQUIRE(tags.back().prop("pos") == "-1 0 0");
}

TEST_CASE(
    "an unknown vox command is skipped, not fatal", "[serial]"
) {
    const auto prefab = parse_vox(
        "root body\n"
        "entity body\n"
        "\tqqq 1 2 3\n"
    );

    REQUIRE(prefab.has_value());
    REQUIRE(prefab->entities.size() == 1);
}

TEST_CASE(
    "a property without a tag is a parse error", "[serial]"
) {
    const auto prefab = parse_vox(
        "root body\n"
        "entity body\n"
        "\t\tcolor 1 2 3\n"
    );

    REQUIRE_FALSE(prefab.has_value());
    REQUIRE(prefab.error() == vw::content::vox_parser::error_type::parse_error);
}

TEST_CASE(
    "a truncated transform is not a parse error", "[serial]"
) {
    const auto prefab = parse_vox(
        "root body\n"
        "entity body\n"
        "\ttransform 1 2\n"
    );

    REQUIRE(prefab.has_value());
    REQUIRE(prefab->entities.front().value_of("transform") == "1 2");

    std::array<float32, 9> values{};
    REQUIRE_FALSE(vw::content::parse_floats("1 2", values));
}

TEST_CASE(
    "an empty vox stream yields an empty prefab", "[serial]"
) {
    const auto prefab = parse_vox("");

    REQUIRE(prefab.has_value());
    REQUIRE(prefab->entities.empty());
}

TEST_CASE(
    "a prefab survives a write and a read", "[serial]"
) {
    constexpr std::string_view source =
        "# Vox File Version 4.0\n"
        "rig humanoid\n"
        "root root\n"
        "entity root\n"
        "\ttransform 0 0 0\t-0 -0 -0\t1 1 1\n"
        "entity hand_right\n"
        "\tparent root\n"
        "\ttransform 10 2 0\t1.5707963 -0 -0\t1 1 1\n"
        "\tmodel models/m_human/hand_right.voxm\n"
        "\tanim_target hand_right\n"
        "\tsocket hand_right\n"
        "\t\tpos 0 0 0\n"
        "\t\trot -1.570796 -0 -0\n"
        "\t\tscale 0.99 0.99 0.99\n";

    const auto first = parse_vox(source);
    REQUIRE(first.has_value());

    std::ostringstream written;
    vw::content::vox_writer_plain writer;
    REQUIRE(writer.write(written, *first).has_value());

    const auto second = parse_vox(written.str());
    REQUIRE(second.has_value());
    REQUIRE(*second == *first);
}

TEST_CASE(
    "a prefab names its state machines in layer order", "[serial]"
) {
    constexpr std::string_view source =
        "# Vox File Version 4.0\n"
        "rig humanoid\n"
        "fsm fsm/humanoid_locomotion.voxf\n"
        "fsm fsm/humanoid_action.voxf\n"
        "root root\n"
        "entity root\n";

    const auto first = parse_vox(source);
    REQUIRE(first.has_value());
    REQUIRE(first->fsm_refs.size() == 2);
    REQUIRE(first->fsm_refs[0] == vw::content::asset_ref{"fsm/humanoid_locomotion.voxf"});
    REQUIRE(first->fsm_refs[1] == vw::content::asset_ref{"fsm/humanoid_action.voxf"});

    std::ostringstream written;
    vw::content::vox_writer_plain writer;
    REQUIRE(writer.write(written, *first).has_value());

    const auto second = parse_vox(written.str());
    REQUIRE(second.has_value());
    REQUIRE(second->fsm_refs == first->fsm_refs);
}

TEST_CASE(
    "a bare node survives a write and a read", "[serial]"
) {
    const auto first = parse_vox(
        "# Vox File Version 4.0\n"
        "root root\n"
        "entity root\n"
    );
    REQUIRE(first.has_value());

    std::ostringstream written;
    vw::content::vox_writer_plain writer;
    REQUIRE(writer.write(written, *first).has_value());

    const auto second = parse_vox(written.str());
    REQUIRE(second.has_value());
    REQUIRE(*second == *first);
}

TEST_CASE(
    "the voxa parser reads a clip out of a stream", "[serial]"
) {
    const auto clip = parse_voxa(
        "# comment\n"
        "track body 60\n"
        "  channel position\n"
        "    k 0 0 0 0 linear 0 1\n"
        "    k 1.5 0 1 0 linear 0 1\n"
    );

    REQUIRE(clip.has_value());
    REQUIRE(*clip != nullptr);
    REQUIRE((*clip)->get_name().empty());
    REQUIRE((*clip)->has_track("body"));
    REQUIRE((*clip)->get_tracks().size() == 1);
}

TEST_CASE(
    "a truncated voxa keyframe is a parse error", "[serial]"
) {
    const auto clip = parse_voxa(
        "track body 60\n"
        "  channel position\n"
        "    k 0 0\n"
    );

    REQUIRE_FALSE(clip.has_value());
    REQUIRE(clip.error() == vw::content::voxa_deserializer::error_type::parse_error);
}

TEST_CASE(
    "the parsers survive rubbish", "[serial]"
) {
    const std::array<std::string_view, 6> rubbish{
        "\0\0\0",
        "clip",
        "track",
        "k k k",
        "v v v",
        "root\n\n\nentity\n",
    };

    for (const auto& text : rubbish) {
        static_cast<void>(parse_vox(text));
        static_cast<void>(parse_voxa(text));
    }

    SUCCEED("neither parser crashed");
}

TEST_CASE(
    "a vox file of an unsupported major version is rejected", "[serial]"
) {
    const auto prefab = parse_vox(
        "# Vox File Version 99.0\n"
        "root body\n"
        "entity body\n"
    );

    REQUIRE_FALSE(prefab.has_value());
    REQUIRE(prefab.error() == vw::content::vox_parser::error_type::unsupported_version);
}

TEST_CASE(
    "a vox 3.1 file is rejected by version", "[serial]"
) {
    const auto prefab = parse_vox(
        "# Vox File Version 3.1\n"
        "root body\n"
        "entity body\n"
    );

    REQUIRE_FALSE(prefab.has_value());
    REQUIRE(prefab.error() == vw::content::vox_parser::error_type::unsupported_version);
}

TEST_CASE(
    "a vox file of the current version parses", "[serial]"
) {
    const auto prefab = parse_vox(
        "# Vox File Version 4.0\n"
        "root body\n"
        "entity body\n"
    );

    REQUIRE(prefab.has_value());
    REQUIRE(prefab->entities.size() == 1);
}

TEST_CASE(
    "a vox file of a newer minor version parses", "[serial]"
) {
    const auto prefab = parse_vox(
        "# Vox File Version 4.7\n"
        "root body\n"
        "entity body\n"
    );

    REQUIRE(prefab.has_value());
}

TEST_CASE(
    "a vox file without a version header parses", "[serial]"
) {
    const auto prefab = parse_vox(
        "# just a comment\n"
        "root body\n"
        "entity body\n"
    );

    REQUIRE(prefab.has_value());
    REQUIRE(prefab->entities.size() == 1);
}

TEST_CASE(
    "a voxa file of an unsupported major version is rejected", "[serial]"
) {
    const auto clip = parse_voxa(
        "# Voxa File Version 99.0\n"
        "rig humanoid\n"
    );

    REQUIRE_FALSE(clip.has_value());
    REQUIRE(clip.error() == vw::content::voxa_deserializer::error_type::unsupported_version);
}

TEST_CASE(
    "a voxa file that still names its clip inside is rejected", "[serial]"
) {
    const auto clip = parse_voxa(
        "# Voxa File Version 1.1\n"
        "clip walk\n"
        "rig humanoid\n"
    );

    REQUIRE_FALSE(clip.has_value());
    REQUIRE(clip.error() == vw::content::voxa_deserializer::error_type::unsupported_version);
}

TEST_CASE(
    "a voxa file of the current version parses", "[serial]"
) {
    const auto clip = parse_voxa(
        "# Voxa File Version 2.0\n"
        "rig humanoid\n"
    );

    REQUIRE(clip.has_value());
    REQUIRE((*clip)->get_rig() == "humanoid");
}

TEST_CASE(
    "a voxa 2.0 file without events still parses", "[serial]"
) {
    const auto clip = parse_voxa(
        "# Voxa File Version 2.0\n"
        "rig humanoid\n"
        "track body 60\n"
        "  channel position\n"
        "    k 0 0 0 0 linear 0 1\n"
    );

    REQUIRE(clip.has_value());
    REQUIRE((*clip)->get_events().empty());
    REQUIRE((*clip)->has_track("body"));
}

TEST_CASE(
    "voxa events are read in time order with an optional payload", "[serial]"
) {
    const auto clip = parse_voxa(
        "# Voxa File Version 2.1\n"
        "rig humanoid\n"
        "event 0.4 footstep left\n"
        "event 0.1 hit.start\n"
        "track body 60\n"
        "  channel position\n"
        "    k 0 0 0 0 linear 0 1\n"
        "event 0.2 hit.end\n"
        "    k 1 0 1 0 linear 0 1\n"
    );

    REQUIRE(clip.has_value());
    const auto& events = (*clip)->get_events();
    REQUIRE(
        events ==
        std::vector<vw::content::animation_event>{
            {0.1F, "hit.start", ""},
            {0.2F, "hit.end", ""},
            {0.4F, "footstep", "left"},
        }
    );
    REQUIRE((*clip)->get_track("body")->get_duration() == 1.0F);
}

TEST_CASE(
    "a voxa event without a name or with a stray word is a parse error", "[serial]"
) {
    const auto nameless = parse_voxa("event 0.1\n");
    REQUIRE_FALSE(nameless.has_value());
    REQUIRE(nameless.error() == vw::content::voxa_deserializer::error_type::parse_error);

    const auto timeless = parse_voxa("event hit.start\n");
    REQUIRE_FALSE(timeless.has_value());

    const auto stray = parse_voxa("event 0.1 footstep left now\n");
    REQUIRE_FALSE(stray.has_value());
    REQUIRE(stray.error() == vw::content::voxa_deserializer::error_type::parse_error);
}

TEST_CASE(
    "voxa events survive a round trip through a file", "[serial]"
) {
    namespace fs = std::filesystem;

    const vw::testing::scratch_directory scratch{"voxa-event"};
    const auto& dir = scratch.path();
    const auto path = dir / "a_swing.voxa";

    vw::content::animation_clip written{"a_swing"};
    written.set_events({
        {0.3F, "hit.end", ""},
        {0.0F, "control.lock", ""},
        {0.25F, "footstep", "right"},
    });
    REQUIRE(vw::content::voxa_serializer{written}.serialize(path).has_value());

    {
        std::ifstream file{path};
        const std::string text{std::istreambuf_iterator<char>{file}, {}};
        REQUIRE(text.starts_with(
            std::format("# Voxa File Version {}\n", vw::content::voxa_file_version)
        ));
    }

    vw::content::voxa_deserializer deserializer;
    const auto clip = deserializer.deserialize(path);

    REQUIRE(clip.has_value());
    REQUIRE((*clip)->get_events() == written.get_events());
    REQUIRE(written.get_events().front().name == "control.lock");
}

TEST_CASE(
    "a clip names events it cannot fire", "[serial]"
) {
    const auto clip = parse_voxa(
        "track body 60\n"
        "  channel position\n"
        "    k 0 0 0 0 linear 0 1\n"
        "    k 0.5 0 1 0 linear 0 1\n"
        "event 0 control.lock\n"
        "event 0.5 control.unlock\n"
    );
    REQUIRE(clip.has_value());
    REQUIRE(vw::content::find_problems(**clip).empty());

    auto broken = **clip;
    broken.add_event({0.75F, "hit.end", ""});
    broken.add_event({-0.1F, "hit.start", ""});
    broken.add_event({0.2F, "", ""});
    broken.add_event({0.3F, "foot step", "left foot"});

    const auto problems = vw::content::find_problems(broken);
    REQUIRE(problems.size() == 5);
    const auto mentions = [&problems](std::string_view text) {
        return std::ranges::any_of(problems, [text](const std::string& problem) {
            return problem.find(text) != std::string::npos;
        });
    };
    REQUIRE(mentions("past the end"));
    REQUIRE(mentions("before the clip starts"));
    REQUIRE(mentions("has no name"));
    REQUIRE(mentions("whitespace in its name"));
    REQUIRE(mentions("whitespace in its payload"));
}

TEST_CASE(
    "the clips shipped with the game have no event problems", "[serial]"
) {
    namespace fs = std::filesystem;

    int32 checked = 0;
    for (const auto& entry : fs::directory_iterator{fs::path{VW_ASSET_DIR} / "animations"}) {
        if (entry.path().extension() != ".voxa") {
            continue;
        }
        vw::content::voxa_deserializer deserializer;
        const auto clip = deserializer.deserialize(entry.path());
        REQUIRE(clip.has_value());
        INFO(entry.path().filename().string());
        REQUIRE(vw::content::find_problems(**clip).empty());
        ++checked;
    }
    REQUIRE(checked > 0);
}

TEST_CASE(
    "a voxa file without a rig parses as one without a rig", "[serial]"
) {
    const auto clip = parse_voxa(
        "# Voxa File Version 2.0\n"
        "track body 60\n"
    );

    REQUIRE(clip.has_value());
    REQUIRE((*clip)->get_rig().empty());
}

TEST_CASE(
    "a clip takes its name from the file it was read from", "[serial]"
) {
    namespace fs = std::filesystem;

    const vw::testing::scratch_directory scratch{"voxa-name"};
    const auto& dir = scratch.path();
    const auto path = dir / "a_wave.voxa";

    vw::content::animation_clip written{"something_else"};
    written.set_rig("humanoid");
    REQUIRE(vw::content::voxa_serializer{written}.serialize(path).has_value());

    {
        std::ifstream file{path};
        const std::string text{std::istreambuf_iterator<char>{file}, {}};
        REQUIRE(text.find("something_else") == std::string::npos);
        REQUIRE(text.find("clip") == std::string::npos);
    }

    vw::content::voxa_deserializer deserializer;
    const auto clip = deserializer.deserialize(path);

    REQUIRE(clip.has_value());
    REQUIRE((*clip)->get_name() == "a_wave");
    REQUIRE((*clip)->get_rig() == "humanoid");
}

namespace {

auto parse_voxm(
    std::string_view text
) {
    static const voxel_catalog catalog;

    std::istringstream input{std::string{text}};
    vw::content::voxm_deserializer deserializer{catalog};
    return deserializer.deserialize(input);
}

auto write_voxm(
    vw::content::model_view model
) -> std::string {
    std::ostringstream output;
    vw::content::voxm_serializer{model}.serialize(output);
    return output.str();
}

}  // namespace

TEST_CASE(
    "voxm refuses an invalid model view before writing a header", "[serial]"
) {
    std::ostringstream stream;
    vw::content::voxm_serializer{vw::content::model_view{}}.serialize(stream);
    CHECK(stream.fail());
    CHECK(stream.str().empty());
}

TEST_CASE(
    "a voxm volume survives a round trip", "[serial]"
) {
    auto source = vw::content::model_draft::create(vec3i{6, 4, 3});
    REQUIRE(source->set_pivot(vec3f{2.5F, 1.5F, 0.5F}));
    REQUIRE(source->set_voxel(vec3i{0, 0, 0}, color_ids::gray[14]));
    REQUIRE(source->set_voxel(vec3i{1, 0, 0}, color_ids::gray[14]));
    REQUIRE(source->set_voxel(vec3i{2, 0, 0}, color_ids::gray[16]));
    REQUIRE(source->set_voxel(vec3i{5, 3, 2}, color_ids::gray[18]));
    REQUIRE(source->set_voxel(vec3i{3, 1, 1}, voxel{color_ids::amber[8], material_ids::lamp}));
    REQUIRE(source->set_voxel(vec3i{4, 1, 1}, voxel{color_ids::amber[8], material_ids::glow}));

    const auto restored = parse_voxm(write_voxm(source->read()));

    REQUIRE(restored.has_value());

    const auto model = restored->read();
    REQUIRE(model.size() == source->read().size());
    REQUIRE(model.pivot() == source->read().pivot());

    for (int32 z = 0; z < model.size().z; ++z) {
        for (int32 y = 0; y < model.size().y; ++y) {
            for (int32 x = 0; x < model.size().x; ++x) {
                REQUIRE(model.voxel_at({x, y, z}) == source->read().voxel_at({x, y, z}));
            }
        }
    }
}

TEST_CASE(
    "a voxm run collapses a row of equal voxels", "[serial]"
) {
    auto source = vw::content::model_draft::create(vec3i{8, 1, 1});
    for (int32 x = 0; x < 8; ++x) {
        REQUIRE(source->set_voxel(vec3i{x, 0, 0}, color_ids::green[4]));
    }

    const auto text = write_voxm(source->read());

    std::istringstream lines{text};
    std::string line;
    int32 runs = 0;
    while (std::getline(lines, line)) {
        if (line.starts_with("r ")) {
            ++runs;
        }
    }

    REQUIRE(runs == 1);
    REQUIRE(text.contains(std::format("r 0 0 0 8 {} 0\n", color_ids::green[4].value)));
}

TEST_CASE(
    "a voxm run ends where the material changes", "[serial]"
) {
    auto source = vw::content::model_draft::create(vec3i{8, 1, 1});
    for (int32 x = 0; x < 8; ++x) {
        REQUIRE(source->set_voxel(
            vec3i{x, 0, 0},
            voxel{color_ids::green[4], x < 5 ? material_ids::inert : material_ids::leaves}
        ));
    }

    const auto text = write_voxm(source->read());

    REQUIRE(text.contains(std::format("r 0 0 0 5 {} 0\n", color_ids::green[4].value)));
    REQUIRE(text.contains(
        std::format("r 5 0 0 3 {} {}\n", color_ids::green[4].value, material_ids::leaves.value)
    ));
    REQUIRE(text.starts_with("# Voxm File Version 5.2\n"));
}

TEST_CASE(
    "a voxm run without a material is a parse error", "[serial]"
) {
    const auto restored = parse_voxm(
        "# Voxm File Version 5.0\n"
        "size 2 2 2\n"
        "r 0 0 0 1 51\n"
    );

    REQUIRE_FALSE(restored.has_value());
    REQUIRE(restored.error() == vw::content::voxm_deserializer::error_type::parse_error);
}

TEST_CASE(
    "a voxm file from before materials is rejected", "[serial]"
) {
    const auto restored = parse_voxm(
        "# Voxm File Version 4.0\n"
        "size 2 2 2\n"
        "r 0 0 0 1 51\n"
    );

    REQUIRE_FALSE(restored.has_value());
    REQUIRE(restored.error() == vw::content::voxm_deserializer::error_type::unsupported_version);
}

TEST_CASE(
    "an empty voxm volume is a valid file", "[serial]"
) {
    auto source         = vw::content::model_draft::create(vec3i{4, 4, 4});
    const auto restored = parse_voxm(write_voxm(source->read()));

    REQUIRE(restored.has_value());
    REQUIRE(restored->read().size() == vec3i{4, 4, 4});
}

TEST_CASE(
    "a voxm file names the catalog versions it was written with", "[serial][catalog]"
) {
    auto source     = vw::content::model_draft::create(vec3i{2, 2, 2});
    const auto text = write_voxm(source->read());

    REQUIRE(text.contains(
        std::format(
            "catalog colors {}.{}\n", color_catalog_version.major, color_catalog_version.minor
        )
    ));
    REQUIRE(text.contains(
        std::format(
            "catalog materials {}.{}\n",
            material_catalog_version.major,
            material_catalog_version.minor
        )
    ));
}

TEST_CASE(
    "a voxm file from a foreign color catalog is rejected", "[serial][catalog]"
) {
    const auto restored = parse_voxm(
        std::format(
            "# Voxm File Version 5.2\n"
            "catalog colors {}.0\n"
            "size 2 2 2\n",
            color_catalog_version.major + 1
        )
    );

    REQUIRE_FALSE(restored.has_value());
    REQUIRE(restored.error() == vw::content::voxm_deserializer::error_type::unsupported_catalog);
}

TEST_CASE(
    "a voxm file from a newer catalog minor is rejected", "[serial][catalog]"
) {
    const auto restored = parse_voxm(
        std::format(
            "# Voxm File Version 5.2\n"
            "catalog materials {}.{}\n"
            "size 2 2 2\n",
            material_catalog_version.major,
            material_catalog_version.minor + 1
        )
    );

    REQUIRE_FALSE(restored.has_value());
    REQUIRE(restored.error() == vw::content::voxm_deserializer::error_type::unsupported_catalog);
}

TEST_CASE(
    "a voxm file without catalog lines reads with the first catalogs", "[serial][catalog]"
) {
    const auto restored = parse_voxm(
        "# Voxm File Version 5.1\n"
        "size 2 2 2\n"
        "r 0 0 0 1 51 0\n"
    );

    REQUIRE(restored.has_value());
}

TEST_CASE(
    "a voxm file of an unsupported major version is rejected", "[serial]"
) {
    const auto restored = parse_voxm(
        "# Voxm File Version 99.0\n"
        "size 2 2 2\n"
    );

    REQUIRE_FALSE(restored.has_value());
    REQUIRE(restored.error() == vw::content::voxm_deserializer::error_type::unsupported_version);
}

TEST_CASE(
    "a voxm file numbered by the six shade palette is rejected", "[serial]"
) {
    const auto restored = parse_voxm(
        "# Voxm File Version 3.0\n"
        "size 2 2 2\n"
        "r 0 0 0 1 41\n"
    );

    REQUIRE_FALSE(restored.has_value());
    REQUIRE(restored.error() == vw::content::voxm_deserializer::error_type::unsupported_version);
}

TEST_CASE(
    "a voxm run outside the volume is a parse error", "[serial]"
) {
    const auto restored = parse_voxm(
        "size 2 2 2\n"
        "r 0 0 0 5 51 0\n"
    );

    REQUIRE_FALSE(restored.has_value());

    const auto inside = parse_voxm(
        "size 2 2 2\n"
        "r 0 0 0 2 51 0\n"
    );

    REQUIRE(inside.has_value());
}

TEST_CASE(
    "a voxm file without a size is a parse error", "[serial]"
) {
    const auto restored = parse_voxm("pivot 0 0 0\n");

    REQUIRE_FALSE(restored.has_value());
}

TEST_CASE(
    "voxm enforces the model size limit before allocating a draft", "[serial][model]"
) {
    REQUIRE(parse_voxm("size 64 1 1\nr 63 0 0 1 51 0\n"));
    for (const auto text : {"size 65 1 1\n", "size 1 65 1\n", "size 1 1 65\nr 0 0 0 1 51 0\n"}) {
        const auto result = parse_voxm(text);
        REQUIRE_FALSE(result);
        CHECK(result.error() == vw::content::voxm_deserializer::error_type::parse_error);
    }
}

TEST_CASE(
    "a voxm voxel outside the catalog still parses", "[serial]"
) {
    const auto restored = parse_voxm(
        "size 2 2 2\n"
        "r 0 0 0 1 200 0\n"
    );

    REQUIRE(restored.has_value());
    REQUIRE(restored->read().voxel_at({0, 0, 0}).color == color_id{200});
}

TEST_CASE(
    "voxm 5.1 round trips units and state runs independently of material runs",
    "[serial][model_document]"
) {
    auto source = vw::content::model_draft::create({9, 3, 2}, 16).value();
    {
        for (int32 x = 0; x < 9; ++x) {
            REQUIRE(source.set_voxel(
                {x, 1, 1}, {color_ids::green[4], x < 5 ? material_ids::inert : material_ids::leaves}
            ));
            REQUIRE(source.set_state({x, 1, 1}, voxel_state{static_cast<uint8>(x < 8 ? 255 : 3)}));
        }
    }
    REQUIRE(source.set_pivot({-1.5F, 2.0F, 3.5F}));
    const auto text = write_voxm(source.read());
    REQUIRE(text.starts_with("# Voxm File Version 5.2\n"));
    REQUIRE(text.contains("units 16\n"));
    REQUIRE(text.contains("s 0 1 1 8 255\n"));
    REQUIRE(text.contains("s 8 1 1 1 3\n"));
    const auto restored = parse_voxm(text);
    REQUIRE(restored);
    REQUIRE(restored->read().world_units_per_voxel() == 16);
    REQUIRE(restored->read().size() == source.read().size());
    REQUIRE(restored->read().pivot() == source.read().pivot());
    for (int32 z = 0; z < 2; ++z) {
        for (int32 y = 0; y < 3; ++y) {
            for (int32 x = 0; x < 9; ++x) {
                REQUIRE(restored->read().voxel_at({x, y, z}) == source.read().voxel_at({x, y, z}));
                REQUIRE(restored->read().state_at({x, y, z}) == source.read().state_at({x, y, z}));
            }
        }
    }
    const auto legacy = parse_voxm("# Voxm File Version 5.0\nsize 1 1 1\nr 0 0 0 1 51 0\n");
    REQUIRE(legacy);
    REQUIRE(legacy->read().world_units_per_voxel() == 1);
    REQUIRE(legacy->read().state_at({0, 0, 0}) == voxel_state{});
}

TEST_CASE(
    "voxm validates new units and state commands without run overflow", "[serial][model_document]"
) {
    for (const std::string_view commands : {
             "units 0\n",
             "units -1\n",
             "units nope\n",
             "r 0 0 0 1 51 0\nunits 16\n",
             "r 0 0 0 1 51 0\nsize 3 2 2\n",
             "s 0 0 0 1 256\n",
             "s 0 0 0 1 -1\n",
             "s 0 0 0 0 3\n",
             "s 0 0 0 -1 3\n",
             "s -1 0 0 1 3\n",
             "s 0 -1 0 1 3\n",
             "s 0 0 -1 1 3\n",
             "s 2 0 0 1 3\n",
             "s 0 2 0 1 3\n",
             "s 0 0 2 1 3\n",
             "s 1 0 0 2 3\n",
             "s 1 0 0 2147483647 3\n",
             "r 1 0 0 2147483647 51 0\n",
             "s 0 0 0 1\n",
         }) {
        INFO(commands);
        REQUIRE_FALSE(
            parse_voxm(std::string{"# Voxm File Version 5.1\nsize 2 2 2\n"} + std::string{commands})
        );
    }
}

TEST_CASE(
    "custom catalog voxel ids survive a voxm round trip", "[serial][catalog]"
) {
    const auto colors    = std::array{color_def{color_id{200}, "custom.color", vw::colors::red_6}};
    const auto materials = std::array{
        material_def{.id = material_id{201}, .name = "custom.material", .light_range = 7}
    };
    const voxel_catalog catalog{colors, materials};
    auto source = vw::content::model_draft::create(vec3i{2, 1, 1});
    const voxel expected{color_id{200}, material_id{201}};
    REQUIRE(source->set_voxel(vec3i{0, 0, 0}, expected));
    std::istringstream input{write_voxm(source->read())};
    vw::content::voxm_deserializer parser{catalog};
    const auto restored = parser.deserialize(input);
    REQUIRE(restored);
    CHECK(restored->read().voxel_at({0, 0, 0}) == expected);
    CHECK(restored->read().voxel_at({1, 0, 0}).is_empty());
}
