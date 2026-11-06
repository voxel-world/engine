import argparse
import html
import json
from pathlib import Path
import re
import sys
from urllib.parse import unquote, urlsplit


def prose_lines(text):
    fence = None
    for number, line in enumerate(text.splitlines(), 1):
        marker = re.match(r"^\s*(`{3,}|~{3,})", line)
        if marker:
            token = marker.group(1)
            if fence is None:
                fence = (token[0], len(token))
            elif token[0] == fence[0] and len(token) >= fence[1]:
                fence = None
            continue
        if fence is None:
            yield number, line


def heading_anchors(text):
    counts = {}
    result = set()
    for _, line in prose_lines(text):
        heading = re.match(r"^ {0,3}#{1,6}\s+(.+?)\s*#*\s*$", line)
        if not heading:
            continue
        title = html.unescape(re.sub(r"<[^>]+>", "", heading.group(1)))
        slug = re.sub(r"[^\w\s-]", "", title.lower())
        slug = re.sub(r"\s", "-", slug.strip())
        occurrence = counts.get(slug, 0)
        counts[slug] = occurrence + 1
        result.add(f"{slug}-{occurrence}" if occurrence else slug)
    return result


def document_paths(root, selected):
    found = set()
    errors = []
    for name in selected:
        path = root / name
        if not path.exists():
            errors.append({"path": name, "reason": "input does not exist"})
        elif path.is_dir():
            found.update(path.rglob("*.md"))
        elif path.suffix == ".md":
            found.add(path)
        else:
            errors.append({"path": name, "reason": "expected Markdown file or directory"})
    return sorted(found), errors


def reference_definitions(lines):
    result = {}
    for _, line in lines:
        found = re.match(r"^ {0,3}\[([^\]]+)\]:\s*(<[^>]+>|[^\s]+)", line)
        if found:
            label = " ".join(found.group(1).split()).casefold()
            result.setdefault(label, found.group(2).strip("<>"))
    return result


def references(line, definitions):
    result = []
    if re.match(r"^ {0,3}\[[^\]]+\]:", line):
        return result
    markdown = re.sub(r"`+[^`]*`+", " ", line)
    inline = r"!?\[[^\]]*\]\(\s*(<[^>]+>|[^\s)]+)(?:\s+[^)]*)?\)"
    for found in re.finditer(inline, markdown):
        result.append((found.group(1).strip("<>"), "markdown"))
    markdown = re.sub(inline, " ", markdown)
    full = r"!?\[([^\]]+)\]\[([^\]]*)\]"
    for found in re.finditer(full, markdown):
        label = " ".join((found.group(2) or found.group(1)).split()).casefold()
        result.append((definitions[label], "markdown") if label in definitions else (label, "undefined"))
    markdown = re.sub(full, " ", markdown)
    for found in re.finditer(r"!?\[([^\]]+)\](?![([])", markdown):
        label = " ".join(found.group(1).split()).casefold()
        if label in definitions:
            result.append((definitions[label], "markdown"))
    for found in re.finditer(r"`((?:docs/|\.agents/|references/)[^`\s]+\.md(?:#[^`\s]+)?)`", line):
        result.append((found.group(1), "code"))
    return list(dict.fromkeys(result))


def validate(root, selected, skills=False):
    root = Path(root).resolve()
    paths, errors = document_paths(root, selected)
    checked = 0
    anchor_cache = {}
    for path in paths:
        text = path.read_text(encoding="utf-8-sig")
        lines = list(prose_lines(text))
        definitions = reference_definitions(lines)
        for number, line in lines:
            for raw, kind in references(line, definitions):
                if kind == "undefined":
                    errors.append({"path": str(path.relative_to(root)), "line": number, "target": raw, "reason": "undefined reference"})
                    continue
                if any(token in raw for token in ("<", ">", "{{", "${")):
                    continue
                parsed = urlsplit(raw)
                if parsed.scheme or parsed.netloc:
                    continue
                relative = unquote(parsed.path)
                target = root / relative if kind == "code" and relative.startswith(("docs/", ".agents/")) else path.parent / relative
                target = target.resolve() if relative else path
                checked += 1
                reason = None
                if not target.exists():
                    reason = "missing target"
                elif parsed.fragment and target.suffix == ".md":
                    if target not in anchor_cache:
                        anchor_cache[target] = heading_anchors(target.read_text(encoding="utf-8-sig"))
                    if unquote(parsed.fragment) not in anchor_cache[target]:
                        reason = "missing anchor"
                if reason:
                    errors.append({"path": str(path.relative_to(root)), "line": number, "target": raw, "reason": reason})
    names = []
    if skills:
        directory = root / ".agents/skills"
        for folder in sorted(directory.iterdir()) if directory.is_dir() else []:
            if not folder.is_dir():
                continue
            path = folder / "SKILL.md"
            if not path.is_file():
                errors.append({"path": str(folder.relative_to(root)), "reason": "missing SKILL.md"})
                continue
            text = path.read_text(encoding="utf-8-sig")
            front = re.match(r"\A---\r?\n(.*?)\r?\n---(?:\r?\n|$)", text, re.S)
            fields = dict(re.findall(r"^([a-z_]+):\s*(.+)$", front.group(1), re.M)) if front else {}
            name = fields.get("name", "").strip("\"'")
            description = fields.get("description", "").strip("\"'")
            if name != folder.name or not re.fullmatch(r"[a-z0-9]+(?:-[a-z0-9]+)*", name):
                errors.append({"path": str(path.relative_to(root)), "reason": "name does not match skill directory"})
            if not description:
                errors.append({"path": str(path.relative_to(root)), "reason": "missing description"})
            if name in names:
                errors.append({"path": str(path.relative_to(root)), "reason": "duplicate skill name"})
            names.append(name)
    return {"files": len(paths), "references": checked, "skills": names, "errors": errors}


def main(argv=None):
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--paths", nargs="+", default=["AGENTS.md", "docs", ".agents/skills"])
    parser.add_argument("--skills", action="store_true")
    parser.add_argument("--out", type=Path)
    options = parser.parse_args(argv)
    try:
        report = validate(options.root, options.paths, options.skills)
        code = 1 if report["errors"] else 0
    except (OSError, UnicodeError, ValueError) as error:
        report = {"errors": [{"reason": str(error)}]}
        code = 2
    payload = json.dumps(report, ensure_ascii=False, indent=2)
    if options.out:
        options.out.parent.mkdir(parents=True, exist_ok=True)
        options.out.write_text(payload + "\n", encoding="utf-8")
    print(payload)
    return code


if __name__ == "__main__":
    sys.exit(main())
