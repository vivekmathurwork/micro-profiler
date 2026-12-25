#include <cstdio>
#include <exception>

#include "cli.h"
#include "cpu.h"
#include "target.h"
#include "telemetry.h"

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

int run(const coreprobe::Options& options, const coreprobe::CpuPair& cpus) {
    coreprobe::SharedTelemetry telemetry;
    coreprobe::Target target(options.command, cpus.executor, telemetry.fd());
    coreprobe::pin_to_cpu(cpus.monitor);

    telemetry.data().status = COREPROBE_RUNNING;
    target.start();
    while (!target.wait()) {
    }
    return target.reap().shell_code();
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
        if (options.show_cpus) {
            show_cpus(cpus, pair);
            return 0;
        }
        return run(options, pair);
    } catch (const coreprobe::LaunchError& error) {
        std::fprintf(stderr, "coreprobe: %s\n", error.what());
        return error.exit_code;
    } catch (const coreprobe::UsageError& error) {
        std::fprintf(stderr, "coreprobe: %s\n\n%s", error.what(), coreprobe::usage_text());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "coreprobe: %s\n", error.what());
    }
    return kProfilerFailed;
}
