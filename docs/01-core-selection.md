# Stage 1: core selection and pinning

**Goal:** give the program under test one physical core and the monitor another.

## Decisions

### The program does not go on CPU 0 by default
The original plan put the program on CPU 0. On most Linux machines CPU 0 boots
first and tends to receive device interrupts and kernel housekeeping, so it is
often the noisiest choice. coreprobe looks at every CPU and avoids 0 when it
can. `--exec-cpu 0 --mon-cpu 1` restores the original layout.

### The two CPUs must be different physical cores
Linux numbers hyper-threads as separate CPUs. If CPU 0 and CPU 1 are threads of
one core, a busy monitor competes with the program for execution units and L1/L2
cache, which is exactly the disturbance this project is meant to avoid. Core
IDs come from `/sys/devices/system/cpu/cpu*/topology`.

### Prefer the same socket
The two processes share a cache line. Within a socket it moves through the
shared cache. Across sockets it uses the much slower interconnect.

### Rules are scored, and tested without hardware
`choose_cpus` is a pure function from a CPU list to a pair. Each rule has a
power-of-two penalty, so a more important rule always wins over all lesser
ones. Unit tests feed it made-up machines (two sockets, hyper-threads, isolated
cores) that the build machine does not have.

## Pinning is not isolation

`sched_setaffinity` keeps *this* process on a core. It does not keep other
tasks, interrupts or the scheduler tick off it. That takes boot parameters:

| Parameter | What it removes from the core |
|---|---|
| `isolcpus=` | ordinary tasks placed by the scheduler |
| `nohz_full=` | most periodic scheduler ticks |
| `irqaffinity=` | device interrupts (lists the CPUs that *keep* them) |

When isolated CPUs exist, coreprobe picks them automatically. They are missing
from a process's default affinity mask, so the code considers them separately.
Even isolated cores share the L3 cache and memory bandwidth. The accurate claim
is "low, measured overhead", not "zero disturbance". Stage 6 measures it.

## Rejected
- **cgroup cpusets:** stronger control, but they need root and depend on the distribution.
- **libnuma / hwloc:** good libraries, but a few sysfs reads are enough here.
