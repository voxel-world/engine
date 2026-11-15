#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;
using namespace vw::content;

struct anim_test_fixture {
    world w;

    registry& reg                     = w.registry();
    animation_clip_registry& clip_reg = w.resource<animation_clip_registry>();
    animation_system& anim_sys        = w.system<animation_system>();
    hierarchy_system& hierarchy_sys   = w.system<hierarchy_system>();
    transform_system& transform_sys   = w.system<transform_system>();

    auto create_root() -> entity {
        auto ent = reg.create();
        reg.add(ent, hierarchy_component{});
        w.modify(ent).with<transform_component>();
        w.modify(ent).with<animation_player_component>();
        return ent;
    }

    auto create_child(
        entity parent, const std::string& target_name
    ) -> entity {
        auto ent = reg.create();
        reg.add(ent, hierarchy_component{});
        w.modify(ent).with<transform_component>();
        reg.add(ent, animation_target_component{});
        hierarchy_sys.set_parent(ent, parent);
        w.edit<ecs::animation_target_component>(ent).name = target_name;
        return ent;
    }

    auto make_clip(
        const std::string& name, const std::vector<std::string>& targets
    ) -> std::shared_ptr<animation_clip> {
        auto clip = clip_reg.create(name);
        for (const auto& target : targets) {
            animation_track track(target, 60.0f);
            auto pos_ch = make_animation_channel<animation_property::position>();
            pos_ch.add({0.0f, vec3f{0.0f, 0.0f, 0.0f}});
            pos_ch.add({1.0f, vec3f{0.0f, 1.0f, 0.0f}});
            track.add<animation_property::position>(std::move(pos_ch));
            clip->add_track(std::move(track));
        }
        return clip;
    }
};

TEST_CASE(
    "animation_layer is_active", "[animation_layer]"
) {
    animation_layer layer;
    REQUIRE_FALSE(layer.is_active());

    layer.state = vw::content::animation_state::playing;
    REQUIRE(layer.is_active());

    layer.state = vw::content::animation_state::paused;
    REQUIRE_FALSE(layer.is_active());

    layer.state       = vw::content::animation_state::stopped;
    layer.fade_is_out = true;
    REQUIRE(layer.is_active());
}

TEST_CASE(
    "animation_layer affects_target", "[animation_layer]"
) {
    animation_layer layer;
    layer.mask.insert("arm_l");
    layer.mask.insert("arm_r");

    REQUIRE(layer.affects_target("arm_l"));
    REQUIRE(layer.affects_target("arm_r"));
    REQUIRE_FALSE(layer.affects_target("leg_l"));
}

TEST_CASE(
    "animation_player_component layer management", "[animation_layer]"
) {
    anim_test_fixture f;
    auto root = f.create_root();

    auto& comp = f.reg.get<animation_player_component>(root);
    REQUIRE(comp.layer_count() == 0);

    auto& modifier = f.w.edit<ecs::animation_player_component>(root);
    modifier.layer(0);
    REQUIRE(comp.layer_count() == 1);

    modifier.layer(2);
    REQUIRE(comp.layer_count() == 3);
}

TEST_CASE(
    "single layer plays animation", "[animation_layer]"
) {
    anim_test_fixture f;
    auto root  = f.create_root();
    auto child = f.create_child(root, "body");

    auto clip = f.make_clip("walk", {"body"});

    auto& layer = f.w.edit<ecs::animation_player_component>(root).layer(0);
    f.anim_sys.blend_to(root, 0, clip);
    layer.loop_mode = animation_loop_mode::loop;
    layer.play();

    f.anim_sys.set_target_fps(60.0f);

    for (int i = 0; i < 30; ++i) {
        f.anim_sys.update(1.0f / 60.0f);
    }

    auto& transform_comp = f.reg.get<transform_component>(child);
    auto pos             = transform_comp.get_position();
    REQUIRE(pos.y > 0.0f);
}

TEST_CASE(
    "a track added to a playing clip moves its target", "[animation_layer]"
) {
    anim_test_fixture f;
    auto root = f.create_root();
    auto body = f.create_child(root, "body");
    auto head = f.create_child(root, "head");

    auto clip = f.make_clip("walk", {"body"});

    auto& layer = f.w.edit<ecs::animation_player_component>(root).layer(0);
    f.anim_sys.blend_to(root, 0, clip);
    layer.loop_mode = animation_loop_mode::loop;
    layer.play();
    f.anim_sys.set_target_fps(60.0f);

    for (int32 i = 0; i < 10; ++i) {
        f.anim_sys.update(1.0f / 60.0f);
    }
    REQUIRE(f.reg.get<transform_component>(body).get_position().y > 0.0f);
    REQUIRE(f.reg.get<transform_component>(head).get_position().y == 0.0f);

    animation_track track("head", 60.0f);
    auto rise = make_animation_channel<animation_property::position>();
    rise.add({0.0f, vec3f{0.0f, 2.0f, 0.0f}});
    rise.add({1.0f, vec3f{0.0f, 2.0f, 0.0f}});
    track.add<animation_property::position>(std::move(rise));
    clip->add_track(std::move(track));

    for (int32 i = 0; i < 10; ++i) {
        f.anim_sys.update(1.0f / 60.0f);
    }
    REQUIRE(f.reg.get<transform_component>(head).get_position().y == 2.0f);

    clip->remove_track("head");
    clip->remove_track("body");
    for (int32 i = 0; i < 10; ++i) {
        f.anim_sys.update(1.0f / 60.0f);
    }
}

TEST_CASE(
    "auto mask computed from clip", "[animation_layer]"
) {
    anim_test_fixture f;
    auto root = f.create_root();

    auto clip = f.make_clip("attack", {"arm_l", "arm_r", "torso"});

    auto& layer = f.w.edit<ecs::animation_player_component>(root).layer(0);
    f.anim_sys.blend_to(root, 0, clip);

    auto& comp       = f.reg.get<animation_player_component>(root);
    const auto& mask = comp.layer(0).mask;
    REQUIRE(mask.size() == 3);
    REQUIRE(mask.contains("arm_l"));
    REQUIRE(mask.contains("arm_r"));
    REQUIRE(mask.contains("torso"));
}

TEST_CASE(
    "two layers override targets", "[animation_layer]"
) {
    anim_test_fixture f;
    auto root = f.create_root();
    auto leg  = f.create_child(root, "leg");
    auto arm  = f.create_child(root, "arm");

    auto walk_clip = f.clip_reg.create("walk");
    {
        animation_track leg_track("leg", 60.0f);
        auto pos_ch = make_animation_channel<animation_property::position>();
        pos_ch.add({0.0f, vec3f{0.0f, 0.0f, 0.0f}});
        pos_ch.add({1.0f, vec3f{0.0f, 1.0f, 0.0f}});
        leg_track.add<animation_property::position>(std::move(pos_ch));
        walk_clip->add_track(std::move(leg_track));

        animation_track arm_track("arm", 60.0f);
        auto arm_pos_ch = make_animation_channel<animation_property::position>();
        arm_pos_ch.add({0.0f, vec3f{0.0f, 0.0f, 0.0f}});
        arm_pos_ch.add({1.0f, vec3f{0.0f, 0.5f, 0.0f}});
        arm_track.add<animation_property::position>(std::move(arm_pos_ch));
        walk_clip->add_track(std::move(arm_track));
    }

    auto attack_clip = f.clip_reg.create("attack");
    {
        animation_track arm_track("arm", 60.0f);
        auto pos_ch = make_animation_channel<animation_property::position>();
        pos_ch.add({0.0f, vec3f{0.0f, 0.0f, 0.0f}});
        pos_ch.add({1.0f, vec3f{1.0f, 0.0f, 0.0f}});
        arm_track.add<animation_property::position>(std::move(pos_ch));
        attack_clip->add_track(std::move(arm_track));
    }

    auto& player = f.w.edit<ecs::animation_player_component>(root);

    player.add_layer(1);
    f.anim_sys.blend_to(root, 0, walk_clip);
    player.layer(0).loop_mode = animation_loop_mode::loop;
    player.layer(0).play();

    f.anim_sys.blend_to(root, 1, attack_clip);
    player.layer(1).loop_mode = animation_loop_mode::once;
    player.layer(1).play();

    f.anim_sys.set_target_fps(60.0f);

    for (int i = 0; i < 30; ++i) {
        f.anim_sys.update(1.0f / 60.0f);
    }

    auto leg_pos = f.reg.get<transform_component>(leg).get_position();
    REQUIRE(leg_pos.y > 0.0f);

    auto arm_pos = f.reg.get<transform_component>(arm).get_position();
    REQUIRE(arm_pos.x > 0.0f);
}

namespace {

auto fired_names(
    const animation_events_component& comp
) -> std::vector<std::string> {
    std::vector<std::string> names;
    for (const auto& event : comp.fired) {
        names.push_back(event.name);
    }
    return names;
}

}  // namespace

TEST_CASE(
    "a fired event is handed out for exactly one tick", "[animation_layer][animation_events]"
) {
    anim_test_fixture f;
    auto root = f.create_root();
    f.create_child(root, "body");

    auto clip = f.make_clip("swing", {"body"});
    clip->set_events({{0.0F, "start", ""}, {0.5F, "half", "left"}, {1.0F, "end", ""}});

    auto& layer = f.w.edit<ecs::animation_player_component>(root).layer(0);
    f.anim_sys.blend_to(root, 0, clip);
    layer.loop_mode = animation_loop_mode::once;
    layer.play();
    f.anim_sys.set_target_fps(60.0f);

    const auto& comp = f.reg.get<animation_events_component>(root);

    f.anim_sys.update(1.0f / 60.0f);
    REQUIRE(comp.fired.size() == 1);
    REQUIRE(
        comp.fired.front() ==
        fired_animation_event{.layer = 0, .clip = "swing", .name = "start", .payload = ""}
    );

    f.anim_sys.update(1.0f / 60.0f);
    REQUIRE(comp.fired.empty());

    std::vector<std::string> later;
    std::string half_payload;
    for (int i = 0; i < 70; ++i) {
        f.anim_sys.update(1.0f / 60.0f);
        for (const auto& event : comp.fired) {
            later.push_back(event.name);
            if (event.name == "half") {
                half_payload = event.payload;
            }
        }
    }

    REQUIRE(later == std::vector<std::string>{"half", "end"});
    REQUIRE(half_payload == "left");
    REQUIRE_FALSE(f.reg.get<animation_player_component>(root).is_any_playing());
    REQUIRE(comp.fired.empty());
}

TEST_CASE(
    "a tick without an animation step still clears the events",
    "[animation_layer][animation_events]"
) {
    anim_test_fixture f;
    auto root = f.create_root();
    f.create_child(root, "body");

    auto clip = f.make_clip("swing", {"body"});
    clip->set_events({{0.0F, "start", ""}});

    auto& layer = f.w.edit<ecs::animation_player_component>(root).layer(0);
    f.anim_sys.blend_to(root, 0, clip);
    layer.loop_mode = animation_loop_mode::loop;
    layer.play();
    f.anim_sys.set_target_fps(30.0f);

    const auto& comp = f.reg.get<animation_events_component>(root);

    f.anim_sys.update(1.0f / 30.0f);
    REQUIRE(fired_names(comp) == std::vector<std::string>{"start"});

    f.anim_sys.update(1.0f / 120.0f);
    REQUIRE(comp.fired.empty());
}

TEST_CASE(
    "a clip fading out in a crossfade fires nothing", "[animation_layer][animation_events]"
) {
    anim_test_fixture f;
    auto root = f.create_root();
    f.create_child(root, "body");

    auto outgoing = f.make_clip("outgoing", {"body"});
    outgoing->set_events({{0.5F, "outgoing.half", ""}});
    auto incoming = f.make_clip("incoming", {"body"});
    incoming->set_events({{0.0F, "incoming.start", ""}});

    auto& layer = f.w.edit<ecs::animation_player_component>(root).layer(0);
    f.anim_sys.blend_to(root, 0, outgoing);
    layer.loop_mode = animation_loop_mode::loop;
    layer.play();
    f.anim_sys.set_target_fps(60.0f);

    const auto& comp = f.reg.get<animation_events_component>(root);
    for (int i = 0; i < 24; ++i) {
        f.anim_sys.update(1.0f / 60.0f);
        REQUIRE(comp.fired.empty());
    }

    transition crossfade;
    crossfade.duration = 0.5F;
    f.anim_sys.blend_to(root, 0, incoming, crossfade);

    std::vector<std::string> fired;
    for (int i = 0; i < 30; ++i) {
        f.anim_sys.update(1.0f / 60.0f);
        for (const auto& name : fired_names(comp)) {
            fired.push_back(name);
        }
    }

    REQUIRE(fired == std::vector<std::string>{"incoming.start"});
}

TEST_CASE(
    "animation keeps real time when a tick is longer than its step", "[animation_layer]"
) {
    anim_test_fixture f;
    auto root = f.create_root();
    f.create_child(root, "body");

    auto clip = f.make_clip("walk", {"body"});
    clip->add_track([] {
        animation_track track("tail", 60.0f);
        auto ch = make_animation_channel<animation_property::position>();
        ch.add({0.0f, vec3f{0.0f, 0.0f, 0.0f}});
        ch.add({4.0f, vec3f{0.0f, 0.0f, 0.0f}});
        track.add<animation_property::position>(std::move(ch));
        return track;
    }());

    auto& layer = f.w.edit<ecs::animation_player_component>(root).layer(0);
    f.anim_sys.blend_to(root, 0, clip);
    layer.loop_mode = animation_loop_mode::once;
    layer.play();

    for (int i = 0; i < 60; ++i) {
        f.anim_sys.update(1.0f / 60.0f);
    }

    const auto& comp = f.reg.get<animation_player_component>(root);
    REQUIRE(std::abs(comp.layer(0).time - 1.0f) < 0.01f);
}

TEST_CASE(
    "an adjustment lies on top of the pose and does not pile up", "[animation_layer][adjustment]"
) {
    anim_test_fixture f;
    auto root = f.create_root();
    auto body = f.create_child(root, "body");
    auto head = f.create_child(root, "head");

    transform head_rest;
    head_rest.set_position(vec3f{0.0f, 22.0f, 0.0f});
    f.w.edit<ecs::animation_target_component>(head).rest = head_rest;

    auto clip   = f.make_clip("walk", {"body"});
    auto& layer = f.w.edit<ecs::animation_player_component>(root).layer(0);
    f.anim_sys.blend_to(root, 0, clip);
    layer.loop_mode = animation_loop_mode::loop;
    layer.play();

    const quat quarter_turn{
        0.0f, std::sin(0.25f * 3.14159265f), 0.0f, std::cos(0.25f * 3.14159265f)
    };
    f.anim_sys.adjustment(body).rotation    = quarter_turn;
    f.anim_sys.adjustment(body).translation = {1.0f, 0.0f, 0.0f};
    f.anim_sys.adjustment(head).rotation    = quarter_turn;

    for (int i = 0; i < 30; ++i) {
        f.anim_sys.update(1.0f / 120.0f);
    }

    const auto& body_now = f.reg.get<transform_component>(body);
    REQUIRE(std::abs(std::abs(math::dot(body_now.get_rotation(), quarter_turn)) - 1.0f) < 1.0e-4f);
    REQUIRE(std::abs(body_now.get_position().x - 1.0f) < 1.0e-4f);
    REQUIRE(body_now.get_position().y > 0.0f);

    const auto& head_now = f.reg.get<transform_component>(head);
    REQUIRE(std::abs(std::abs(math::dot(head_now.get_rotation(), quarter_turn)) - 1.0f) < 1.0e-4f);
    REQUIRE(head_now.get_position().y == 22.0f);

    f.anim_sys.adjustment(head).rotation = quat{0.0f, 0.0f, 0.0f, 1.0f};
    f.anim_sys.update(1.0f / 120.0f);
    const auto& head_back = f.reg.get<transform_component>(head);
    REQUIRE(std::abs(std::abs(head_back.get_rotation().w) - 1.0f) < 1.0e-4f);
}

TEST_CASE(
    "is_any_playing reflects layer state", "[animation_layer]"
) {
    anim_test_fixture f;
    auto root = f.create_root();

    auto clip = f.make_clip("test", {"body"});

    auto& comp = f.reg.get<animation_player_component>(root);
    REQUIRE_FALSE(f.reg.get<animation_player_component>(root).is_any_playing());

    f.anim_sys.blend_to(root, 0, clip);
    f.w.edit<ecs::animation_player_component>(root).layer(0).play();
    REQUIRE(comp.is_any_playing());

    f.w.edit<ecs::animation_player_component>(root).layer(0).stop();
    REQUIRE_FALSE(f.reg.get<animation_player_component>(root).is_any_playing());
}
