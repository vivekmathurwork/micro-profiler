#include <cstdio>
#include <exception>

#include "cli.h"
#include "cpu.h"

namespace {

constexpr int kProfilerFailed = 125;

void show_cpus(const std::vector<coreprobe::CpuInfo>& cpus, const coreprobe::CpuPair& pair) {
    std::printf("cpu  socket  core  allowed  isolated  role\n");
    for (const auto& cpu : cpus) {
        const char* role = cpu.id == pair.executor  ? "program"
                           : cpu.id == pair.monitor ? "monitor"
                                                    : "";
        std::printf("%3d  %6d  %4d  %-7s  %-8s  %s\n", cpu.id, cpu.package, cpu.core,
                    cpu.allowed ? "yes" : "no", cpu.isolated ? "yes" : "no", role);
    }
    if (pair.shares_core) std::printf("\nBoth CPUs are hyper-threads of one physical core.\n");
    if (!pair.isolated) std::printf("\nThe chosen CPUs are not isolated from other tasks.\n");
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const coreprobe::Options options = coreprobe::parse_options(argc, argv);
        if (options.help) {
            std::fputs(coreprobe::usage_text(), stdout);
            return 0;
        }
        const auto cpus = coreprobe::read_topology();
        const auto pair = coreprobe::choose_cpus(cpus, options.executor_cpu, options.monitor_cpu);
        show_cpus(cpus, pair);
        return 0;
    } catch (const coreprobe::UsageError& error) {
        std::fprintf(stderr, "coreprobe: %s\n\n%s", error.what(), coreprobe::usage_text());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "coreprobe: %s\n", error.what());
    }
    return kProfilerFailed;
}
