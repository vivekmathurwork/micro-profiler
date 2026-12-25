# Stage 2: shared-memory telemetry

**Goal:** let the program publish its phase and a custom number for the price of
a few memory stores, and let the monitor read them without ever seeing half an
update.

## Decisions

### A sequence lock instead of separate atomics
The original plan stored each field in its own `std::atomic`. Each field is then
safe alone, but the *pair* is not: the monitor could read the new phase with the
old value and record a state that never existed.

With a sequence lock the writer makes a counter odd, stores the fields, then
makes it even. The reader copies the fields and retries if the counter was odd
or has changed. The writer never waits, which is the side that must stay fast.

The counter has a second use. It moves by two per update, so the monitor knows
how many updates were published in total. Any polling monitor misses changes
that are shorter than its sampling interval. This one can report that.

### The reader gives up after 64 attempts
A program killed in the middle of an update leaves the counter odd forever. An
unbounded retry loop would hang the monitor, and the watchdog with it.

### Compiler atomics instead of `std::atomic`
`coreprobe.h` has to work in both C and C++ programs. `std::atomic` and C11
`_Atomic` are different types with no guarantee of matching layout. The
`__atomic` builtins work on plain integers in both languages.

### The shared memory name is removed immediately
The original plan removed the POSIX object during teardown. If the profiler is
killed first, the object stays in `/dev/shm` until reboot. Here the name is
unlinked right after `shm_open`, and the program inherits the file descriptor.
The kernel frees the memory when the last process using it is gone.

### Its own cache line, with padding
The changing fields share one 64-byte line, so a snapshot is one cache transfer.
128 bytes of separation avoid false sharing, including through the adjacent-line
prefetcher on Intel CPUs.

### One publishing thread
Supporting several writers would need a lock in the program's hot path. The
restriction is documented in the header instead.

## Cost to be aware of
Polling is not free for the program. Each read by the monitor makes the program's
next store fetch the cache line back from the other core. This only
matters to programs that publish very frequently, and stage 6 measures it.

## How it is tested
A pinned child publishes 20 million matching pairs while the parent reads them.
The test requires zero mismatched pairs, no phase going backwards, and an exact
final update count. As a check on the test itself, the retry logic was removed
temporarily, and the test then reported torn reads.

## Rejected
- **Mutex or semaphore:** a stalled monitor could block the program.
- **Ring buffer of events:** loses nothing, but each update costs more, and a full
  buffer forces the program to wait or drop. Sampling suits a passive observer.
- **`memfd_create`:** never has a name at all and can be sealed against resizing.
  It is a good alternative. POSIX shared memory was kept to follow the design.
