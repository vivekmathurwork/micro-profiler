# micro-profiler

`coreprobe` runs any Linux program on one CPU core and watches it from another.
Every 2 µs it records the program's memory, CPU time and self-reported state,
without touching the program's own core. Written in C++17 with no dependencies.

![Memory and CPU use of a program that builds, sorts and sums a table](docs/images/phases.svg)

The spikes during *build* are a `std::vector` growing: for a moment, the old and
the new copy both exist. The gap during *paused* is a pretend network call.

## Quick start

Linux or WSL2, at least two CPU cores:

```sh
sudo apt install build-essential cmake python3
cmake -S . -B build && cmake --build build -j
ctest --test-dir build --output-on-failure

./build/coreprobe -o phases.csv -- ./build/phases
python3 tools/plot.py phases.csv        # writes phases.svg
```

On Windows, follow the [step-by-step guide](docs/GUIDE.md).

## What you get

```
--- coreprobe: ./build/phases exited with code 0 ---
CPUs            program on 1, monitor on 2
Wall time       210.877 ms
CPU time        189.677 ms (89.9% of one core)
Peak memory     19.25 MiB sampled, 19.06 MiB according to the kernel
Samples         91185, gap: median 2.00 us, p99 2.04 us, max 59.33 us
Interference    program lost its core 1 times, monitor 1 times
State updates   45 published, 43 seen individually

     phase      time ms       cpu ms    peak MiB     samples
         0        1.967        1.985        3.69         932
         1       12.125       12.077       19.25        5858
         2      148.816      148.733       18.52       72139
         3       26.003       26.006       18.63       12254
```

There is also a CSV trace with one row per sample (`timestamp_ns`, `status`, `phase`,
`custom_val`, `rss_bytes`, `cpu_ns`), and a JSON summary with `--json`.

## Common uses

```sh
coreprobe python3 script.py                          # any program works unmodified
coreprobe --timeout-ms 5000 --max-rss-mb 512 ./app   # kill it if it hangs or leaks
coreprobe -i 100 ./long_running                      # sample every 100 us instead
coreprobe --show-cpus                                # which cores will be used
coreprobe --help
```

To mark phases in your own C or C++ program, include one header:

```c
#include "coreprobe.h"

coreprobe_phase(1);          // entering phase 1
coreprobe_value(items);      // any number worth plotting
coreprobe_pause();           // leave a network call out of the trace
coreprobe_resume();
```

An update costs a few nanoseconds. Outside coreprobe the calls do nothing visible.

## How it works

```
      CPU 1: your program                       CPU 2: monitor
 ┌───────────────────────────┐           ┌──────────────────────────────┐
 │ runs unmodified           │           │ every 2 us:                  │
 │                           │  shared   │   read phase and value       │
 │ optional: coreprobe_phase ├──────────►│   read resident memory       │
 │                           │  memory   │   read CPU clock             │
 │                           │           │   check limits ──► SIGKILL   │
 └───────────────────────────┘           │   store sample in RAM        │
                                         └──────────────┬───────────────┘
                                              after the program ends
                                                        ▼
                                           summary, CSV trace, JSON
```

## Does watching slow the program down?

Measured with `bench/overhead.py` at one sample every 2 µs, on a virtual machine
with 4 vCPUs. The brackets are 95% intervals.

| Workload | Overhead |
|---|---|
| arithmetic | none measurable (-0.15% to +0.11%) |
| random memory reads | none measurable (-2.10% to +0.60%) |
| worst case: only maps new memory | +8.6% (+7.1% to +9.4%) |
| worst case: only publishes state | +12.1% (+10.8% to +13.2%) |

The [benchmark notes](docs/07-overhead.md) explain the method and how the cost
falls at lower sampling rates.

## Design notes

The project was built in stages. Each has a commit and a note on the decisions,
the alternatives and the limits.

1. [Core selection and pinning](docs/01-core-selection.md)
2. [Shared-memory telemetry](docs/02-shared-memory.md)
3. [Launching the program](docs/03-launcher.md)
4. [The sampling monitor](docs/04-monitor.md)
5. [Watchdog and clean shutdown](docs/05-watchdog.md)
6. [CPU time finer than the scheduler tick](docs/06-cpu-time.md)
7. [Measuring the overhead](docs/07-overhead.md)
8. [Questions and answers about the design](docs/08-questions.md)

## Limits

- Memory and CPU time cover the main process, not its child processes.
- Pinning does not keep other tasks off a core. For that, isolate the cores as
  described in the [guide](docs/GUIDE.md#7-optional-isolate-the-cores).
- In a virtual machine, including WSL2, the host can pause a core at any time.
- It is a measuring tool, not a sandbox for hostile code.
