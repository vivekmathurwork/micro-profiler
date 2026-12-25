# Stage 5: watchdog and clean shutdown

**Goal:** stop programs that hang or use too much memory, keep the samples, and
leave nothing behind.

## Decisions

### The watchdog is part of the sampling loop
The loop already has the time and the memory reading, so enforcing the limits
takes two comparisons per sample. A separate watchdog thread would need a third
core, or would have to interrupt the monitor.

### Limits do not depend on what the program reports
They are checked before the published state is looked at. A program that reports
`PAUSED` or `DONE` and then hangs is still killed. Tests cover both cases.

### The whole process group is killed
Killing only the main process would leave its children running.

### Detection takes microseconds, death takes longer
The original plan said a program could be terminated "within microseconds". The
*decision* is that fast. After `kill()`, the kernel still has to interrupt the
other core and dismantle the process. On the development machine its memory was
gone roughly 50 to 100 µs after detection. coreprobe prints this figure for
every kill, so nobody has to take it on trust.

### Interrupting coreprobe keeps the data
Ctrl-C, `SIGTERM` and `SIGHUP` set a flag that the loop checks. The program is
killed and the trace is written as usual. The handler does nothing else because
few functions are safe to call inside one.

### Exit codes follow `timeout(1)`
The program's own code passes through. 124 means that the watchdog stopped it,
125 that coreprobe failed, and 126/127 that the program could not be started.
Scripts can therefore tell the cases apart.

## Limits
- The memory limit covers the main process, not the sum of its children.
- Exceeding the limit is detected at the next sample, so a fast allocator
  overshoots by a few pages. A hard limit would need `RLIMIT_AS`, which counts address
  space rather than real memory, or a cgroup, which needs privileges.
- If the machine pauses the monitor's core, detection waits too.
