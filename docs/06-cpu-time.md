# Stage 6: CPU time that is finer than the scheduler tick

**Goal:** make the `cpu_ns` column meaningful at the scale of microseconds.

## The problem, found while checking the numbers
Stage 4 replaced the coarse ticks of `/proc/<pid>/stat` with the process CPU
clock, on the assumption that a nanosecond clock advances smoothly. The trace of
a program in a busy loop showed otherwise. The value stood still for 4 ms, then
jumped by 4 ms.

The unit is nanoseconds, but the kernel only updates its books at certain
moments: at a timer tick, and when a thread leaves the core. A process that reads
its *own* clock gets an update first. A process that reads someone else's gets the
last recorded value.

A second symptom had the same cause: short programs appeared to use slightly more than
100% of a core, because the CPU time spent on launching them had not been
recorded yet when the program started.

## The solution: work backwards from the updates
The program is pinned to one core. Leaving that core always causes an update.
So between two updates there is at most one "off, then on" change, and the
running part always touches the *second* update. Therefore, for any time `t`
between them:

    cpu(t) = max(previous value, next value - (next time - t))

Example: an update at 400 µs reports 400, the next one at 900 µs reports 600. The
program ran for the last 200 µs before the second update, so it was asleep from
400 to 700 and busy from 700 to 900.

The monitor stores each change of the clock with its time. After the program has
ended, `rebuild_cpu_time` fills in every sample. The sampling loop does no extra
system calls, and the program is not disturbed.

## How it is tested
- A unit test covers sleeping, a tick, the exit and the launch correction, with
  values worked out by hand.
- An integration test runs a program that alternates 1 ms of work with 1 ms of
  sleep. The phase table must attribute the CPU time to the busy phase.

## Limits
- The accuracy is one sampling interval at best, because that is when an update is noticed.
- The reasoning needs all threads to be on one core. A program that changes its
  own affinity gets correct totals but approximate values in between.

## Rejected
- **`perf_event_open` with the task clock:** exact, but reading a counter that is active
  on another core sends that core an interrupt, here up to 500,000 per second.
- **Asking the program to report its CPU time:** needs instrumentation and a
  system call in the program's hot path.
- **Straight-line interpolation:** simple, but wrong whenever the program sleeps.
