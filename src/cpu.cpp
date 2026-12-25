#include "cpu.h"

#include <sched.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <fstream>
#include <stdexcept>
#include <system_error>

namespace coreprobe {
namespace {

const std::string kCpuRoot = "/sys/devices/system/cpu/";

std::string read_line(const std::string& path) {
    std::ifstream file(path);
    std::string line;
    std::getline(file, line);
    return line;
}

int read_int(const std::string& path, int fallback) {
    std::ifstream file(path);
    int value = 0;
    return file >> value ? value : fallback;
}

bool contains(const std::vector<int>& list, int value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

bool same_core(const CpuInfo& a, const CpuInfo& b) {
    return a.package == b.package && a.core == b.core;
}

// Lower is better. The weights are powers of two, so each rule outranks all of
// the rules below it together.
int pair_penalty(const CpuInfo& executor, const CpuInfo& monitor) {
    int penalty = 0;
    if (same_core(executor, monitor)) penalty += 8;          // they would share execution units
    if (executor.package != monitor.package) penalty += 4;   // the shared struct would cross sockets
    if (executor.id == 0) penalty += 2;                      // CPU 0 tends to handle interrupts
    if (monitor.id == 0) penalty += 1;
    return penalty;
}

}  // namespace

std::vector<int> parse_cpu_list(const std::string& text) {
    std::vector<int> cpus;
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t comma = std::min(text.find(',', pos), text.size());
        const std::string part = text.substr(pos, comma - pos);
        pos = comma + 1;
        if (part.empty()) continue;
        const size_t dash = part.find('-');
        const int first = std::stoi(part.substr(0, dash));
        const int last = dash == std::string::npos ? first : std::stoi(part.substr(dash + 1));
        for (int cpu = first; cpu <= last; ++cpu) cpus.push_back(cpu);
    }
    return cpus;
}

std::vector<CpuInfo> read_topology() {
    cpu_set_t mask;
    CPU_ZERO(&mask);
    if (sched_getaffinity(0, sizeof mask, &mask) != 0) {
        throw std::system_error(errno, std::generic_category(), "sched_getaffinity");
    }
    const std::vector<int> isolated = parse_cpu_list(read_line(kCpuRoot + "isolated"));

    std::vector<CpuInfo> cpus;
    for (int id : parse_cpu_list(read_line(kCpuRoot + "online"))) {
        const std::string topology = kCpuRoot + "cpu" + std::to_string(id) + "/topology/";
        CpuInfo cpu;
        cpu.id = id;
        cpu.package = read_int(topology + "physical_package_id", 0);
        cpu.core = read_int(topology + "core_id", id);
        cpu.allowed = id < CPU_SETSIZE && CPU_ISSET(id, &mask);
        cpu.isolated = contains(isolated, id);
        cpus.push_back(cpu);
    }
    return cpus;
}

CpuPair choose_cpus(const std::vector<CpuInfo>& cpus, std::optional<int> executor,
                    std::optional<int> monitor) {
    for (const auto& wanted : {executor, monitor}) {
        if (wanted && std::none_of(cpus.begin(), cpus.end(),
                                   [&](const CpuInfo& c) { return c.id == *wanted; })) {
            throw std::runtime_error("CPU " + std::to_string(*wanted) + " is not online");
        }
    }
    if (executor && monitor && *executor == *monitor) {
        throw std::runtime_error("the program and the monitor need different CPUs");
    }

    // isolcpus= removes CPUs from the default affinity mask, so isolated CPUs
    // have to be considered even though they are not marked as allowed.
    const auto search = [&](bool isolated_only) {
        const CpuInfo* best_executor = nullptr;
        const CpuInfo* best_monitor = nullptr;
        int best = INT_MAX;
        const auto usable = [&](const CpuInfo& c, std::optional<int> wanted) {
            if (wanted) return c.id == *wanted;
            return isolated_only ? c.isolated : c.allowed;
        };
        for (const CpuInfo& e : cpus) {
            if (!usable(e, executor)) continue;
            for (const CpuInfo& m : cpus) {
                if (m.id == e.id || !usable(m, monitor)) continue;
                const int penalty = pair_penalty(e, m);
                if (penalty < best) {
                    best = penalty;
                    best_executor = &e;
                    best_monitor = &m;
                }
            }
        }
        std::optional<CpuPair> pair;
        if (best_executor) {
            pair = CpuPair{best_executor->id, best_monitor->id,
                           same_core(*best_executor, *best_monitor),
                           best_executor->isolated && best_monitor->isolated};
        }
        return pair;
    };

    // Two hyper-threads of one isolated core are worse than two ordinary cores.
    const auto isolated = search(true);
    if (isolated && !isolated->shares_core) return *isolated;
    if (const auto ordinary = search(false)) return *ordinary;
    if (isolated) return *isolated;
    throw std::runtime_error("two CPUs are needed, but fewer are available to this process");
}

void pin_to_cpu(int cpu) {
    cpu_set_t mask;
    CPU_ZERO(&mask);
    CPU_SET(cpu, &mask);
    if (sched_setaffinity(0, sizeof mask, &mask) != 0) {
        throw std::system_error(errno, std::generic_category(),
                                "cannot pin to CPU " + std::to_string(cpu));
    }
}

}  // namespace coreprobe
