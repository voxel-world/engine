module;
#include <catch2/catch_test_macros.hpp>

module vw.core;
import std;
import :model.pages;
import :model.content;

using namespace vw;

namespace {

template <typename T>
auto page_identity(
    const vw::content::voxel_channel_view<T>& channel
) -> const void* {
    if (channel.coded != nullptr) {
        return channel.coded;
    }
    return channel.dense.data();
}

constexpr int32 side = 16;

auto scatter(
    int32 x, int32 y, int32 z
) -> bool {
    return (((x * 73) ^ (y * 151) ^ (z * 31)) % 5) != 0;
}

template <typename F>
auto each_position(
    vec3i size, F&& body
) -> void {
    for (int32 z = 0; z < size.z; ++z) {
        for (int32 y = 0; y < size.y; ++y) {
            for (int32 x = 0; x < size.x; ++x) {
                body(vec3i{x, y, z});
            }
        }
    }
}

auto partial_uniform(
    vw::content::voxel_content& model
) -> void {
    each_position(model.size(), [&](vec3i p) {
        model.set_voxel(p, voxel{color_id{7}, material_ids::leaves});
        model.set_state(p, voxel_state{213});
    });
    model.compact_pages();
}

auto check_uniform_channels(
    const vw::content::voxel_content& content
) -> void {
    for (int32 z = 0; z < content.pages_z(); ++z) {
        for (int32 y = 0; y < content.pages_y(); ++y) {
            for (int32 x = 0; x < content.pages_x(); ++x) {
                const auto color       = content.read_color_page(x, y, z);
                const auto material_id = content.read_material_page(x, y, z);
                const auto state       = content.read_state_page(x, y, z);
                REQUIRE(color.is_uniform());
                REQUIRE(color.uniform == color_id{7});
                REQUIRE(material_id.is_uniform());
                REQUIRE(material_id.uniform == material_ids::leaves);
                REQUIRE(state.is_uniform());
                REQUIRE(state.uniform == voxel_state{213});
            }
        }
    }
    const auto memory = content.memory();
    REQUIRE(memory.color_payload_bytes == 0);
    REQUIRE(memory.material_payload_bytes == 0);
    REQUIRE(memory.state_payload_bytes == 0);
}

auto check_dense_padding(
    const vw::content::voxel_content& content
) -> void {
    for (int32 pz = 0; pz < content.pages_z(); ++pz) {
        for (int32 py = 0; py < content.pages_y(); ++py) {
            for (int32 px = 0; px < content.pages_x(); ++px) {
                const auto color       = content.read_color_page(px, py, pz);
                const auto material_id = content.read_material_page(px, py, pz);
                const auto state       = content.read_state_page(px, py, pz);
                for (int32 z = 0; z < 8; ++z) {
                    for (int32 y = 0; y < 8; ++y) {
                        for (int32 x = 0; x < 8; ++x) {
                            if (px * 8 + x < content.width() && py * 8 + y < content.height() &&
                                pz * 8 + z < content.depth()) {
                                continue;
                            }
                            const auto at = static_cast<std::size_t>(x + y * 8 + z * 64);
                            if (!color.is_uniform()) {
                                REQUIRE(color.dense[at] == color_id{});
                            }
                            if (!material_id.is_uniform()) {
                                REQUIRE(material_id.dense[at] == vw::material_id{});
                            }
                            if (!state.is_uniform()) {
                                REQUIRE(state.dense[at] == voxel_state{});
                            }
                        }
                    }
                }
            }
        }
    }
}

}  // namespace

TEST_CASE(
    "sparse one-color pages are coded at four bits and preserve their air", "[asset][pages]"
) {
    vw::content::page_pool pool;
    vw::content::voxel_content model{pool, side, side, side};
    {
        each_position(model.size(), [&](vec3i p) {
            if (scatter(p.x, p.y, p.z)) {
                model.set_voxel(p, voxel{color_id{7}});
            }
        });
    }
    REQUIRE(model.compact_pages() == 0);
    REQUIRE(pool.allocated_count() == 8);
    REQUIRE(pool.coded_count() == 8);
    REQUIRE(pool.dense_count() == 0);
    each_position(model.size(), [&](vec3i p) {
        const auto expected = scatter(p.x, p.y, p.z) ? color_id{7} : color_id{};
        REQUIRE(model.get_color(p) == expected);
        REQUIRE(model.is_empty(p) == expected.is_empty());
    });
}

TEST_CASE(
    "pages with up to sixteen colors are coded and larger sets stay dense", "[asset][pages]"
) {
    vw::content::page_pool pool;
    vw::content::voxel_content model{pool, 8, 8, 8};
    for (const uint8 colors : {uint8{2}, uint8{15}, uint8{16}, uint8{17}, uint8{255}}) {
        each_position(model.size(), [&](vec3i p) {
            model.set_voxel(
                p, voxel{color_id{static_cast<uint8>(1 + (p.x + p.y * 8 + p.z * 64) % colors)}}
            );
        });
        REQUIRE(model.compact_pages() == 0);
        const bool coded = colors <= vw::content::page_dictionary_capacity;
        REQUIRE(
            model.get_page_mode(0, 0, 0) ==
            (coded ? vw::content::page_mode::coded : vw::content::page_mode::dense)
        );
        REQUIRE(pool.allocated_count() == 1);
        REQUIRE(pool.coded_count() == (coded ? 1U : 0U));
        REQUIRE(
            model.memory().color_payload_bytes ==
            (coded ? sizeof(vw::content::page_dictionary<color_id>) : 512U)
        );
        each_position(model.size(), [&](vec3i p) {
            REQUIRE(
                model.get_color(p) ==
                color_id{static_cast<uint8>(1 + (p.x + p.y * 8 + p.z * 64) % colors)}
            );
        });
    }
}

TEST_CASE(
    "digging a uniform page creates one dense page without changing its neighbors", "[asset][pages]"
) {
    vw::content::page_pool pool;
    vw::content::voxel_content model{pool, side, side, side};
    model.fill(voxel{color_id{7}, material_ids::wood});
    REQUIRE(pool.allocated_count() == 0);
    model.set_state(1, 2, 3, voxel_state{9});
    model.set_voxel(1, 2, 3, voxel{});
    REQUIRE(pool.allocated_count() == 1);
    REQUIRE(model.get_page_mode(0, 0, 0) == vw::content::page_mode::dense);
    REQUIRE(model.get_page_mode(1, 1, 1) == vw::content::page_mode::uniform);
    REQUIRE(model.get_material(1, 2, 3) == material_id{});
    REQUIRE(model.get_state(1, 2, 3) == voxel_state{});
    each_position(model.size(), [&](vec3i p) {
        REQUIRE(model.get_color(p) == (p == vec3i{1, 2, 3} ? color_id{} : color_id{7}));
    });
}

TEST_CASE(
    "restoring a changed color page folds it to uniform and clearing it folds to air",
    "[asset][pages]"
) {
    vw::content::page_pool pool;
    vw::content::voxel_content model{pool, 8, 8, 8};
    model.fill(voxel{color_id{7}});
    model.set_voxel(1, 2, 3, voxel{color_id{9}});
    REQUIRE(pool.allocated_count() == 1);
    model.set_voxel(1, 2, 3, voxel{color_id{7}});
    REQUIRE(model.compact_pages() == 1);
    REQUIRE(model.get_page_mode(0, 0, 0) == vw::content::page_mode::uniform);
    REQUIRE(pool.allocated_count() == 0);
    each_position(model.size(), [&](vec3i p) { model.set_voxel(p, voxel{}); });
    REQUIRE(model.compact_pages() == 1);
    REQUIRE(model.get_page_mode(0, 0, 0) == vw::content::page_mode::empty);
    REQUIRE(pool.allocated_count() == 0);
    REQUIRE(model.scan_fill() == vw::content::model_fill::air);
}

TEST_CASE(
    "channel edits allocate only the channel they change", "[asset][pages][material][state]"
) {
    vw::content::page_pool pool;
    vw::content::voxel_content model{pool, 8, 8, 8};
    model.fill(voxel{color_id{7}, material_ids::wood});
    model.set_state(1, 2, 3, voxel_state{9});
    auto memory = model.memory();
    REQUIRE(memory.color_payload_bytes == 0);
    REQUIRE(memory.material_payload_bytes == 0);
    REQUIRE(memory.state_payload_bytes == 512);
    model.set_voxel(1, 2, 3, voxel{color_id{7}, material_ids::leaves});
    REQUIRE(model.get_state(1, 2, 3) == voxel_state{});
    model.compact_pages();
    memory = model.memory();
    REQUIRE(memory.color_payload_bytes == 0);
    REQUIRE(memory.material_payload_bytes == sizeof(vw::content::page_dictionary<material_id>));
    REQUIRE(memory.state_payload_bytes == 0);
    REQUIRE(model.get_color(1, 2, 3) == color_id{7});
    REQUIRE(model.get_material(0, 0, 0) == material_ids::wood);
}
TEST_CASE(
    "content directories follow actual extents and uniform channels need no payload",
    "[asset][pages]"
) {
    vw::content::page_pool pool;
    for (const vec3i size : {vec3i{1, 1, 1}, vec3i{9, 5, 3}, vec3i{8, 8, 8}, vec3i{64, 64, 64}}) {
        vw::content::voxel_content content{pool, size.x, size.y, size.z};
        const auto count =
            static_cast<std::size_t>((size.x + 7) / 8) * ((size.y + 7) / 8) * ((size.z + 7) / 8);
        REQUIRE(content.page_count() == count);
        REQUIRE(content.memory().color_directory_bytes == count * sizeof(vw::content::page_entry));
        REQUIRE(
            content.memory().color_directory_capacity_bytes >=
            content.memory().color_directory_bytes
        );
        REQUIRE(content.memory().color_payload_bytes == 0);
        REQUIRE(content.memory().material_capacity_bytes == 0);
        REQUIRE(content.memory().state_capacity_bytes == 0);
        content.fill(voxel{color_id{7}, material_ids::wood});
        REQUIRE(pool.allocated_count() == 0);
        each_position(size, [&](vec3i p) {
            REQUIRE(content.get_voxel(p) == voxel{color_id{7}, material_ids::wood});
        });
    }
}

TEST_CASE(
    "partial pages fold all three channels using only logical cells",
    "[asset][pages][material][state]"
) {
    vw::content::page_pool pool;
    for (const vec3i size : {vec3i{1, 1, 1}, vec3i{9, 5, 3}, vec3i{7, 9, 15}, vec3i{8, 8, 8}}) {
        vw::content::voxel_content model{pool, size.x, size.y, size.z};
        partial_uniform(model);
        check_uniform_channels(model);
        each_position(size, [&](vec3i p) {
            REQUIRE(model.get_voxel(p) == voxel{color_id{7}, material_ids::leaves});
            REQUIRE(model.get_state(p) == voxel_state{213});
        });
        {
            each_position(size, [&](vec3i p) { model.set_voxel(p, voxel{}); });
            model.compact_pages();
        }
        each_position(size, [&](vec3i p) {
            REQUIRE(model.get_color(p).is_empty());
            REQUIRE(model.get_material(p) == material_id{});
            REQUIRE(model.get_state(p) == voxel_state{});
        });
        REQUIRE(model.scan_fill() == vw::content::model_fill::air);
        const auto memory = model.memory();
        REQUIRE(memory.color_payload_bytes == 0);
        REQUIRE(memory.material_payload_bytes == 0);
        REQUIRE(memory.state_payload_bytes == 0);
    }
}

TEST_CASE(
    "unfolding partial uniform channels makes canonical air padding and independent snapshots",
    "[asset][pages][state]"
) {
    vw::content::page_pool pool;
    for (const vec3i size : {vec3i{1, 1, 1}, vec3i{9, 5, 3}, vec3i{7, 9, 15}}) {
        vw::content::voxel_content model{pool, size.x, size.y, size.z};
        partial_uniform(model);
        const vec3i edge{size.x - 1, size.y - 1, size.z - 1};
        model.set_voxel(edge, voxel{color_id{9}, material_ids::wood});
        model.set_state(edge, voxel_state{17});
        check_dense_padding(model);
        auto snapshot = model.fork_shared();
        REQUIRE(snapshot.get_voxel(edge) == voxel{color_id{9}, material_ids::wood});
        REQUIRE(snapshot.get_state(edge) == voxel_state{17});
        check_dense_padding(snapshot);
        model.set_voxel(edge, voxel{color_id{7}, material_ids::leaves});
        model.set_state(edge, voxel_state{213});
        model.compact_pages();
        check_uniform_channels(model);
        REQUIRE(snapshot.get_voxel(edge) == voxel{color_id{9}, material_ids::wood});
        REQUIRE(snapshot.get_state(edge) == voxel_state{17});
        const uint32 words = static_cast<uint32>((size.x + 31) / 32);
        std::vector<uint32> actual(static_cast<std::size_t>(words) * size.y * size.z);
        snapshot.build_bit_rows(actual);
        each_position(size, [&](vec3i p) {
            REQUIRE(
                ((actual[(static_cast<std::size_t>(p.z) * size.y + p.y) * words + p.x / 32] >>
                  (p.x % 32)) &
                 1U) == 1U
            );
        });
        const uint32 tail = static_cast<uint32>(size.x) % 32;
        if (tail != 0) {
            for (std::size_t row = words - 1; row < actual.size(); row += words) {
                REQUIRE((actual[row] >> tail) == 0);
            }
        }
    }
}

TEST_CASE(
    "content moves transfer payload ownership and destruction releases it exactly once",
    "[asset][pages]"
) {
    vw::content::page_pool first_pool, second_pool;
    {
        vw::content::voxel_content first{first_pool, 9, 5, 3};
        first.set_voxel(0, 0, 0, voxel{color_id{7}, material_ids::wood});
        first.set_state(0, 0, 0, voxel_state{13});
        REQUIRE(first_pool.allocated_count() == 1);
        vw::content::voxel_content moved{std::move(first)};
        REQUIRE(moved.get_voxel(0, 0, 0) == voxel{color_id{7}, material_ids::wood});
        REQUIRE(moved.get_state(0, 0, 0) == voxel_state{13});
        vw::content::voxel_content target{second_pool, 8, 8, 8};
        target.set_voxel(0, 0, 0, voxel{color_id{9}});
        REQUIRE(second_pool.allocated_count() == 1);
        target = std::move(moved);
        REQUIRE(second_pool.allocated_count() == 0);
        REQUIRE(first_pool.allocated_count() == 1);
        REQUIRE(target.size() == vec3i{9, 5, 3});
        REQUIRE(target.get_state(0, 0, 0) == voxel_state{13});
    }
    REQUIRE(first_pool.allocated_count() == 0);
    REQUIRE(second_pool.allocated_count() == 0);
}

TEST_CASE(
    "content copies cross pools without aliases and rejects mismatched extents before mutation",
    "[asset][pages]"
) {
    vw::content::page_pool first_pool, second_pool;
    vw::content::voxel_content source{first_pool, 9, 5, 3};
    source.set_voxel(8, 4, 2, voxel{color_id{7}, material_ids::leaves});
    source.set_state(8, 4, 2, voxel_state{31});
    vw::content::voxel_content target{second_pool, 9, 5, 3};
    target.clone_pages_from(source);
    source.set_voxel(8, 4, 2, voxel{color_id{9}, material_ids::wood});
    REQUIRE(target.get_voxel(8, 4, 2) == voxel{color_id{7}, material_ids::leaves});
    REQUIRE(target.get_state(8, 4, 2) == voxel_state{31});
    target.clone_pages_from(target);
    REQUIRE(target.get_state(8, 4, 2) == voxel_state{31});
    vw::content::voxel_content wrong{second_pool, 8, 8, 8};
    wrong.fill(voxel{color_id{4}, material_ids::wood});
    REQUIRE_THROWS_AS(wrong.clone_pages_from(source), std::invalid_argument);
    REQUIRE(wrong.get_voxel(0, 0, 0) == voxel{color_id{4}, material_ids::wood});
    check_dense_padding(target);
}

TEST_CASE(
    "whole page writes preserve other pages and clear only the written page states",
    "[asset][pages]"
) {
    auto model = vw::content::model_draft::create({9, 5, 3});
    model->set_voxel({0, 0, 0}, voxel{color_id{7}, material_ids::wood}).value();
    model->set_state({0, 0, 0}, voxel_state{9}).value();
    REQUIRE(model->fill_page({1, 0, 0}, voxel{color_id{8}, material_ids::leaves}));
    REQUIRE(model->read().state_at({0, 0, 0}) == voxel_state{9});
    REQUIRE(model->read().voxel_at({0, 0, 0}) == voxel{color_id{7}, material_ids::wood});
    for (int32 z = 0; z < 3; ++z) {
        for (int32 y = 0; y < 5; ++y) {
            REQUIRE(model->read().voxel_at({8, y, z}) == voxel{color_id{8}, material_ids::leaves});
            REQUIRE(model->read().state_at({8, y, z}) == voxel_state{});
        }
    }
    model->set_state({8, 0, 0}, voxel_state{19}).value();
    REQUIRE(model->fill_page({1, 0, 0}, voxel{color_id{8}, material_ids::leaves}));
    REQUIRE(model->read().state_at({8, 0, 0}) == voxel_state{});
    auto snapshot = vw::content::edited(model->read(), {});
    snapshot->fill(voxel{}).value();
    REQUIRE(model->read().voxel_at({8, 0, 0}).color == color_id{8});
    REQUIRE(vw::content::scan_fill(snapshot->read()) == vw::content::model_fill::air);
}
TEST_CASE(
    "occupancy material rows boundaries and GPU bits match independent voxel data",
    "[asset][pages][material]"
) {
    vw::content::page_pool pool;
    vw::content::voxel_content model{pool, 64, 64, 64};
    const auto expected_color = [](vec3i p) {
        return scatter(p.x, p.y, p.z) ?
            color_id{static_cast<uint8>(1 + (p.x + p.y * 3 + p.z * 7) % 254)} :
            color_id{};
    };
    const auto expected_material = [&](vec3i p) {
        return expected_color(p).is_empty() ?
            material_id{} :
            material_id{static_cast<uint8>((p.x / 8 + p.y / 8 + p.z / 8) % 3)};
    };
    {
        each_position(model.size(), [&](vec3i p) {
            model.set_voxel(p, voxel{expected_color(p), expected_material(p)});
        });
        model.compact_pages();
    }
    auto occupancy = std::make_unique<vw::content::voxel_occupancy>();
    auto rows      = std::make_unique<vw::content::voxel_occupancy>();
    auto leaf      = std::make_unique<vw::content::voxel_occupancy>();
    REQUIRE(model.build_occupancy(*occupancy));
    REQUIRE(model.build_rows_page_by_page(*rows));
    REQUIRE(rows->rows == occupancy->rows);
    rows->clear();
    REQUIRE(model.build_x_rows(*rows));
    REQUIRE(rows->rows == occupancy->rows);
    rows->rows.fill(~uint64{0});
    REQUIRE(model.build_x_rows(*rows, 2, 6, 1, 7));
    constexpr uint64 selected_x = ((uint64{1} << 48) - 1) & ~((uint64{1} << 16) - 1);
    for (int32 y = 0; y < 64; ++y) {
        for (int32 z = 0; z < 64; ++z) {
            const uint64 expected =
                z >= 8 && z < 56 ? occupancy->row(y, z) & selected_x : ~uint64{0};
            REQUIRE(rows->row(y, z) == expected);
        }
    }
    material_set wanted;
    wanted.set(material_ids::leaves.value);
    REQUIRE(model.build_rows_of(*leaf, wanted));
    std::vector<uint32> gpu(64 * 64 * 2);
    model.build_bit_rows(gpu);
    each_position(model.size(), [&](vec3i p) {
        const bool solid = !expected_color(p).is_empty();
        REQUIRE(occupancy->test(p.x, p.y, p.z) == solid);
        REQUIRE(((occupancy->zrow(p.y, p.x) >> p.z) & 1U) == static_cast<uint64>(solid));
        REQUIRE(leaf->test(p.x, p.y, p.z) == (expected_material(p) == material_ids::leaves));
        REQUIRE(
            ((leaf->zrow(p.y, p.x) >> p.z) & 1U) ==
            static_cast<uint64>(expected_material(p) == material_ids::leaves)
        );
        const auto word = static_cast<std::size_t>(p.z * 64 + p.y) * 2 + p.x / 32;
        REQUIRE(((gpu[word] >> (p.x % 32)) & 1U) == static_cast<uint32>(solid));
    });
    for (const auto face : spatial::cube::faces) {
        vw::content::face_occupancy solid, material_id;
        REQUIRE(model.extract_face(face, solid, wanted, material_id));
        for (int32 b = 0; b < 64; ++b) {
            for (int32 a = 0; a < 64; ++a) {
                const auto p = spatial::cube::lift_off_face_plane(
                    face, {a, b}, spatial::cube::boundary_coordinate(face, 64)
                );
                REQUIRE(solid.test(a, b) == !expected_color(p).is_empty());
                REQUIRE(material_id.test(a, b) == (expected_material(p) == material_ids::leaves));
            }
        }
    }
}

TEST_CASE(
    "emitter collection never includes canonical padding outside logical extents",
    "[asset][pages][emission]"
) {
    vw::content::page_pool pool;
    material_levels levels{};
    levels[material_ids::lamp.value] = 14;
    for (const vec3i size : {vec3i{1, 1, 1}, vec3i{9, 5, 3}, vec3i{8, 8, 8}}) {
        vw::content::voxel_content model{pool, size.x, size.y, size.z};
        model.fill(voxel{color_id{7}, material_ids::lamp});
        model.compact_pages();
        std::vector<vw::content::emitting_voxel> emitters;
        model.collect_emitters(levels, emitters);
        REQUIRE(emitters.size() == static_cast<std::size_t>(size.x) * size.y * size.z);
        for (const auto& emitter : emitters) {
            REQUIRE(emitter.x < size.x);
            REQUIRE(emitter.y < size.y);
            REQUIRE(emitter.z < size.z);
            REQUIRE(emitter.level == 14);
            REQUIRE(emitter.color == color_id{7});
        }
        model.set_voxel(0, 0, 0, voxel{});
        emitters.clear();
        model.collect_emitters(levels, emitters);
        REQUIRE(emitters.size() + 1 == static_cast<std::size_t>(size.x) * size.y * size.z);
    }
}

TEST_CASE(
    "model dimensions reject oversized drafts and preserve partial word padding", "[asset][pages]"
) {
    vw::content::page_pool pool;
    REQUIRE_THROWS_AS((vw::content::voxel_content{pool, 0, 1, 1}), std::invalid_argument);
    REQUIRE_THROWS_AS((vw::content::voxel_content{pool, 1, -1, 1}), std::invalid_argument);
    REQUIRE_THROWS_AS((vw::content::voxel_content{pool, 1, 1, 1, 0}), std::invalid_argument);
    REQUIRE_THROWS_AS(
        (vw::content::voxel_content{pool, std::numeric_limits<int32>::max(), 1, 1}),
        std::invalid_argument
    );
    REQUIRE(pool.allocated_count() == 0);
    REQUIRE(
        vw::content::model_draft::create({129, 3, 2}, 7).error() ==
        vw::content::model_error::invalid_extents
    );
    auto draft = vw::content::model_draft::create({63, 3, 2}, 7);
    REQUIRE(draft);
    REQUIRE(draft->set_pivot({0.25F, -2.F, 3.F}));
    REQUIRE(draft->set_voxel({62, 2, 1}, {color_id{9}, material_ids::wood}));
    REQUIRE(draft->set_state({62, 2, 1}, voxel_state{27}));
    vw::content::model_store store;
    auto owner    = store.create_dynamic(std::move(*draft));
    auto snapshot = owner->handle().snapshot();
    REQUIRE(snapshot);
    const auto view = snapshot->read();
    REQUIRE(view.world_units_per_voxel() == 7);
    REQUIRE(view.pivot() == vec3f{0.25F, -2.F, 3.F});
    REQUIRE(view.voxel_at({62, 2, 1}) == voxel{color_id{9}, material_ids::wood});
    REQUIRE(view.state_at({62, 2, 1}) == voxel_state{27});
    std::vector<uint32> bits(2 * 3 * 2);
    build_bit_rows(view, bits);
    for (std::size_t at = 0; at < bits.size(); ++at)
        REQUIRE(bits[at] == (at + 1 == bits.size() ? 1U << 30 : 0U));
}

TEST_CASE(
    "shared content forks detach only changed dense channels once", "[asset][pages][cow]"
) {
    vw::content::page_pool pool;
    vw::content::voxel_content source{pool, 9, 5, 3};
    source.fill(voxel{color_id{7}, material_id{1}});
    for (const int32 x : {0, 8}) {
        source.set_voxel(x, 0, 0, voxel{color_id{8}, material_id{2}});
        source.set_state(x, 0, 0, voxel_state{9});
    }
    source.prepare_read();
    REQUIRE(pool.allocated_count() == 2);
    auto fork = source.fork_shared();
    fork.set_voxel(0, 0, 0, source.get_voxel(0, 0, 0));
    fork.set_state(0, 0, 0, source.get_state(0, 0, 0));
    REQUIRE(fork.copy_counts().color == 0);
    REQUIRE(fork.copy_counts().material_id == 0);
    REQUIRE(fork.copy_counts().state == 0);
    REQUIRE(pool.allocated_count() == 2);
    REQUIRE(fork.memory().material_backing_identity == source.memory().material_backing_identity);
    REQUIRE(fork.memory().state_backing_identity == source.memory().state_backing_identity);
    REQUIRE(fork.memory().material_capacity_bytes >= fork.memory().material_backing_capacity_bytes);
    for (const int32 page : {0, 1}) {
        REQUIRE(
            page_identity(fork.read_color_page(page, 0, 0)) ==
            page_identity(source.read_color_page(page, 0, 0))
        );
        REQUIRE(
            page_identity(fork.read_material_page(page, 0, 0)) ==
            page_identity(source.read_material_page(page, 0, 0))
        );
        REQUIRE(
            page_identity(fork.read_state_page(page, 0, 0)) ==
            page_identity(source.read_state_page(page, 0, 0))
        );
    }
    fork.set_voxel(1, 0, 0, voxel{color_id{10}, material_id{1}});
    REQUIRE(fork.copy_counts().color == 1);
    REQUIRE(fork.copy_counts().material_id == 0);
    REQUIRE(fork.copy_counts().state == 0);
    REQUIRE(pool.allocated_count() == 3);
    const auto* color_copy = page_identity(fork.read_color_page(0, 0, 0));
    REQUIRE(color_copy != page_identity(source.read_color_page(0, 0, 0)));
    REQUIRE(
        page_identity(fork.read_material_page(0, 0, 0)) ==
        page_identity(source.read_material_page(0, 0, 0))
    );
    REQUIRE(
        page_identity(fork.read_state_page(0, 0, 0)) ==
        page_identity(source.read_state_page(0, 0, 0))
    );
    fork.set_voxel(2, 0, 0, voxel{color_id{11}, material_id{1}});
    REQUIRE(page_identity(fork.read_color_page(0, 0, 0)) == color_copy);
    REQUIRE(fork.copy_counts().color == 1);
    fork.set_voxel(3, 0, 0, voxel{color_id{7}, material_id{3}});
    REQUIRE(fork.copy_counts().color == 1);
    REQUIRE(fork.copy_counts().material_id == 1);
    REQUIRE(fork.copy_counts().state == 0);
    const auto* material_copy = page_identity(fork.read_material_page(0, 0, 0));
    REQUIRE(material_copy != page_identity(source.read_material_page(0, 0, 0)));
    fork.set_voxel(4, 0, 0, voxel{color_id{7}, material_id{4}});
    REQUIRE(page_identity(fork.read_material_page(0, 0, 0)) == material_copy);
    REQUIRE(fork.copy_counts().material_id == 1);
    fork.set_state(5, 0, 0, voxel_state{6});
    const auto* state_copy = page_identity(fork.read_state_page(0, 0, 0));
    REQUIRE(state_copy != page_identity(source.read_state_page(0, 0, 0)));
    fork.set_state(6, 0, 0, voxel_state{7});
    REQUIRE(page_identity(fork.read_state_page(0, 0, 0)) == state_copy);
    REQUIRE(fork.copy_counts().state == 1);
    REQUIRE(source.get_color(1, 0, 0) == color_id{7});
    REQUIRE(source.get_material(3, 0, 0) == material_id{1});
    REQUIRE(source.get_state(5, 0, 0) == voxel_state{});
    REQUIRE(
        page_identity(fork.read_color_page(1, 0, 0)) ==
        page_identity(source.read_color_page(1, 0, 0))
    );
    REQUIRE(
        page_identity(fork.read_material_page(1, 0, 0)) ==
        page_identity(source.read_material_page(1, 0, 0))
    );
    REQUIRE(
        page_identity(fork.read_state_page(1, 0, 0)) ==
        page_identity(source.read_state_page(1, 0, 0))
    );
    auto sibling = source.fork_shared();
    REQUIRE(sibling.get_color(1, 0, 0) == color_id{7});
    REQUIRE(sibling.copy_counts().color == 0);
    sibling.set_voxel(8, 1, 0, voxel{color_id{12}, material_id{5}});
    sibling.set_state(8, 1, 0, voxel_state{13});
    for (int32 z = 0; z < 8; ++z) {
        for (int32 y = 0; y < 8; ++y) {
            for (int32 x = 0; x < 8; ++x) {
                if (x == 0 && y < 5 && z < 3) {
                    continue;
                }
                const auto at =
                    static_cast<std::size_t>(vw::content::voxel_page_local_index(x, y, z));
                REQUIRE(sibling.read_color_page(1, 0, 0).dense[at] == color_id{});
                REQUIRE(sibling.read_material_page(1, 0, 0).dense[at] == material_id{});
                REQUIRE(sibling.read_state_page(1, 0, 0).dense[at] == voxel_state{});
            }
        }
    }
    std::vector<uint32> bits(vw::content::bit_row_words(9) * 5 * 3);
    sibling.build_bit_rows(bits);
    each_position(sibling.size(), [&](vec3i at) {
        const auto row = static_cast<std::size_t>(at.y + 5 * at.z);
        REQUIRE(
            ((bits[row] >> at.x) & 1U) == static_cast<uint32>(!sibling.get_color(at).is_empty())
        );
    });
}

TEST_CASE(
    "shared roots retain payload through destruction folding fill and move", "[asset][pages][cow]"
) {
    vw::content::page_pool pool;
    std::optional<vw::content::voxel_content> survivor;
    {
        vw::content::voxel_content source{pool, 9, 5, 3};
        source.fill(voxel{color_id{7}, material_id{1}});
        source.set_voxel(8, 0, 0, voxel{color_id{8}, material_id{2}});
        source.set_state(8, 0, 0, voxel_state{9});
        source.prepare_read();
        survivor.emplace(source.fork_shared());
        auto folded = source.fork_shared();
        folded.set_voxel(8, 0, 0, voxel{color_id{7}, material_id{1}});
        folded.compact_pages();
        REQUIRE(folded.get_page_mode(1, 0, 0) == vw::content::page_mode::uniform);
        REQUIRE(folded.get_page_material(1, 0, 0) == material_id{1});
        REQUIRE(folded.get_page_state(1, 0, 0) == voxel_state{});
        REQUIRE(source.get_color(8, 0, 0) == color_id{8});
        REQUIRE(source.get_material(8, 0, 0) == material_id{2});
        REQUIRE(source.get_state(8, 0, 0) == voxel_state{9});
        folded.fill(voxel{});
        REQUIRE(folded.scan_fill() == vw::content::model_fill::air);
        REQUIRE(survivor->get_color(8, 0, 0) == color_id{8});
    }
    REQUIRE(pool.allocated_count() == 1);
    REQUIRE(survivor->get_color(8, 0, 0) == color_id{8});
    REQUIRE(survivor->get_material(8, 0, 0) == material_id{2});
    REQUIRE(survivor->get_state(8, 0, 0) == voxel_state{9});
    auto moved = std::move(*survivor);
    survivor.reset();
    REQUIRE(moved.get_state(8, 0, 0) == voxel_state{9});
    moved.fill(voxel{});
    REQUIRE(pool.allocated_count() == 0);
}

TEST_CASE(
    "shared uniform channels unfold privately and legacy clones remain deep", "[asset][pages][cow]"
) {
    vw::content::page_pool pool;
    vw::content::voxel_content source{pool, 9, 5, 3};
    source.fill(voxel{color_id{7}, material_id{1}});
    source.prepare_read();
    auto fork = source.fork_shared();
    fork.set_voxel(8, 0, 0, voxel{color_id{8}, material_id{2}});
    fork.set_state(8, 0, 0, voxel_state{9});
    REQUIRE(fork.copy_counts().color == 0);
    REQUIRE(fork.copy_counts().material_id == 0);
    REQUIRE(fork.copy_counts().state == 0);
    REQUIRE(source.get_page_mode(1, 0, 0) == vw::content::page_mode::uniform);
    REQUIRE(source.get_page_material(1, 0, 0) == material_id{1});
    REQUIRE(source.get_page_state(1, 0, 0) == voxel_state{});
    vw::content::voxel_content deep{pool, 9, 5, 3};
    deep.clone_pages_from(fork);
    REQUIRE(
        page_identity(deep.read_color_page(1, 0, 0)) != page_identity(fork.read_color_page(1, 0, 0))
    );
    REQUIRE(
        page_identity(deep.read_material_page(1, 0, 0)) !=
        page_identity(fork.read_material_page(1, 0, 0))
    );
    REQUIRE(
        page_identity(deep.read_state_page(1, 0, 0)) != page_identity(fork.read_state_page(1, 0, 0))
    );
    REQUIRE(deep.memory().material_backing_identity != fork.memory().material_backing_identity);
    deep.set_voxel(8, 0, 0, voxel{color_id{10}, material_id{3}});
    REQUIRE(fork.get_color(8, 0, 0) == color_id{8});
    REQUIRE(fork.get_material(8, 0, 0) == material_id{2});
    REQUIRE(fork.get_state(8, 0, 0) == voxel_state{9});
    REQUIRE(deep.copy_counts().color == 0);
}

TEST_CASE(
    "retained versions grow stable channel arenas beyond one root page count", "[asset][pages][cow]"
) {
    vw::content::page_pool pool;
    vw::content::voxel_content source{pool, 8, 8, 8};
    source.fill(voxel{color_id{7}, material_id{1}});
    source.set_voxel(0, 0, 0, voxel{color_id{8}, material_id{2}});
    source.set_state(0, 0, 0, voxel_state{9});
    source.prepare_read();
    std::vector<vw::content::voxel_content> versions;
    versions.reserve(25);
    const auto* material_address = page_identity(source.read_material_page(0, 0, 0));
    const auto* state_address    = page_identity(source.read_state_page(0, 0, 0));
    const auto material_arena    = source.memory().material_backing_identity;
    for (uint8 version = 0; version < 25; ++version) {
        versions.push_back(source.fork_shared());
        auto& target = versions.back();
        target.set_voxel(
            0,
            0,
            0,
            voxel{
                color_id{static_cast<uint8>(20 + version)},
                material_id{static_cast<uint8>(30 + version)}
            }
        );
        target.set_state(0, 0, 0, voxel_state{static_cast<uint8>(40 + version)});
        target.prepare_read();
        REQUIRE(target.copy_counts().color == 1);
        REQUIRE(target.copy_counts().material_id == 1);
        REQUIRE(target.copy_counts().state == 1);
        REQUIRE(target.memory().material_backing_identity == material_arena);
        REQUIRE(page_identity(source.read_material_page(0, 0, 0)) == material_address);
        REQUIRE(page_identity(source.read_state_page(0, 0, 0)) == state_address);
    }
    REQUIRE(pool.allocated_count() == 26);
    for (uint8 version = 0; version < 25; ++version) {
        const auto& target = versions[version];
        REQUIRE(target.get_color(0, 0, 0) == color_id{static_cast<uint8>(20 + version)});
        REQUIRE(target.get_material(0, 0, 0) == material_id{static_cast<uint8>(30 + version)});
        REQUIRE(target.get_state(0, 0, 0) == voxel_state{static_cast<uint8>(40 + version)});
    }
    REQUIRE(source.get_color(0, 0, 0) == color_id{8});
    REQUIRE(source.get_material(0, 0, 0) == material_id{2});
    REQUIRE(source.get_state(0, 0, 0) == voxel_state{9});
    versions.clear();
    REQUIRE(pool.allocated_count() == 1);
}

TEST_CASE(
    "forking makes source and later generations detach symmetrically", "[asset][pages][cow]"
) {
    vw::content::page_pool pool;
    vw::content::voxel_content source{pool, 8, 8, 8};
    source.fill(voxel{color_id{7}, material_id{1}});
    source.set_voxel(0, 0, 0, voxel{color_id{8}, material_id{2}});
    source.set_state(0, 0, 0, voxel_state{9});
    source.prepare_read();
    auto first                 = source.fork_shared();
    const auto* first_color    = page_identity(first.read_color_page(0, 0, 0));
    const auto* first_material = page_identity(first.read_material_page(0, 0, 0));
    const auto* first_state    = page_identity(first.read_state_page(0, 0, 0));
    source.set_voxel(0, 0, 0, voxel{color_id{10}, material_id{3}});
    source.set_state(0, 0, 0, voxel_state{11});
    REQUIRE(first.get_color(0, 0, 0) == color_id{8});
    REQUIRE(first.get_material(0, 0, 0) == material_id{2});
    REQUIRE(first.get_state(0, 0, 0) == voxel_state{9});
    REQUIRE(page_identity(first.read_color_page(0, 0, 0)) == first_color);
    REQUIRE(page_identity(first.read_material_page(0, 0, 0)) == first_material);
    REQUIRE(page_identity(first.read_state_page(0, 0, 0)) == first_state);
    REQUIRE(source.copy_counts().color == 1);
    REQUIRE(source.copy_counts().material_id == 1);
    REQUIRE(source.copy_counts().state == 1);
    source.prepare_read();
    const auto* second_color    = page_identity(source.read_color_page(0, 0, 0));
    const auto* second_material = page_identity(source.read_material_page(0, 0, 0));
    const auto* second_state    = page_identity(source.read_state_page(0, 0, 0));
    auto second                 = source.fork_shared();
    REQUIRE(page_identity(second.read_color_page(0, 0, 0)) == second_color);
    REQUIRE(page_identity(second.read_material_page(0, 0, 0)) == second_material);
    REQUIRE(page_identity(second.read_state_page(0, 0, 0)) == second_state);
    source.set_voxel(0, 0, 0, voxel{color_id{12}, material_id{4}});
    source.set_state(0, 0, 0, voxel_state{13});
    REQUIRE(second.get_color(0, 0, 0) == color_id{10});
    REQUIRE(second.get_material(0, 0, 0) == material_id{3});
    REQUIRE(second.get_state(0, 0, 0) == voxel_state{11});
    REQUIRE(source.copy_counts().color == 2);
    REQUIRE(source.copy_counts().material_id == 2);
    REQUIRE(source.copy_counts().state == 2);
    REQUIRE(page_identity(source.read_color_page(0, 0, 0)) != second_color);
    REQUIRE(page_identity(source.read_material_page(0, 0, 0)) != second_material);
    REQUIRE(page_identity(source.read_state_page(0, 0, 0)) != second_state);
    first.set_voxel(0, 0, 0, voxel{color_id{14}, material_id{5}});
    first.set_state(0, 0, 0, voxel_state{15});
    REQUIRE(source.get_color(0, 0, 0) == color_id{12});
    REQUIRE(second.get_color(0, 0, 0) == color_id{10});
    REQUIRE(first.copy_counts().color == 1);
    REQUIRE(first.copy_counts().material_id == 1);
    REQUIRE(first.copy_counts().state == 1);
}
TEST_CASE(
    "partial draft pages compact their logical channels and pad dense rows with air",
    "[model][draft][pages]"
) {
    const auto solid = voxel{color_id{8}, material_id{5}};
    auto draft       = vw::content::model_draft::create({9, 2, 2}).value();
    REQUIRE(draft.fill(solid));
    for (int32 z = 0; z < 2; ++z)
        for (int32 y = 0; y < 2; ++y)
            REQUIRE(draft.set_state({8, y, z}, voxel_state{13}));
    draft.compact_pages();
    const auto uniform = draft.read().page_at({1, 0, 0});
    REQUIRE(uniform.states.is_uniform());
    REQUIRE(uniform.states.uniform == voxel_state{13});
    REQUIRE(draft.set_voxel({8, 1, 1}, {}));
    const auto mixed = draft.read().page_at({1, 0, 0});
    REQUIRE(mixed.extent == vec3i{1, 2, 2});
    REQUIRE_FALSE(mixed.colors.is_uniform());
    REQUIRE_FALSE(mixed.materials.is_uniform());
    REQUIRE_FALSE(mixed.states.is_uniform());
    for (const auto offset : {1U, 16U, 128U, 511U}) {
        REQUIRE(mixed.colors.dense[offset] == color_id{});
        REQUIRE(mixed.materials.dense[offset] == material_id{});
        REQUIRE(mixed.states.dense[offset] == voxel_state{});
    }
    auto copy = vw::content::copy_draft(draft.read()).value();
    REQUIRE(draft.set_voxel({8, 1, 1}, solid));
    REQUIRE(copy.read().voxel_at({8, 1, 1}).is_empty());
    REQUIRE(copy.read().state_at({8, 0, 0}) == voxel_state{13});
}
