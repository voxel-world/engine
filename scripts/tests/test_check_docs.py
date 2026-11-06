import contextlib
import importlib.util
import io
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("check_docs", Path(__file__).resolve().parents[1] / "check_docs.py")
checker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(checker)


class DocumentChecks(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    def test_unicode_duplicate_and_encoded_anchor(self):
        self.write("target.md", "# Мир\n# Мир\n# `Code` &amp; данные\n")
        self.write("entry.md", "[first](target.md#%D0%BC%D0%B8%D1%80) [next](target.md#мир-1) [code](target.md#code--данные)")
        report = checker.validate(self.root, ["entry.md"])
        self.assertEqual(report["references"], 3)
        self.assertEqual(report["errors"], [])

    def test_fences_do_not_create_anchors_or_broken_links(self):
        self.write("entry.md", "# Real\n```markdown\n# Fake\n[bad](missing.md)\n```\n[bad](#fake)\n")
        report = checker.validate(self.root, ["entry.md"])
        self.assertEqual(len(report["errors"]), 1)
        self.assertEqual(report["errors"][0]["reason"], "missing anchor")

    def test_missing_target_and_root_relative_reference(self):
        self.write("docs/actual.md", "# Present\n")
        self.write("nested/entry.md", "`docs/actual.md` [bad](gone.md)\n[web](https://example.invalid/a.md)")
        report = checker.validate(self.root, ["nested/entry.md"])
        self.assertEqual(report["references"], 2)
        self.assertEqual(len(report["errors"]), 1)
        self.assertEqual(report["errors"][0]["target"], "gone.md")

    def test_markdown_is_relative_but_code_paths_are_repo_relative(self):
        self.write("docs/actual.md", "# Present\n")
        self.write("nested/entry.md", "[bad](docs/actual.md) `docs/actual.md`")
        report = checker.validate(self.root, ["nested/entry.md"])
        self.assertEqual(report["references"], 2)
        self.assertEqual(len(report["errors"]), 1)
        self.assertEqual(report["errors"][0]["target"], "docs/actual.md")

    def test_space_path_and_directory_are_valid(self):
        self.write("folder/space name.md", "# Heading\n")
        self.write("entry.md", "[a](<folder/space name.md>) [b](folder/)")
        self.assertEqual(checker.validate(self.root, ["entry.md"])["errors"], [])

    def test_reference_style_missing_target_is_rejected(self):
        self.write("entry.md", "[broken][missing]\n\n[missing]: absent.md\n")
        report = checker.validate(self.root, ["entry.md"])
        self.assertEqual(report["references"], 1)
        self.assertEqual(report["errors"][0]["reason"], "missing target")

    def test_reference_styles_are_resolved_without_code_false_positives(self):
        self.write("target.md", "# Valid\n")
        self.write("entry.md", "[Label][]\n[short]\n`[bad][unknown]`\n\n[label]: target.md#valid\n[SHORT]: target.md\n")
        report = checker.validate(self.root, ["entry.md"])
        self.assertEqual(report["references"], 2)
        self.assertEqual(report["errors"], [])

    def test_unknown_explicit_reference_is_rejected(self):
        self.write("entry.md", "[shown][unknown]")
        report = checker.validate(self.root, ["entry.md"])
        self.assertEqual(report["errors"][0]["reason"], "undefined reference")

    def test_missing_selected_input_is_failure(self):
        report = checker.validate(self.root, ["absent.md"])
        self.assertEqual(report["files"], 0)
        self.assertEqual(len(report["errors"]), 1)

    def test_metadata_and_local_reference(self):
        self.write(".agents/skills/good/SKILL.md", "---\nname: good\ndescription: Exact trigger.\n---\n[route](references/topic.md)\n")
        self.write(".agents/skills/good/references/topic.md", "# Topic\n")
        self.write(".agents/skills/wrong/SKILL.md", "---\nname: other\n---\n")
        report = checker.validate(self.root, [".agents/skills"], skills=True)
        self.assertEqual(len(report["errors"]), 2)
        self.assertEqual(report["skills"], ["good", "other"])

    def test_command_reports_nonzero_for_bad_documents(self):
        self.write("entry.md", "[broken](missing.md)")
        report = self.root / "report.json"
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            code = checker.main(["--root", str(self.root), "--paths", "entry.md", "--out", str(report)])
        self.assertIn("missing target", output.getvalue())
        self.assertEqual(code, 1)
        self.assertIn("missing target", report.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
