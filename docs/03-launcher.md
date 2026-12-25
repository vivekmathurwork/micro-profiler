# Stage 3: launching the program

**Goal:** run any program, unmodified, on its own core, and always clean up.

## Decisions

### `fork` + `exec` instead of `dlopen`
The original plan listed both. Loading code as a plugin puts it in the
profiler's address space, where a crash takes the profiler down, memory
readings mix the two, and `SIGKILL` cannot stop one without the other. A
separate process avoids all three, and works for any language. The price is a
few hundred microseconds of process start-up, which happens before `main`.

### The child pins itself, then waits at a gate
The child sets its affinity *before* `exec`, so not one instruction of the
program runs on the wrong core. It then blocks on a pipe. This gives the monitor
time to open its files and allocate its buffer. Sampling therefore covers the
program from its first instructions, including dynamic linking.

### A close-on-exec pipe reports launch failures
After `fork`, "file not found" happens inside the child. The child holds a pipe
marked close-on-exec. If `exec` succeeds, the kernel closes it and the parent
reads end-of-file. If it fails, the child writes `errno`. This separates "could
not run" (126/127) from "ran and returned 127", and it marks the exact moment
when the new program starts.

### Its own process group
`kill(-pgid)` then reaches the program and its children together. Two details follow:
- On a terminal, the group must be made the foreground group. Otherwise the
  program is stopped when it reads the keyboard.
- Background processes that the program leaves behind are killed when it exits.
  They would otherwise keep running on the measured core and spoil the next run.

### The program cannot outlive the profiler
`PR_SET_PDEATHSIG` makes the kernel kill the program if the profiler dies, even
by `SIGKILL`, when no cleanup code can run. (The kernel clears this setting for
set-user-ID programs.)

### The zombie is kept until the numbers are read
`waitid(..., WNOWAIT)` detects the exit without reaping. The process ID cannot be
reused in the meantime, so the final CPU reading and the group kill are certain
to refer to the right process.

## Limits
- A program can change its own affinity, or leave its process group with `setsid`.
- coreprobe is a measuring tool, **not a sandbox**. Do not use it to contain
  hostile code.
