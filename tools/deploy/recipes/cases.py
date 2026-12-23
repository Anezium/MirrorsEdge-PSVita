"""Run each planned case alone and keep its output.

    cases.py EXPECTED.tsv WORK PROGRAM_FOLDER...

Outputs go to WORK/cases/<program>/<case>.txt. The first program folder that holds a program is used. When the
same commit runs again, the output of a case that failed before moves to WORK/first-failures: a retry that
passes does not hide it. A case that fails runs once more at the end, with nothing beside it, into WORK/alone: some
runs depend on how fast a streamed level arrives. The gate prints both results and stays red. TEST_JOBS is the number of processes, TEST_TIMEOUT the seconds for one case.
"""
import concurrent.futures
import os
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from gates import commit, plan  # noqa: E402


def keep_failures(work, sha):
    done, mark = work / "cases", work / "cases.commit"
    if mark.is_file() and mark.read_text().strip() == sha:
        for path in done.glob("*/*.txt"):
            first = work / "first-failures" / path.parent.name / path.name
            if commit.judge_output(plan.read(path), path.stem) == "FAIL" and not first.exists():
                first.parent.mkdir(parents=True, exist_ok=True)
                path.replace(first)
    else:
        shutil.rmtree(work / "first-failures", ignore_errors=True)
    shutil.rmtree(done, ignore_errors=True)
    mark.write_text(sha)


def main():
    work, folders = Path(sys.argv[2]), [Path(p) for p in sys.argv[3:]]
    sha, rows = plan.load(sys.argv[1])
    keep_failures(work, sha)
    limit = float(os.environ.get("TEST_TIMEOUT", 1500))

    def one(row, folder="cases"):
        _, program, case = row["id"].split("/")
        path = next((f / program for f in folders if (f / program).is_file()), None)
        if not path:
            return "no program"
        out = work / folder / program / (case + ".txt")
        out.parent.mkdir(parents=True, exist_ok=True)
        with open(out, "wb") as f:
            try:
                code = subprocess.run([str(path), "--no-skip", case], cwd=folders[-1], stdout=f,
                                      stderr=subprocess.STDOUT, timeout=limit).returncode
            except subprocess.TimeoutExpired:
                code = f"timeout after {limit:.0f} s"
        if code not in (0, 1, 2):
            with open(out, "ab") as f:
                f.write(f"\n    FAIL the program stopped: {code}\nFAIL {case}\n".encode())
        return commit.judge_output(plan.read(out), case)

    count, planned, failed = {}, [r for r in rows if r["kind"] == "case"], []
    shutil.rmtree(work / "alone", ignore_errors=True)
    with concurrent.futures.ThreadPoolExecutor(int(os.environ.get("TEST_JOBS", 2))) as pool:
        for row, result in zip(planned, pool.map(one, planned)):
            count[result] = count.get(result, 0) + 1
            failed += [row] if result == "FAIL" else []
    for row in failed:
        print(row["id"], "FAIL, alone again:", one(row, "alone"))
    print(" ".join(f"{k} {v}" for k, v in sorted(count.items())))


if __name__ == "__main__":
    main()
