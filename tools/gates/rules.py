"""A commit never changes a checker and what it expects together: nobody could tell a repair from an excuse."""
import fnmatch
import subprocess

from gates.verdict import Verdict

# (programs that judge, files that hold what they expect or excuse)
PAIRS = (
    (("tools/gate.py", "tools/gates/*.py"), ("tests/fixtures/*", "tools/deploy/recipes/known-failures.tsv", "games/*.json")),
    (("tools/difference_finder/compare.py",), ("tests/fixtures/*",)),
    (("tools/gate_work.py", "tools/perf_check.py", "tools/scene_materials_check.py", "tools/film_check.py", "tools/deploy/accept.py"),
     ("tests/fixtures/*", "games/*.json")),
    (("tools/me_image_check.cpp",), ("tools/image_check/*.tsv",)),
    (("tools/presence_check/*.py",), ("tools/presence_check/*.tsv",)),
    (("tools/cook_check/*.py",), ("tools/cook_check/*.tsv",)),
)


def git(repo, *words):
    done = subprocess.run(["git", "-C", str(repo), *words], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if done.returncode:
        raise ValueError(done.stderr.strip())
    return done.stdout


def match(paths, patterns):
    return sorted(p for p in paths if any(fnmatch.fnmatch(p, q) for q in patterns))


def check(repo, parent, head="HEAD"):
    """Each commit after `parent`. A new file is not a change: it had no expected result before."""
    v, there = Verdict(), set(git(repo, "ls-tree", "-r", "--name-only", parent).split("\n"))
    for sha in git(repo, "rev-list", "--reverse", "--no-merges", f"{parent}..{head}").split():
        rows = [line.split("\t") for line in git(repo, "diff-tree", "--no-commit-id", "--name-status", "-r", "--no-renames", sha).splitlines()]
        changed = {r[1] for r in rows if r[0] != "A" and r[1] in there}
        both = [(match(changed, a), match(changed, b)) for a, b in PAIRS]
        for judges, expected in both:
            if judges and expected:
                v.red("checker-and-expected", sha[:8], f"{', '.join(judges)} with {', '.join(expected)}: split the commit")
        if not any(a and b for a, b in both):
            v.green("commit")
    return v
