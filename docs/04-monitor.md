# Stage 4: the sampling monitor

**Goal:** record time, state, memory and CPU use every couple of microseconds
without the program noticing.

## Decisions

### CPU time comes from the process CPU clock, not `/proc/<pid>/stat`
The original plan read CPU ticks from `/proc/<pid>/stat`. Those usually advance
in steps of 10 ms, so thousands of samples in a row would show the same number.
`clock_gettime` on the process's own CPU clock returns nanoseconds and adds up all
threads. The CSV column is therefore `cpu_ns` instead of `cpu_ticks`.

The cost: to be exact, the kernel briefly takes the run-queue lock of the core on
which the program is running. This is one of the ways in which observation is not
completely free, and it is included in the overhead measured in stage 6.

### Memory comes from `/proc/<pid>/statm` through an open descriptor
As planned: one `pread` at offset 0 per sample. The kernel updates its page
counters in batches, so a reading can lag slightly behind reality. How much
depends on the kernel version. `smaps_rollup` is exact but walks the page
tables and holds a lock that the program needs for its own memory operations.

The kernel's own peak value is printed next to the sampled one as a cross-check.
It is subject to similar batching, so either can be slightly the larger. It also
starts from the size of the small forked process, a few MiB, before `exec`.

### Samples go to memory that is already mapped
The buffer is allocated and touched in advance, so storing a sample is a plain
copy of 40 bytes. All sorting, formatting and disk writing happens after the
program ends.

The buffer is allocated *after* `fork`. The child begins as a copy of the
profiler, and the kernel would otherwise include 160 MB of buffer in the peak
memory of every program. A test guards this.

### When the buffer is full, keep the start and say so
The default of 4 million samples covers about 8 seconds at 2 µs. After that, peak
memory is still tracked, but no more samples are stored, and the summary prints
a warning with the number dropped. For longer runs raise `--interval-us`.

### Fixed points in time instead of fixed pauses
The loop aims for start + N × interval, so the cost of a sample does not add to
the interval. After a delay it carries on from the current time. Rushing through
the missed samples would only produce a burst of nearly identical ones.

The monitor spins because sleeping is too coarse: a timer wake-up commonly
takes tens of microseconds.

### `PAUSED` leaves a marker
One sample records the change to `PAUSED`, then recording stops. The gap is
visible in the trace, and the phase table leaves it out.

### The main thread may end before the program does
`/proc/<pid>/statm` describes the main thread and reads zero after
`pthread_exit`. The monitor then switches to a thread that is still alive.

## Reading a sample correctly
- The fields of one row are read one after another, within about a microsecond.
  They are not a single instant.
- `gap: max` in the summary shows the longest period with no sample. Inside a
  virtual machine, gaps of a millisecond can appear even when Linux reports no
  interruptions, because the host paused the virtual CPU.
- Changes shorter than the interval can be missed. The summary shows how many
  updates were published and how many were seen individually.

## Rejected
- **`ptrace`:** stops the program at every event.
- **`perf_event_open`:** hardware counters would be a good extension, but most
  virtual machines do not provide them.
- **Binary trace files:** smaller, but CSV opens in anything. Formatting happens
  after the run, so it does not affect the measurement.
