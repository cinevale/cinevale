#!/usr/bin/env python3
"""The Clang static analyzer and the bugprone lifetime checks over every C++ file in src/, failing on any hit.

They follow each path through a function, which finds what tests rarely reach: use after move, use after free or
delete, null dereferences on an error path, handles that dangle. Run by ctest; skipped (exit 77) when clang-tidy
isn't installed (macOS: brew install llvm; Debian/Ubuntu: clang-tidy). CLANG_TIDY=<path> picks one.

An exception is a `// NOLINT(<check>): <why it's safe>` on the line, never a check turned off here.

Usage: clang_tidy.py <source dir> <build dir with compile_commands.json>
"""
import concurrent.futures
import json
import os
import re
import shutil
import subprocess
import sys

CHECKS = ",".join([
    "-*",
    "clang-analyzer-core.*",
    "clang-analyzer-cplusplus.*",
    # Leaks: Qt's parent ownership makes nearly every report false, and they aren't use-after-free. NewDelete stays.
    "-clang-analyzer-cplusplus.NewDeleteLeaks",
    "clang-analyzer-unix.*",
    "clang-analyzer-security.FloatLoopCounter",
    "bugprone-use-after-move",
    "bugprone-dangling-handle",
    "bugprone-undefined-memory-manipulation",
    "bugprone-unhandled-self-assignment",
    "bugprone-shared-ptr-array-mismatch",
    "bugprone-unique-ptr-array-mismatch",
    "bugprone-return-const-ref-from-parameter",
])
SKIP = 77


def find_tidy():
    for c in (os.environ.get("CLANG_TIDY"), shutil.which("clang-tidy"),
              "/opt/homebrew/opt/llvm/bin/clang-tidy", "/usr/local/opt/llvm/bin/clang-tidy"):
        if c and os.path.exists(c):
            return c
    return None


def extra_args():
    """Homebrew's clang-tidy doesn't know Apple's SDK; point it there so system headers resolve."""
    if sys.platform != "darwin":
        return []
    try:
        sdk = subprocess.run(["xcrun", "--show-sdk-path"], capture_output=True, text=True, timeout=20).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return []
    return [f"--extra-arg=-isysroot{sdk}"] if sdk else []


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    root, build = (os.path.realpath(a) for a in sys.argv[1:3])
    tidy = find_tidy()
    if not tidy:
        print("SKIP clang-tidy isn't installed (brew install llvm, or apt install clang-tidy)")
        return SKIP
    db = os.path.join(build, "compile_commands.json")
    if not os.path.exists(db):
        print(f"FAIL {db} is missing (CMAKE_EXPORT_COMPILE_COMMANDS)")
        return 1
    src = os.path.join(root, "src") + os.sep
    files = sorted({os.path.realpath(e["file"]) for e in json.load(open(db))
                    if os.path.realpath(e["file"]).startswith(src) and e["file"].endswith(".cpp")})
    args = [tidy, "-p", build, f"--checks={CHECKS}", "--warnings-as-errors=*", "--quiet",
            f"--header-filter={re.escape(src)}.*"] + extra_args()

    def run(f):
        r = subprocess.run(args + [f], capture_output=True, text=True)
        # Only our code: a report inside Qt's or a library's header isn't ours to fix.
        hits = [l for l in r.stdout.splitlines() if re.search(r": (warning|error): ", l) and l.startswith(src)]
        return f, r.returncode, hits, r.stdout + r.stderr

    problems = set()
    broken = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
        for f, code, hits, out in pool.map(run, files):
            problems.update(hits)
            if code != 0 and not hits and not re.search(r": (warning|error): ", out):
                broken.append((f, out.strip().splitlines()[-3:]))
    for p in sorted(problems):
        print("FAIL " + p.replace(root + os.sep, ""))
    for f, tail in broken:
        print(f"FAIL clang-tidy couldn't check {os.path.relpath(f, root)}: " + " | ".join(tail))
    n = len(problems) + len(broken)
    print(f"{'FAIL' if n else 'PASS'}: {len(files)} files, {n} problem{'' if n == 1 else 's'}")
    return 1 if n else 0


if __name__ == "__main__":
    sys.exit(main())
