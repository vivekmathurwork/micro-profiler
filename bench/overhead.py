#!/usr/bin/env python3
"""Measures how much the monitor slows down the program it watches.

Each round runs a workload three times in random order: twice without a monitor
(A and A') and once with it (B). B/A is the overhead. A'/A compares two identical
set-ups, so it shows how much of a difference is mere noise.

Usage: overhead.py [--build DIR] [--rounds N] [--interval-us N] [--json FILE]
"""
import argparse
import json
import os
import platform
import random
import statistics
import subprocess
import sys

WORKLOADS = {
    "compute": "integer arithmetic in registers",
    "memory": "random reads across 64 MiB",
    "faults": "mapping and touching new pages",
    "publish": "publishing in a tight loop",
}


def measure(args, workload, monitored):
    command = [os.path.join(args.build, "coreprobe")]
    for flag, cpu in (("--exec-cpu", args.exec_cpu), ("--mon-cpu", args.mon_cpu)):
        if cpu is not None:
            command += [flag, str(cpu)]
    if monitored:
        command += ["--quiet", "--no-trace", "--interval-us", str(args.interval_us)]
    else:
        command += ["--no-monitor"]
    command += ["--", os.path.join(args.build, "workload"), workload]
    output = subprocess.run(command, check=True, capture_output=True, text=True).stdout
    nanoseconds, operations = map(int, output.split())
    return nanoseconds / operations


def median_with_interval(values, rng, resamples=2000):
    """Median and its 95% bootstrap confidence interval."""
    medians = sorted(statistics.median(rng.choices(values, k=len(values)))
                     for _ in range(resamples))
    return (statistics.median(values), medians[int(resamples * 0.025)],
            medians[int(resamples * 0.975)])


def percent(ratio):
    return f"{(ratio - 1) * 100:+.2f}%"


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--build", default="build", help="build directory (default: build)")
    parser.add_argument("--rounds", type=int, default=40)
    parser.add_argument("--interval-us", type=int, default=2)
    parser.add_argument("--exec-cpu", type=int)
    parser.add_argument("--mon-cpu", type=int)
    parser.add_argument("--json", help="also write every measurement to this file")
    args = parser.parse_args()
    if args.rounds < 5:
        parser.error("--rounds must be at least 5")

    rng = random.Random(1)
    print(f"Linux {platform.release()}, {args.rounds} rounds, "
          f"one sample every {args.interval_us} us\n")
    print("| Workload | Unmonitored | Monitor overhead (95% interval) | Noise: A'/A (95% interval) |")
    print("|---|---|---|---|")
    raw = {}
    for workload, description in WORKLOADS.items():
        runs = {"A": [], "A'": [], "B": []}
        for round_number in range(args.rounds + 1):
            order = list(runs)
            rng.shuffle(order)
            for name in order:
                cost = measure(args, workload, monitored=name == "B")
                if round_number > 0:  # the first round only warms things up
                    runs[name].append(cost)
            if sys.stderr.isatty():
                print(f"\r{workload} {round_number}/{args.rounds} ", end="", file=sys.stderr)
        if sys.stderr.isatty():
            print("\r" + " " * 30 + "\r", end="", file=sys.stderr)

        overhead = median_with_interval([b / a for a, b in zip(runs["A"], runs["B"])], rng)
        noise = median_with_interval([b / a for a, b in zip(runs["A"], runs["A'"])], rng)
        cells = [f"{percent(mid)} ({percent(low)} to {percent(high)})"
                 for mid, low, high in (overhead, noise)]
        print(f"| {workload}: {description} | {statistics.median(runs['A']):.2f} ns/op | "
              f"{cells[0]} | {cells[1]} |", flush=True)
        raw[workload] = {"ns_per_op": runs, "overhead": overhead, "noise": noise}

    if args.json:
        with open(args.json, "w") as file:
            json.dump({"kernel": platform.release(), "rounds": args.rounds,
                       "interval_us": args.interval_us, "workloads": raw}, file, indent=1)


if __name__ == "__main__":
    main()
