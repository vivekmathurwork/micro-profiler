// CPU topology discovery, core selection and pinning.
#pragma once

#include <optional>
#include <string>
#include <vector>

namespace coreprobe {

struct CpuInfo {
    int id = 0;
    int package = 0;        // physical socket
    int core = 0;           // physical core within the socket
    bool allowed = false;   // in this process's affinity mask
    bool isolated = false;  // removed from the scheduler with isolcpus=
};

struct CpuPair {
    int executor = 0;
    int monitor = 0;
    bool shares_core = false;  // hyper-threads of one physical core
    bool isolated = false;     // both CPUs are isolated
};

// Parses the kernel's CPU list format, for example "0-3,8,10-11".
std::vector<int> parse_cpu_list(const std::string& text);

// Reads every online CPU from sysfs.
std::vector<CpuInfo> read_topology();

// Picks a CPU for the program under test and one for the monitor. A CPU given
// by the caller is always honoured. Throws if no valid pair exists.
CpuPair choose_cpus(const std::vector<CpuInfo>& cpus, std::optional<int> executor,
                    std::optional<int> monitor);

// Pins the calling thread to one CPU. Throws std::system_error on failure.
void pin_to_cpu(int cpu);

}  // namespace coreprobe
