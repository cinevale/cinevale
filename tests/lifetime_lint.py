#!/usr/bin/env python3
"""Object lifetime rules the compiler can't check (AGENTS.md sections 6 and 7), checked on every ctest run.

Most crashes found in this code were something running later touching an object already gone. The compiler rejects a
connect() to a lambda without a context object (QT_NO_CONTEXTLESS_CONNECT); this catches the other ways in:

  singleShot     QTimer::singleShot(ms, lambda) without a context object
  global-pool    QThreadPool::globalInstance() or QtConcurrent::run: quitting waits on everything there, and nothing
                 ties the task to the object it uses
  pool-this      a task on a member pool that captures `this`, where the pool isn't waited for before the object goes
                 (waitForDone() in the file, or the pool declared at the end of the class so it's destroyed first)
  task-check     a pool task capturing `this` that doesn't start with Lifetime::check(this, ...) (src/app/Lifetime.h)
  qapp-this      invokeMethod(qApp, lambda) capturing this, [=] or [&]: from a worker, capture a QPointer and check it
  qapp-alive     a lambda posted to qApp that reads its QPointer without Lifetime::alive(...), which asserts the thread
  detach         std::thread::detach(): the thread must be counted and waited for at quit
  c-callback     a C callback set with an object pointer (mpv) and never cleared before teardown
  flags          every compiled file has the lifetime flags on (QT_NO_CONTEXTLESS_CONNECT, -Werror=dangling)

An exception needs a comment `lifetime-ok: <why it's safe>` on the line or the line above.

Usage: lifetime_lint.py <source dir> [<build dir with compile_commands.json>]
"""
import json
import os
import re
import sys

MARK = "lifetime-ok:"


def files(root):
    for base in ("src", "tests"):
        for d, _, names in os.walk(os.path.join(root, base)):
            for n in names:
                if n.endswith((".cpp", ".h")):
                    yield os.path.join(d, n)


def excused(lines, i):
    return MARK in lines[i] or (i > 0 and MARK in lines[i - 1])


def capture(text, start):
    """The lambda capture list starting at text[start] == '['."""
    end = text.find("]", start)
    return text[start + 1:end] if end > 0 else ""


def pools_last(header):
    """QThreadPool members declared at the very end of a class: destroyed first, so they wait before anything else goes."""
    out = set()
    lines = open(header, encoding="utf-8").read().split("\n") if os.path.exists(header) else []
    for i, line in enumerate(lines):
        if line.strip() == "};":
            j = i - 1
            while j >= 0 and (re.match(r"\s*QThreadPool\s+\w+;", lines[j]) or lines[j].strip().startswith("//")):
                m = re.match(r"\s*QThreadPool\s+(\w+);", lines[j])
                if m:
                    out.add(m.group(1))
                j -= 1
    return out


def check_file(path, problems):
    text = open(path, encoding="utf-8").read()
    lines = text.split("\n")
    rel = path

    def report(i, rule, what):
        if not excused(lines, i):
            problems.append(f"{rel}:{i + 1}: [{rule}] {what}")

    header = os.path.splitext(path)[0] + ".h"
    waited = set(re.findall(r"(\w+)\.waitForDone\(", text)) | pools_last(header) | pools_last(path)

    for i, line in enumerate(lines):
        code = line.split("//")[0]
        m = re.search(r"QTimer::singleShot\(([^,()]+(?:\([^()]*\))?),\s*\[", code)
        if m:
            report(i, "singleShot", "QTimer::singleShot(ms, lambda) without a context object: pass one (this, or a QPointer's target)")
        if "QThreadPool::globalInstance()" in code or "QtConcurrent::run" in code:
            report(i, "global-pool", "work on the global pool: use the component's own QThreadPool, waited for in its destructor")
        for m in re.finditer(r"\b(\w+)(?:\.|->)start\(\[", code):
            pool = m.group(1)
            if re.search(r"\bthis\b", capture(code, m.end() - 1)):
                if pool not in waited:
                    report(i, "pool-this", f"a task on {pool} captures this, but {pool} isn't waited for before the object goes")
                if "Lifetime::check(this" not in "\n".join(lines[i:i + 2]):
                    report(i, "task-check", f"a task on {pool} captures this: start it with Lifetime::check(this, \"<Class>\")")
        for m in re.finditer(r"invokeMethod\(\s*qApp\s*,\s*\[", code):
            cap = [c.strip() for c in capture(code, m.end() - 1).split(",")]
            if "this" in cap or "=" in cap or "&" in cap:
                report(i, "qapp-this", "invokeMethod(qApp, ...) capturing this/[=]/[&]: capture a QPointer and check it there")
            elif any(c in ("self", "guard", "that") or c.startswith("self") for c in cap) and "Lifetime::alive(" not in "\n".join(lines[i:i + 3]):
                report(i, "qapp-alive", "a posted lambda reads its QPointer: check it with Lifetime::alive(...), on the object's thread")
        if re.search(r"\)\s*\.detach\(\)", code) or re.search(r"\bthread\w*\.detach\(\)", code):
            report(i, "detach", "a detached thread: count it and wait for it (bounded) before the app's statics go")

    for setter in ("mpv_set_wakeup_callback", "mpv_render_context_set_update_callback"):
        calls = [i for i, l in enumerate(lines) if setter + "(" in l.split("//")[0]]
        if calls and not any(re.search(setter + r"\([^,]+,\s*nullptr", lines[i]) for i in calls):
            for i in calls:
                report(i, "c-callback", f"{setter} is never cleared (nullptr) before the handle is torn down")


def check_flags(build, problems):
    db = os.path.join(build, "compile_commands.json")
    if not os.path.exists(db):
        problems.append(f"{db}: missing (CMAKE_EXPORT_COMPILE_COMMANDS)")
        return
    for entry in json.load(open(db)):
        f = entry["file"]
        if not f.endswith(".cpp") or "/.rcc/" in f or "/.qt/" in f or "_autogen" in f or f.startswith(build):
            continue
        cmd = entry.get("command") or " ".join(entry.get("arguments", []))
        if "QT_NO_CONTEXTLESS_CONNECT" not in cmd:
            problems.append(f"{f}: [flags] compiled without QT_NO_CONTEXTLESS_CONNECT")
        if ("clang" in cmd.split()[0] or "clang" in cmd) and "-Werror=dangling" not in cmd:
            problems.append(f"{f}: [flags] compiled without -Werror=dangling")


def self_test():
    """The rules catch what they should, and the marker excuses."""
    import tempfile
    bad = """
void A::f() {
    QTimer::singleShot(100, [this] { go(); });
    QThreadPool::globalInstance()->start([] {});
    m_busy.start([this] { work(); });
    QMetaObject::invokeMethod(qApp, [this] { done(); });
    QMetaObject::invokeMethod(qApp, [self] { if (self) self->done(); });
    std::thread([] {}).detach();
    mpv_set_wakeup_callback(h, cb, this);
}
"""
    good = """
void A::f() {
    QTimer::singleShot(100, this, [this] { go(); });
    m_pool.start([this] { Lifetime::check(this, "A"); work(); });
    QMetaObject::invokeMethod(qApp, [self] { if (Lifetime::alive(self)) self->done(); });
    std::thread([] {}).detach(); // lifetime-ok: counted in m_threads, waited for at quit
    mpv_set_wakeup_callback(h, cb, this);
    mpv_set_wakeup_callback(h, nullptr, nullptr);
}
A::~A() { m_pool.waitForDone(); }
"""
    with tempfile.TemporaryDirectory() as d:
        for name, body, want in (("bad.cpp", bad, {"singleShot", "global-pool", "pool-this", "task-check", "qapp-this", "qapp-alive", "detach", "c-callback"}),
                                 ("good.cpp", good, set())):
            p = os.path.join(d, name)
            open(p, "w").write(body)
            problems = []
            check_file(p, problems)
            got = {re.search(r"\[([\w-]+)\]", x).group(1) for x in problems}
            if got != want:
                print(f"FAIL self-test {name}: expected {sorted(want)}, got {sorted(got)}")
                return False
        header = os.path.join(d, "last.h")
        open(header, "w").write("class B {\n    int m_x;\n    // waits\n    QThreadPool m_tail;\n};\n")
        if pools_last(header) != {"m_tail"}:
            print("FAIL self-test: a pool declared last counts as waited for")
            return False
    return True


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    if not self_test():
        return 1
    root = sys.argv[1]
    problems = []
    for f in sorted(files(root)):
        check_file(f, problems)
    if len(sys.argv) > 2:
        check_flags(sys.argv[2], problems)
    for p in problems:
        print("FAIL " + (os.path.relpath(p, root) if p.startswith(root) else p))
    print(f"{'FAIL' if problems else 'PASS'}: {len(problems)} lifetime problem{'' if len(problems) == 1 else 's'}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
