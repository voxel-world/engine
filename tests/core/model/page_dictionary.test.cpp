#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using namespace vw;

namespace {

auto patterned_cells(
    uint8 distinct
) -> std::array<color_id, content::voxel_page_volume> {
    std::array<color_id, content::voxel_page_volume> cells{};
    for (int32 cell = 0; cell < content::voxel_page_volume; ++cell) {
        cells[static_cast<std::size_t>(cell)] =
            color_id{static_cast<uint8>(10 + ((cell * 7) % distinct))};
    }
    return cells;
}

auto mixed_draft(
    uint8 distinct
) -> content::model_draft {
    auto draft = content::model_draft::create({64, 64, 64});
    REQUIRE(draft);
    for (int32 z = 0; z < 64; ++z) {
        for (int32 y = 0; y < 20; ++y) {
            for (int32 x = 0; x < 64; ++x) {
                const auto value = static_cast<uint8>(1 + ((x * 3 + y * 5 + z * 11) % distinct));
                if ((x + z + y) % 5 == 0) {
                    continue;
                }
                REQUIRE(draft->set_voxel({x, y, z}, voxel{color_id{value}, material_id{value}}));
                REQUIRE(draft->set_state({x, y, z}, voxel_state{static_cast<uint8>(value % 3)}));
            }
        }
    }
    return std::move(*draft);
}

}  // namespace

TEST_CASE(
    "a page dictionary keeps every cell and expands like its cell reads", "[pages][dictionary]"
) {
    for (const uint8 distinct : {uint8{1}, uint8{2}, uint8{9}, uint8{16}}) {
        const auto cells = patterned_cells(distinct);
        content::page_dictionary<color_id> coded;
        REQUIRE(content::page_dictionary<color_id>::encode(cells, coded));
        REQUIRE(coded.count == distinct);
        std::array<color_id, content::voxel_page_volume> expanded{};
        coded.expand(expanded);
        for (std::size_t cell = 0; cell < cells.size(); ++cell) {
            REQUIRE(coded.at(cell) == cells[cell]);
            REQUIRE(expanded[cell] == cells[cell]);
        }
    }
}

TEST_CASE(
    "a page with seventeen values does not fit a dictionary", "[pages][dictionary]"
) {
    const auto cells = patterned_cells(17);
    content::page_dictionary<color_id> coded;
    REQUIRE_FALSE(content::page_dictionary<color_id>::encode(cells, coded));
}

TEST_CASE(
    "a coded dictionary takes half of a dense page", "[pages][dictionary]"
) {
    STATIC_REQUIRE(content::page_dictionary_code_bytes == 256);
    STATIC_REQUIRE(sizeof(content::page_dictionary<color_id>) < content::voxel_page_volume);
}

TEST_CASE(
    "published drafts keep small pages coded in every channel", "[pages][dictionary]"
) {
    content::model_store store;
    auto draft = mixed_draft(6);
    static_cast<void>(draft.compact_pages());
    const auto staged = draft.read().page_at({1, 1, 1});
    REQUIRE(staged.colors.coded != nullptr);
    REQUIRE(staged.materials.coded != nullptr);
    REQUIRE(staged.states.coded != nullptr);
    auto owner = store.create_dynamic(std::move(draft));
    REQUIRE(owner);
    auto lease = owner->handle().snapshot();
    REQUIRE(lease);
    const auto page = lease->read().page_at({1, 1, 1});
    REQUIRE(page.colors.coded != nullptr);
    REQUIRE(page.materials.coded != nullptr);
    REQUIRE(page.states.coded != nullptr);
}

TEST_CASE(
    "editing a coded page widens it and the commit codes it again", "[pages][dictionary]"
) {
    content::model_store store;
    auto draft = mixed_draft(4);
    static_cast<void>(draft.compact_pages());
    auto owner = store.create_dynamic(std::move(draft));
    REQUIRE(owner);
    auto before = owner->handle().snapshot();
    REQUIRE(before);
    const auto* old_page = before->read().page_at({0, 0, 0}).colors.coded;
    REQUIRE(old_page != nullptr);

    auto edit = owner->edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({1, 1, 1}, voxel{color_id{200}, material_id{3}}));
    REQUIRE(edit->commit());

    auto after = owner->handle().snapshot();
    REQUIRE(after);
    const auto page = after->read().page_at({0, 0, 0});
    REQUIRE(page.colors.coded != nullptr);
    REQUIRE(page.colors.coded != old_page);
    REQUIRE(after->read().voxel_at({1, 1, 1}).color == color_id{200});
    REQUIRE(before->read().voxel_at({1, 1, 1}).color != color_id{200});
    REQUIRE(after->read().voxel_at({2, 1, 1}) == before->read().voxel_at({2, 1, 1}));
}

TEST_CASE(
    "a page that grows past sixteen values stays dense after commit", "[pages][dictionary]"
) {
    content::model_store store;
    auto draft = mixed_draft(4);
    static_cast<void>(draft.compact_pages());
    auto owner = store.create_dynamic(std::move(draft));
    REQUIRE(owner);
    auto edit = owner->edit();
    REQUIRE(edit);
    for (int32 i = 0; i < 20; ++i) {
        REQUIRE(edit->set_voxel(
            {i % 8, (i / 8) % 8, 0}, voxel{color_id{static_cast<uint8>(100 + i)}, material_id{1}}
        ));
    }
    REQUIRE(edit->commit());
    auto lease = owner->handle().snapshot();
    REQUIRE(lease);
    const auto colors = lease->read().page_at({0, 0, 0}).colors;
    REQUIRE(colors.coded == nullptr);
    REQUIRE(colors.dense.size() == content::voxel_page_volume);
    REQUIRE(lease->read().voxel_at({3, 1, 0}).color == color_id{111});
}

TEST_CASE(
    "occupancy and faces agree between coded and dense pages", "[pages][dictionary]"
) {
    auto coded_draft = mixed_draft(5);
    auto dense_draft = mixed_draft(5);
    static_cast<void>(coded_draft.compact_pages());
    REQUIRE(coded_draft.read().page_at({0, 0, 0}).colors.coded != nullptr);
    REQUIRE(dense_draft.read().page_at({0, 0, 0}).colors.coded == nullptr);

    content::voxel_occupancy from_coded;
    content::voxel_occupancy from_dense;
    REQUIRE(content::build_occupancy(coded_draft.read(), from_coded));
    REQUIRE(content::build_occupancy(dense_draft.read(), from_dense));
    REQUIRE(from_coded.rows == from_dense.rows);

    for (const auto face : spatial::cube::faces) {
        content::face_occupancy coded_face;
        content::face_occupancy dense_face;
        REQUIRE(content::extract_face(coded_draft.read(), face, coded_face));
        REQUIRE(content::extract_face(dense_draft.read(), face, dense_face));
        REQUIRE(coded_face.rows == dense_face.rows);
    }
}

TEST_CASE(
    "a draft page assigned from a coded view keeps the dictionary", "[pages][dictionary]"
) {
    auto source = mixed_draft(3);
    static_cast<void>(source.compact_pages());
    auto target = content::model_draft::create({64, 64, 64});
    REQUIRE(target);
    const auto page = source.read().page_at({2, 1, 3});
    REQUIRE(target->set_page({2, 1, 3}, page));
    const auto copied = target->read().page_at({2, 1, 3});
    REQUIRE(copied.colors.coded != nullptr);
    REQUIRE(*copied.colors.coded == *page.colors.coded);
    for (int32 cell = 0; cell < content::voxel_page_volume; ++cell) {
        REQUIRE(
            copied.materials.at(static_cast<std::size_t>(cell)) ==
            page.materials.at(static_cast<std::size_t>(cell))
        );
    }
}
