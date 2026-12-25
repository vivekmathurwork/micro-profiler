# Questions and answers about the design

Good preparation for explaining the project. Each answer has a longer version in
the numbered notes.

**What does it do, in one sentence?**
It runs a program on one core and samples its memory, CPU time and state from
another core every 2 µs, so that measuring barely affects what is being measured.

**Why two cores? Why not a thread or a signal handler inside the program?**
Anything inside the program uses its core time, its caches and its memory. A
monitor on another core avoids most of that.

**Is the disturbance really zero?**
No. The cores share the L3 cache and memory bandwidth, reading the shared struct
moves a cache line between cores, and reading memory statistics touches kernel
counters that the program updates. The benchmark finds nothing measurable for
ordinary computation, and roughly 9% and 12% in two deliberately bad cases.

**How do you know that a difference is real and not noise?**
The benchmark also compares two identical set-ups. An overhead only counts if it
stands out from that.

**What is a torn read, and how do you prevent it?**
Reading the new phase together with the old value. A sequence lock prevents it:
the writer makes a counter odd, writes, and makes it even again. The reader
retries if the counter was odd or changed.

**Why not a mutex?**
The monitor could be interrupted while holding it, and the program would have to
wait. With a sequence lock the writer never waits.

**What are the memory barriers for?**
Without them, the compiler or the CPU could make the data visible before the
counter turns odd, or after it turns even. x86 rarely reorders stores, ARM does,
and compilers do on both.

**Why `fork`/`exec` and not `dlopen`?**
A crash or a kill must not take the profiler down, and the memory readings must
belong to the program alone.

**Why is CPU time reconstructed?**
From outside, a running process's CPU clock only moves at timer ticks and context
switches. Because the program is pinned to one core, the time between two
updates is "off, then on" at most once, so the values in between follow from the
next update.

**Why is the sample buffer allocated after `fork`?**
The child starts as a copy of the parent. The kernel would count the 160 MB
buffer in the peak memory of the program.

**What if the profiler itself is killed?**
The kernel kills the program (`PR_SET_PDEATHSIG`). The shared memory has no name
any more, so it disappears with the last process using it.

**What does it miss?**
Changes shorter than the sampling interval. The sequence counter shows how many
updates there were, and the summary compares that with how many were seen.

**How is this different from `perf`?**
`perf` answers "which functions use the time?" by interrupting the program and
recording where it is. This tool answers "how do memory, CPU use and state
develop over time?" and leaves the program alone. They complement each other.

**What would you add next?**
Hardware counters through `perf_event_open`, such as instructions and cache
misses, on machines that provide them. Then memory and CPU time for the whole
process tree.
