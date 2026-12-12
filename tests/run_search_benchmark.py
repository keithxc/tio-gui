#!/usr/bin/env python3
"""Run one GTK search workload against two source trees (Linux/macOS display).

Set MYGIT_WORK_DIR and MYGIT_LOGS_DIR from tools/build-paths.py, or supply
--work-dir and --log-dir. From the GTK development shell, run:
  python3 tests/run_search_benchmark.py --baseline /path/to/d861e08 --candidate .

Three tabs start at the real highlighter's 10,000-line capacity. Each runs a
fixed query across eight five-line RX bursts at 30 ms intervals, refreshes at
250 ms, then navigates once. Each case verifies all GTK match boundaries.
Search timings exclude validation. Input measures an idle dispatch queued
before all three refreshes. Scroll measures time to the next GTK frame callback.
Streaming CPU includes RX, searches, navigation, rendering and validation.
RSS is peak process memory. Each repeat uses a new process, alternating order.
"""
import argparse
from collections import defaultdict
from datetime import datetime, timezone
import json
import math
import os
from pathlib import Path
import platform
import shlex
import shutil
import subprocess
import sys


def percentiles(values):
    ranked = sorted(values)
    return {f"p{p}": ranked[math.ceil(p * len(ranked) / 100) - 1] for p in (50, 95)}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--baseline", required=True, type=Path)
    parser.add_argument("--candidate", type=Path, default=Path.cwd())
    parser.add_argument("--work-dir", type=Path, default=os.getenv("MYGIT_WORK_DIR"))
    parser.add_argument("--log-dir", type=Path, default=os.getenv("MYGIT_LOGS_DIR"))
    parser.add_argument("--rounds", type=int, default=12)
    parser.add_argument("--repeats", type=int, default=3)
    args = parser.parse_args()
    if not args.work_dir or not args.log_dir or not 1 <= args.rounds <= 1000 or args.repeats < 1:
        parser.error("supply work/log directories, 1..1000 rounds and positive repeats")
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ")
    work = args.work_dir.resolve() / "search-bench" / stamp
    logs = args.log_dir.resolve() / "search-bench" / stamp
    work.mkdir(parents=True)
    logs.mkdir(parents=True)
    print(f"Results: {logs}", flush=True)
    env = dict(os.environ, LC_ALL="C", LANGUAGE="C", GSETTINGS_BACKEND="memory", GTK_A11Y="none")
    compiler = shlex.split(env.get("CC", "cc"))
    packages = ["gtk4", "libpcre2-8"]
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", *packages], text=True))
    if sys.platform == "darwin":
        # The project Nix shell selects Apple's clang, which does not consume
        # NIX_CFLAGS_COMPILE / NIX_LDFLAGS. Locate that shell's gettext.
        gettext = shutil.which("gettext")
        if not gettext:
            parser.error("macOS needs gettext in the development shell")
        prefix = Path(gettext).resolve().parents[1]
        flags += [f"-I{prefix}/include", f"-L{prefix}/lib", "-lintl"]
    report = {"platform": platform.platform(), "rounds": args.rounds, "repeats": args.repeats,
              "packages": subprocess.check_output(["pkg-config", "--modversion", *packages], text=True).split(),
              "trees": {}, "measurements": {}}
    for label, tree in [("baseline", args.baseline), ("candidate", args.candidate)]:
        src = tree.resolve() / "src"
        sources = [Path(__file__).with_name("search_benchmark.c").resolve(), src / "highlighter.c"]
        if (src / "highlight_rules.c").is_file():
            sources.append(src / "highlight_rules.c")
        if (src / "console_search.c").is_file():
            sources.append(src / "console_search.c")
        cmd = [*compiler, "-std=c17", "-O2", "-I", str(src), *map(str, sources), *flags, "-o", str(work / label)]
        subprocess.run(cmd, check=True, env=env)
        report["trees"][label] = {"root": str(tree.resolve()), "compile": cmd}
    samples = defaultdict(list)
    summaries = defaultdict(list)
    for repeat in range(args.repeats):
        for label in (("baseline", "candidate") if repeat % 2 == 0 else ("candidate", "baseline")):
            raw = logs / f"{label}-{repeat + 1}.log"
            print(f"Running {raw.name}", flush=True)
            with raw.open("w") as stream:
                subprocess.run([work / label, str(args.rounds)], env=env, stdout=stream,
                               stderr=subprocess.STDOUT, timeout=120 + 5 * args.rounds, check=True)
            for line in raw.read_text().splitlines():
                parts = line.split()
                if not parts:
                    continue
                if parts[0] == "search":
                    _, phase, query, wall, cpu = parts
                    samples[label, phase, query, "wall_ms"].append(float(wall))
                    samples[label, phase, query, "cpu_ms"].append(float(cpu))
                elif parts[0] in ("input", "scroll"):
                    samples[label, parts[0], "all", "wall_ms"].append(float(parts[1]))
                elif parts[0] == "stream":
                    samples[label, "stream", "all", "wall_ms"].append(float(parts[1]))
                    samples[label, "stream", "all", "cpu_ms"].append(float(parts[2]))
                elif parts[0] == "summary":
                    rounds, evicted, chars = map(int, parts[1:4])
                    assert rounds == args.rounds and evicted == 1 + 40 * rounds
                    summaries[label].append({"chars_last": chars, "lines_evicted": evicted,
                                             "peak_mib": float(parts[4])})
            if len(summaries[label]) != repeat + 1:
                raise RuntimeError(f"Missing workload summary in {raw}")
    for key, values in samples.items():
        report["measurements"]["/".join(key)] = {"n": len(values), **percentiles(values)}
    report["runs"] = summaries
    (logs / "comparison.json").write_text(json.dumps(report, indent=2) + "\n")
    print(logs / "comparison.json")


if __name__ == "__main__":
    main()
