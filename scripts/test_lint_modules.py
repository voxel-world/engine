import unittest

from lint_modules import dependency_violations


class DependencyBoundaries(unittest.TestCase):
    def test_shared_libraries_reject_client_dependencies(self):
        for library in ("core", "world", "game"):
            for module in ("vw.gfx", "vw.gfx.window", "vw.game.client", "vulkan"):
                with self.subTest(library=library, module=module):
                    self.assertTrue(dependency_violations(
                        "engine/%s/src/unit.cppm" % library,
                        "export module vw.%s:unit;\nexport import %s;" % (library, module)))

    def test_client_partition_import_is_rejected(self):
        for module in ("vw.gfx:ui.canvas", "vw.gfx.window:input", "vw.game.client:hud", ":client.hud"):
            with self.subTest(module=module):
                self.assertTrue(dependency_violations(
                    "engine/game/src/unit.cppm", "import %s;" % module))

    def test_shared_dependencies_are_allowed(self):
        self.assertEqual([], dependency_violations(
            "engine/game/src/unit.cppm",
            "import std;\nimport vw.core;\nimport vw.world.content;\nimport vw.world;\nimport :control;"))

    def test_game_client_can_use_game_and_graphics(self):
        self.assertEqual([], dependency_violations(
            "engine/game/src/client/input/mapper.cppm",
            "import vw.game;\nimport vw.gfx;\nimport vw.gfx.window;"))

    def test_sibling_of_client_is_still_common_game(self):
        self.assertTrue(dependency_violations(
            "engine/game/src/client_state/unit.cppm", "import vw.gfx;"))

    def test_core_cannot_depend_on_world_or_game(self):
        for module in ("vw.world", "vw.world.content", "vw.world.runtime", "vw.game"):
            with self.subTest(module=module):
                self.assertTrue(dependency_violations(
                    "engine/core/src/net/http/server.cpp", "import %s;" % module))

    def test_core_net_can_use_infrastructure(self):
        self.assertEqual([], dependency_violations(
            "engine/core/src/net/http/server.cpp",
            "import std;\nimport vw.core;\nimport :socket;"))

    def test_world_cannot_depend_on_game(self):
        self.assertTrue(dependency_violations(
            "engine/world/src/systems/unit.cppm", "import vw.game;"))

    def test_content_cannot_depend_on_simulation(self):
        for directory in ("voxel", "model", "animation", "content"):
            for module in ("vw.world", "vw.world.runtime", ":ecs", ":systems.model"):
                with self.subTest(directory=directory, module=module):
                    self.assertTrue(dependency_violations(
                        "engine/world/src/%s/unit.cppm" % directory, "import %s;" % module))

    def test_content_cannot_use_ecs_types(self):
        for code in ("namespace vw::ecs {}", "namespace ecs {}", "ecs::entity owner;",
                     "vw::ecs::world* owner;"):
            with self.subTest(code=code):
                self.assertTrue(dependency_violations("engine/world/src/model/unit.cppm", code))

    def test_content_primary_interface_cannot_import_simulation(self):
        self.assertTrue(dependency_violations(
            "engine/world/src/content.cppm", "export module vw.world.content;\nimport vw.world;"))

    def test_content_can_use_core_and_other_content_partitions(self):
        self.assertEqual([], dependency_violations(
            "engine/world/src/animation/unit.cppm",
            "import std;\nimport vw.core;\nimport :model;\nimport :animation.clip;"))

    def test_physics_is_independent_of_world_systems(self):
        for module in ("vw.world", ":ecs", ":components", ":systems.physics", "vw.world.runtime"):
            with self.subTest(module=module):
                self.assertTrue(dependency_violations(
                    "engine/world/src/physics/solver/solver.cppm", "import %s;" % module))

    def test_physics_can_import_content_and_its_own_partitions(self):
        self.assertEqual([], dependency_violations(
            "engine/world/src/physics/solver/solver.cppm",
            "import std;\nimport vw.core;\nimport vw.world.content;\n"
            "export import :physics;\nimport :physics.space;"))

    def test_import_mentions_in_strings_and_comments_are_ignored(self):
        self.assertEqual([], dependency_violations(
            "engine/game/src/unit.cppm",
            'const auto text = "import vw.gfx;";\n' + "/" + "/ import vw.game.client;\n"))


if __name__ == "__main__":
    unittest.main()
