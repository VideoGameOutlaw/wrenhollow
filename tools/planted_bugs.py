#!/usr/bin/env python3
"""Plants realistic bugs one at a time and checks that the tests catch each.

Usage: python3 tools/planted_bugs.py [WORK_DIR]

Each bug is an exact text substitution in a copy of the source tree. The copy
is built and the named tests are run; the script fails if any planted bug
survives (all its tests pass) or if a substitution no longer applies.
"""
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

BUGS = [
    ("swap-remove forgets to update the moved entity's location",
     "src/wh/world.cpp",
     "    if (moved.valid()) locs_[moved.index].row = loc.row;\n",
     "",
     ["world", "differential"]),
    ("change tick not updated on mutable access",
     "src/wh/world.cpp",
     "    a.changed_tick(loc.row, col) = tick;\n    return a.value_ptr(loc.row, col);",
     "    return a.value_ptr(loc.row, col);",
     ["query", "schedule"]),
    ("scheduler lets two writers of the same component run in parallel",
     "src/wh/schedule.cpp",
     "    if (overlap(x.writes, y.writes)) return true;\n",
     "",
     ["schedule"]),
    ("command buffer applies removes before adds recorded earlier in the frame",
     "src/wh/commands.cpp",
     "    std::vector<Op> order = ops_;\n",
     "    std::vector<Op> order = ops_;\n"
     "    std::stable_partition(order.begin(), order.end(), [](const Op& o) { return o.kind == Kind::Remove; });\n",
     ["commands", "differential"]),
    ("generation not incremented on despawn",
     "src/wh/world.cpp",
     "    if (++gens_[e.index] != kRetiredGen) free_.push_back(e.index);  // else the slot is retired\n",
     "    free_.push_back(e.index);\n",
     ["world", "differential"]),
    ("query cache never picks up archetypes created after its first use",
     "src/wh/query.hpp",
     "        std::size_t total = world_->archetype_count();",
     "        std::size_t total = scanned_ ? scanned_ : world_->archetype_count();",
     ["query", "differential"]),
    ("event buffers are not swapped at the end of a frame",
     "src/wh/schedule.cpp",
     "    w.end_frame();\n",
     "",
     ["sim"]),
    ("despawn hooks never run, so hierarchies keep dead handles",
     "src/wh/world.cpp",
     "    for (DespawnHook h : despawn_hooks_) h(*this, e);\n",
     "",
     ["world"]),
    ("a sleeping body never wakes when a touching body moves",
     "src/sim/physics.cpp",
     "                              wake_if_partner_moves(A, B);\n                              wake_if_partner_moves(B, A);\n",
     "                              (void)wake_if_partner_moves;\n",
     ["sim"]),
    ("last-run ticks follow the current topological position after systems are added",
     "src/wh/schedule.cpp",
     "last_pos_[i] == kNeverRan ? 0 : last_base + 1 + Tick(last_pos_[i]);",
     "false ? 0 : last_base + 1 + Tick(topo_pos_[i]);",
     ["schedule"]),
    ("job pool drops jobs still queued at shutdown",
     "src/wh/jobs.cpp",
     "                run_queued(j);\n                found = true;",
     "                (void)j;\n                found = true;",
     ["jobs"]),
    ("structural changes during query iteration are not rejected",
     "src/wh/world.hpp",
     "        if (iterating()) throw",
     "        if ((false)) throw",
     ["query"]),
    ("a failed load leaves the world half replaced",
     "src/wh/serialize.cpp",
     "        apply_save(w, parse_save(w, backup));\n",
     "",
     ["serialize"]),
]


def run(cmd, cwd, env=None):
    return subprocess.run(cmd, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def main():
    work = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "out", "planted")
    survivors = 0
    for i, (name, path, old, new, tests) in enumerate(BUGS, 1):
        tree = os.path.join(work, "bug%d" % i)
        if os.path.exists(tree):
            shutil.rmtree(tree)
        shutil.copytree(ROOT, tree, ignore=shutil.ignore_patterns("out", ".git", "web", "docs"))
        target = os.path.join(tree, path)
        with open(target) as f:
            text = f.read()
        if text.count(old) < 1:
            print("FAIL  bug %d (%s): pattern not found in %s" % (i, name, path))
            return 1
        with open(target, "w") as f:
            f.write(text.replace(old, new))
        build = os.path.join(tree, "out")
        r = run(["cmake", "-S", tree, "-B", build, "-DCMAKE_BUILD_TYPE=Release"], tree)
        targets = []
        for t in tests:
            targets += ["--target", "test_" + t]
        r2 = run(["cmake", "--build", build, "-j", "4"] + targets, tree)
        if r.returncode != 0 or r2.returncode != 0:
            print("FAIL  bug %d (%s): planted tree does not build" % (i, name))
            print(r2.stdout[-2000:])
            return 1
        caught = []
        env = dict(os.environ, WH_TEST_SCALE="0.25")
        for t in tests:
            res = run([os.path.join(build, "test_" + t)], build, env)
            if res.returncode != 0:
                caught.append(t)
        if caught:
            print("ok    bug %d caught by %s: %s" % (i, ", ".join(caught), name))
        else:
            print("MISS  bug %d survived: %s" % (i, name))
            survivors += 1
        shutil.rmtree(tree)
    print("%d of %d planted bugs caught" % (len(BUGS) - survivors, len(BUGS)))
    return 1 if survivors else 0


if __name__ == "__main__":
    sys.exit(main())
