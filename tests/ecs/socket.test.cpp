#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.ecs;
import vw.world;

using namespace vw;
using namespace vw::ecs;

TEST_CASE("socket_component default construction", "[socket]") {
    socket_component comp;
    REQUIRE(comp.get_sockets().empty());
}

TEST_CASE("socket_component construction with sockets", "[socket]") {
    socket_component comp({
        socket_point{"hand"},
        socket_point{"head"},
    });
    REQUIRE(comp.get_sockets().size() == 2);
}

TEST_CASE("socket_component find returns nullptr for empty", "[socket]") {
    socket_component comp;
    REQUIRE(comp.find("hand") == nullptr);
}

TEST_CASE("socket_component find returns socket_point", "[socket]") {
    socket_component comp({
        socket_point{"hand"},
        socket_point{"head"},
    });

    auto* hand = comp.find("hand");
    REQUIRE(hand != nullptr);
    REQUIRE(hand->name == "hand");

    auto* head = comp.find("head");
    REQUIRE(head != nullptr);
    REQUIRE(head->name == "head");

    REQUIRE(comp.find("foot") == nullptr);
}

TEST_CASE("socket_component is_occupied with empty socket", "[socket]") {
    socket_component comp({
        socket_point{"hand"},
    });

    REQUIRE_FALSE(comp.is_occupied("hand"));
    REQUIRE_FALSE(comp.is_occupied("nonexistent"));
}

TEST_CASE("socket_component is_occupied with attached entity", "[socket]") {
    entity child{0, 0};
    socket_component comp({
        socket_point{"hand", {}, {}, {1, 1, 1}, {{.item = child}}},
    });

    REQUIRE(comp.is_occupied("hand"));
}

TEST_CASE("socket_component get_sockets returns all sockets", "[socket]") {
    socket_component comp({
        socket_point{"a"},
        socket_point{"b"},
        socket_point{"c"},
    });

    REQUIRE(comp.get_sockets().size() == 3);
    REQUIRE(comp.get_sockets()[0].name == "a");
    REQUIRE(comp.get_sockets()[1].name == "b");
    REQUIRE(comp.get_sockets()[2].name == "c");
}

TEST_CASE("socket_point default attached is invalid", "[socket]") {
    socket_point sp{"test"};
    REQUIRE(sp.attached.empty());
}


struct socket_test_fixture {
    world w;

    registry& reg = w.registry();
    socket_system& socket_sys = w.system<socket_system>();
    hierarchy_system& hierarchy_sys = w.system<hierarchy_system>();
    transform_system& transform_sys = w.system<transform_system>();

    auto create_entity() -> entity {
        auto ent = reg.create();
        reg.add(ent, hierarchy_component{});
        reg.add(ent, transform_component{});
        return ent;
    }

    auto create_entity_with_socket(std::vector<socket_point> sockets) -> entity {
        auto ent = create_entity();
        reg.add(ent, socket_component{std::move(sockets)});
        return ent;
    }
};

TEST_CASE("socket_system attach sets parent and transform", "[socket_system]") {
    socket_test_fixture f;

    auto parent = f.create_entity_with_socket({
        socket_point{"hand"},
    });
    auto child = f.create_entity();

    f.socket_sys.modify(parent).attach("hand", child);

    auto& socket_comp = f.reg.get<socket_component>(parent);
    auto* hand = socket_comp.find("hand");
    REQUIRE(hand != nullptr);
    REQUIRE(hand->holds(child));

    auto& child_hierarchy = f.reg.get<hierarchy_component>(child);
    REQUIRE(child_hierarchy.has_parent());
    REQUIRE(child_hierarchy.get_parent() == parent);
}

TEST_CASE("socket_system holds several things in one socket", "[socket_system]") {
    socket_test_fixture f;

    auto parent = f.create_entity_with_socket({
        socket_point{"hand"},
    });
    auto child1 = f.create_entity();
    auto child2 = f.create_entity();

    f.socket_sys.modify(parent).attach("hand", child1);
    f.socket_sys.modify(parent).attach("hand", child2);

    f.socket_sys.modify(parent).attach("hand", child1);

    auto& socket_comp = f.reg.get<socket_component>(parent);
    const auto* hand  = socket_comp.find("hand");
    REQUIRE(hand->attached.size() == 2);
    REQUIRE(hand->holds(child1));
    REQUIRE(hand->holds(child2));

    f.socket_sys.modify(parent).detach("hand", child1);
    REQUIRE_FALSE(hand->holds(child1));
    REQUIRE(hand->holds(child2));
    REQUIRE_FALSE(f.reg.get<hierarchy_component>(child1).has_parent());
    REQUIRE(f.reg.get<hierarchy_component>(child2).has_parent());
}

// см. docs/ENGINE.md#сокеты
TEST_CASE("a thing keeps its own scale and offset inside the socket", "[socket_system]") {
    socket_test_fixture f;

    auto parent = f.create_entity_with_socket({
        socket_point{"hand", {10.0F, 0.0F, 0.0F}, {}, {0.5F, 0.5F, 0.5F}},
    });
    auto child = f.create_entity();
    f.transform_sys.modify(child)
        .set_position({2.0F, 0.0F, 0.0F})
        .set_scale({1.01F, 1.01F, 1.01F});

    f.socket_sys.modify(parent).attach("hand", child);
    const auto& placed = f.reg.get<transform_component>(child);
    REQUIRE(placed.get_position().x == Catch::Approx(11.0F));
    REQUIRE(placed.get_scale().x == Catch::Approx(0.505F));

    f.socket_sys.modify(parent).move_socket("hand", {.position = {0.0F, 4.0F, 0.0F}});
    REQUIRE(placed.get_position().x == Catch::Approx(2.0F));
    REQUIRE(placed.get_position().y == Catch::Approx(4.0F));
    REQUIRE(placed.get_scale().x == Catch::Approx(1.01F));
}

TEST_CASE("socket_system attach to nonexistent socket does nothing", "[socket_system]") {
    socket_test_fixture f;

    auto parent = f.create_entity_with_socket({
        socket_point{"hand"},
    });
    auto child = f.create_entity();

    f.socket_sys.modify(parent).attach("foot", child);

    auto& child_hierarchy = f.reg.get<hierarchy_component>(child);
    REQUIRE_FALSE(child_hierarchy.has_parent());
}

TEST_CASE("socket_system detach removes parent relationship", "[socket_system]") {
    socket_test_fixture f;

    auto parent = f.create_entity_with_socket({
        socket_point{"hand"},
    });
    auto child = f.create_entity();

    f.socket_sys.modify(parent).attach("hand", child);
    f.socket_sys.modify(parent).detach("hand");

    auto& socket_comp = f.reg.get<socket_component>(parent);
    REQUIRE_FALSE(socket_comp.is_occupied("hand"));

    auto& child_hierarchy = f.reg.get<hierarchy_component>(child);
    REQUIRE_FALSE(child_hierarchy.has_parent());
}

TEST_CASE("socket_system detach from empty socket does nothing", "[socket_system]") {
    socket_test_fixture f;

    auto parent = f.create_entity_with_socket({
        socket_point{"hand"},
    });

    REQUIRE_NOTHROW(f.socket_sys.modify(parent).detach("hand"));
}

TEST_CASE("socket_system add_socket adds new socket point", "[socket_system]") {
    socket_test_fixture f;

    auto ent = f.create_entity();
    f.reg.add(ent, socket_component{});

    f.socket_sys.modify(ent).add_socket("hand");

    auto& socket_comp = f.reg.get<socket_component>(ent);
    REQUIRE(socket_comp.get_sockets().size() == 1);
    REQUIRE(socket_comp.find("hand") != nullptr);
}

TEST_CASE("socket_system remove_socket removes socket point", "[socket_system]") {
    socket_test_fixture f;

    auto ent = f.create_entity_with_socket({
        socket_point{"hand"},
        socket_point{"head"},
    });

    f.socket_sys.modify(ent).remove_socket("hand");

    auto& socket_comp = f.reg.get<socket_component>(ent);
    REQUIRE(socket_comp.get_sockets().size() == 1);
    REQUIRE(socket_comp.find("hand") == nullptr);
    REQUIRE(socket_comp.find("head") != nullptr);
}

TEST_CASE("socket_system remove_socket detaches child first", "[socket_system]") {
    socket_test_fixture f;

    auto parent = f.create_entity_with_socket({
        socket_point{"hand"},
    });
    auto child = f.create_entity();

    f.socket_sys.modify(parent).attach("hand", child);
    f.socket_sys.modify(parent).remove_socket("hand");

    auto& socket_comp = f.reg.get<socket_component>(parent);
    REQUIRE(socket_comp.get_sockets().empty());

    auto& child_hierarchy = f.reg.get<hierarchy_component>(child);
    REQUIRE_FALSE(child_hierarchy.has_parent());
}

TEST_CASE("socket_system cleanup detaches all children", "[socket_system]") {
    socket_test_fixture f;

    auto parent = f.create_entity_with_socket({
        socket_point{"hand"},
        socket_point{"head"},
    });
    auto child1 = f.create_entity();
    auto child2 = f.create_entity();

    f.socket_sys.modify(parent).attach("hand", child1);
    f.socket_sys.modify(parent).attach("head", child2);

    f.socket_sys.cleanup(parent);

    auto& child1_hierarchy = f.reg.get<hierarchy_component>(child1);
    auto& child2_hierarchy = f.reg.get<hierarchy_component>(child2);
    REQUIRE_FALSE(child1_hierarchy.has_parent());
    REQUIRE_FALSE(child2_hierarchy.has_parent());
}

TEST_CASE("socket_system chaining multiple operations", "[socket_system]") {
    socket_test_fixture f;

    auto ent = f.create_entity();
    f.reg.add(ent, socket_component{});
    auto child = f.create_entity();

    f.socket_sys.modify(ent)
        .add_socket("hand")
        .attach("hand", child);

    auto& socket_comp = f.reg.get<socket_component>(ent);
    REQUIRE(socket_comp.find("hand")->holds(child));
}

// см. docs/ENGINE.md#сокеты
TEST_CASE("a placement undone and applied again is where it started", "[socket]") {
    const socket_placement placed{
        .position = {3.0F, -2.0F, 5.0F},
        .rotation = math::euler_to_quat({math::radians(90.0F), 0.0F, 0.0F}),
        .scale    = {0.99F, 0.99F, 0.99F},
    };
    const socket_placement whole = compose_placements(invert_placement(placed), placed);
    REQUIRE(whole.position.x == Catch::Approx(0.0F).margin(1.0e-4F));
    REQUIRE(whole.position.y == Catch::Approx(0.0F).margin(1.0e-4F));
    REQUIRE(whole.position.z == Catch::Approx(0.0F).margin(1.0e-4F));
    REQUIRE(whole.scale.x == Catch::Approx(1.0F));
    REQUIRE(std::abs(whole.rotation.w) == Catch::Approx(1.0F).margin(1.0e-4F));

    const socket_placement inner{.position = {1.0F, 0.0F, 0.0F}};
    const socket_placement far = compose_placements(placed, inner);
    REQUIRE(far.position.x == Catch::Approx(3.99F));
    const socket_placement back = compose_placements(invert_placement(placed), far);
    REQUIRE(back.position.x == Catch::Approx(1.0F).margin(1.0e-4F));
    REQUIRE(back.position.y == Catch::Approx(0.0F).margin(1.0e-4F));
}
