# Stage 7: measuring the overhead

**Goal:** replace the claim "zero disturbance" with a number.

## Method
`bench/overhead.py` runs fixed amounts of work with and without the monitor. Both
kinds of run use the same launcher and the same pinning, so the only difference
is the sampling loop.

- **Every workload times itself.** Process start-up is not part of the result.
- **Three runs per round, in random order:** A and A' without the monitor, B with it.
  Slow drifts, such as heat or neighbours on the machine, affect all three.
- **A'/A is the noise floor.** The two are identical, so any difference between them is chance.
  An overhead inside that range must not be reported as an effect.
- **Medians and bootstrap intervals** instead of means, because a single
  interruption can make one run many times slower.

## Workloads
Each one is sensitive to a different kind of disturbance.

| Workload | What it would reveal |
|---|---|
| compute | core time taken away |
| memory | pressure on the shared cache and memory bus |
| faults | contention for the kernel's memory counters |
| publish | the shared cache line moving between cores |

## Results from the development machine
Virtual machine, 4 vCPUs, Intel Xeon at 2.80 GHz, Linux 6.18, no isolated cores.
Overhead as median, with the 95% interval in brackets.

| Workload | every 2 µs (40 rounds) | every 10 µs (40 rounds) | non-stop (20 rounds) |
|---|---|---|---|
| compute | -0.04% (-0.15 to +0.11) | +0.11% (-0.15 to +0.41) | -0.12% (-0.27 to +0.10) |
| memory | -0.53% (-2.10 to +0.60) | +0.36% (-0.59 to +1.17) | +0.38% (-0.25 to +1.50) |
| faults | **+8.64%** (+7.12 to +9.41) | **+2.90%** (+1.92 to +4.11) | **+15.12%** (+13.29 to +27.82) |
| publish | **+12.07%** (+10.80 to +13.24) | +1.11% (-0.19 to +2.17) | **+19.62%** (+0.86 to +20.64) |

## What this means
- Ordinary computation and random memory reads show **no measurable overhead**, even with non-stop sampling.
- Two worst cases do have a cost. `faults` does nothing but ask the
  kernel for memory, while the monitor keeps reading the counters that this updates.
  `publish` does nothing but write to the line that the monitor keeps reading. At
  3.6 ns per update, 12% is about 0.4 ns.
- The cost falls with the sampling rate. For programs that allocate heavily,
  use `--interval-us 10`.

These figures belong to one shared virtual machine. Run the benchmark on your
own machine, and quote those results together with the machine they came from.

## Rejected
- **Comparing against running the program directly:** it would also measure the
  effect of pinning.
- **Reporting only the best run:** hides exactly the interference of interest.
