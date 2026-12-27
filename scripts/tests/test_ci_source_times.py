import contextlib
import importlib.util
import io
import os
from pathlib import Path
import subprocess
import tempfile
import time
import unittest

spec = importlib.util.spec_from_file_location(
    "ci_source_times", Path(__file__).resolve().parents[1] / "ci_source_times.py")
times = importlib.util.module_from_spec(spec)
spec.loader.exec_module(times)


def run_git(repo, *args):
    subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True)


class SourceTimes(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.repo = self.root / "src"
        self.repo.mkdir()
        run_git(self.repo, "init", "-q", "-b", "main")
        run_git(self.repo, "config", "user.email", "ci@example.invalid")
        run_git(self.repo, "config", "user.name", "ci")
        run_git(self.repo, "config", "core.autocrlf", "false")
        self.build = self.root / "build"

    def write(self, name, text):
        path = self.repo / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def commit(self, message):
        run_git(self.repo, "add", "-A")
        run_git(self.repo, "commit", "-q", "-m", message)

    def stamp(self):
        times.write_stamp(self.build, [(".", self.repo)])

    def restore(self):
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            code = times.restore(self.build, [(".", self.repo)])
        self.assertEqual(0, code)
        return output.getvalue()

    def fresh(self, name):
        return os.stat(self.repo / name).st_mtime > time.time() - 3600

    def settled(self, name):
        return os.stat(self.repo / name).st_mtime == times.SETTLED_TIME

    def test_without_a_cache_nothing_is_touched(self):
        self.write("a.cpp", "a")
        self.commit("one")
        self.assertIn("no build cache", self.restore())
        self.assertTrue(self.fresh("a.cpp"))

    def test_unchanged_sources_settle_and_an_edited_one_stays_fresh(self):
        self.write("engine/a.cpp", "a")
        self.write("engine/b.cppm", "b")
        self.write("CMakeLists.txt", "c")
        self.commit("one")
        self.stamp()
        self.write("engine/a.cpp", "a2")
        self.commit("two")
        report = self.restore()
        self.assertTrue(self.settled("engine/b.cppm"))
        self.assertTrue(self.settled("CMakeLists.txt"))
        self.assertTrue(self.fresh("engine/a.cpp"))
        self.assertIn("2 files settled, 1 changed", report)

    def test_added_renamed_and_deleted_files_count_as_changed(self):
        self.write("old.cpp", "o")
        self.write("gone.cpp", "g")
        self.write("kept.cpp", "k")
        self.commit("one")
        self.stamp()
        run_git(self.repo, "mv", "old.cpp", "new.cpp")
        run_git(self.repo, "rm", "-q", "gone.cpp")
        self.write("added.cppm", "n")
        self.commit("two")
        report = self.restore()
        self.assertTrue(self.fresh("new.cpp"))
        self.assertTrue(self.fresh("added.cppm"))
        self.assertTrue(self.settled("kept.cpp"))
        self.assertIn("1 files settled, 4 changed", report)

    def test_a_changed_build_script_stays_fresh(self):
        self.write("CMakeLists.txt", "c")
        self.write("a.cpp", "a")
        self.commit("one")
        self.stamp()
        self.write("CMakeLists.txt", "c2")
        self.commit("two")
        self.restore()
        self.assertTrue(self.fresh("CMakeLists.txt"))
        self.assertTrue(self.settled("a.cpp"))

    def test_an_unreachable_cache_commit_leaves_checkout_times(self):
        self.write("a.cpp", "a")
        self.commit("one")
        self.build.mkdir()
        (self.build / times.STAMP_NAME).write_text(". " + "1" * 40 + "\n", encoding="utf-8")
        self.assertIn("unreachable", self.restore())
        self.assertTrue(self.fresh("a.cpp"))

    def test_the_same_commit_settles_everything(self):
        self.write("a.cpp", "a")
        self.write("b.cpp", "b")
        self.commit("one")
        self.stamp()
        self.assertIn("2 files settled, 0 changed", self.restore())
        self.assertTrue(self.settled("a.cpp"))

    def test_a_directory_outside_git_is_skipped_on_stamp_and_restore(self):
        self.write("a.cpp", "a")
        self.commit("one")
        plain = self.root / "plain"
        plain.mkdir()
        times.write_stamp(self.build, [(".", self.repo), ("plain", plain)])
        stamp = (self.build / times.STAMP_NAME).read_text(encoding="utf-8")
        self.assertNotIn("plain", stamp)
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            times.restore(self.build, [(".", self.repo), ("plain", plain)])
        self.assertIn("plain: not a git checkout", output.getvalue())
        self.assertTrue(self.settled("a.cpp"))

    def test_a_repo_missing_from_the_stamp_keeps_checkout_times(self):
        self.write("a.cpp", "a")
        self.commit("one")
        self.build.mkdir()
        (self.build / times.STAMP_NAME).write_text("vcpkg " + "1" * 40 + "\n", encoding="utf-8")
        self.assertIn("not in the cache stamp", self.restore())
        self.assertTrue(self.fresh("a.cpp"))


if __name__ == "__main__":
    unittest.main()
