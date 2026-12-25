import argparse
import os
from pathlib import Path
import subprocess
import sys
import time

STAMP_NAME = ".vw-cache-commit"
SETTLED_TIME = 946684800


def git(repo, *args, check=True):
    result = subprocess.run(
        ["git", "-C", str(repo), *args],
        capture_output=True, text=True, encoding="utf-8", errors="replace")
    if check and result.returncode != 0:
        raise RuntimeError("git %s: %s" % (" ".join(args), result.stderr.strip()))
    return result


def head_commit(repo):
    return git(repo, "rev-parse", "HEAD").stdout.strip()


def tracked_files(repo):
    listed = git(repo, "ls-files", "-z").stdout
    return [name for name in listed.split("\0") if name]


def has_commit(repo, commit):
    return git(repo, "cat-file", "-e", commit + "^{commit}", check=False).returncode == 0


def reach_commit(repo, commit):
    if has_commit(repo, commit):
        return True
    git(repo, "fetch", "--no-tags", "--depth=1", "origin", commit, check=False)
    return has_commit(repo, commit)


def changed_files(repo, commit):
    listed = git(repo, "diff", "--name-only", "--no-renames", "-z", commit, "HEAD").stdout
    return {name for name in listed.split("\0") if name}


def read_stamp(build_dir):
    path = Path(build_dir) / STAMP_NAME
    if not path.is_file():
        return None
    commits = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        parts = line.split()
        if len(parts) == 2:
            commits[parts[0]] = parts[1]
    return commits


def is_checkout(repo):
    return git(repo, "rev-parse", "--is-inside-work-tree", check=False).stdout.strip() == "true"


def write_stamp(build_dir, repos):
    lines = ["%s %s" % (name, head_commit(path)) for name, path in repos if is_checkout(path)]
    Path(build_dir).mkdir(parents=True, exist_ok=True)
    (Path(build_dir) / STAMP_NAME).write_text("\n".join(lines) + "\n", encoding="utf-8")


def settle_repo(repo, commit):
    if not reach_commit(repo, commit):
        return None
    changed = changed_files(repo, commit)
    now = time.time()
    settled = 0
    for name in tracked_files(repo):
        path = Path(repo) / name
        if not path.is_file() or path.is_symlink():
            continue
        stamp = now if name in changed else SETTLED_TIME
        os.utime(path, (stamp, stamp))
        settled += name not in changed
    return settled, len(changed)


def restore(build_dir, repos):
    commits = read_stamp(build_dir)
    if commits is None:
        print("no build cache: every source keeps its checkout time")
        return 0
    for name, path in repos:
        commit = commits.get(name)
        if not is_checkout(path):
            print("%s: not a git checkout, keeps its own times" % name)
            continue
        if commit is None:
            print("%s: not in the cache stamp, keeps its checkout time" % name)
            continue
        outcome = settle_repo(path, commit)
        if outcome is None:
            print("%s: cache commit %s is unreachable, keeps its checkout time" % (name, commit))
            continue
        settled, changed = outcome
        print("%s: %d files settled, %d changed since %s" % (name, settled, changed, commit[:12]))
    return 0


def parse_repos(values):
    repos = [(".", Path("."))]
    for value in values:
        repos.append((value, Path(value)))
    return repos


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Keep a restored build directory valid: unchanged sources get an old time, "
                    "sources changed since the cached commit keep a fresh one.")
    parser.add_argument("action", choices=["stamp", "restore"])
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--repo", action="append", default=[],
                        help="another git checkout the build reads, relative to the workspace")
    args = parser.parse_args(argv)
    repos = parse_repos(args.repo)
    if args.action == "stamp":
        write_stamp(args.build_dir, repos)
        print("stamped %s" % (Path(args.build_dir) / STAMP_NAME))
        return 0
    return restore(args.build_dir, repos)


if __name__ == "__main__":
    sys.exit(main())
