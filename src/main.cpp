#include <cstdio>
#include <exception>
#include <optional>

#include "cli.h"
#include "cpu.h"
#include "monitor.h"
#include "report.h"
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

// The same launch and pinning, but nothing reads the program's state. The
// benchmark compares normal runs with this.
int run_unmonitored(coreprobe::Target& target) {
    target.start();
    while (!target.wait()) {
    }
    return target.reap().shell_code();
}

int run(const coreprobe::Options& options, const coreprobe::CpuPair& cpus) {
    coreprobe::SharedTelemetry telemetry;
    std::optional<coreprobe::OutputFile> trace;
    std::optional<coreprobe::OutputFile> json;
    if (!options.no_monitor) {
        if (!options.trace_path.empty()) trace.emplace(options.trace_path);
        if (!options.json_path.empty()) json.emplace(options.json_path);
    }

    // Fork before allocating the sample buffer. The child starts as a copy of
    // this process, and the kernel would count the buffer in its peak memory.
    coreprobe::Target target(options.command, cpus.executor, telemetry.fd());
    coreprobe::pin_to_cpu(cpus.monitor);
    if (options.no_monitor) return run_unmonitored(target);

    coreprobe::SampleBuffer samples(options.max_samples);
    coreprobe::MonitorOptions monitor_options;
    monitor_options.interval_ns = options.interval_ns;

    coreprobe::RunReport report;
    report.monitor = coreprobe::monitor(target, telemetry.data(), samples, monitor_options);
    report.exit = target.reap();

    // Everything slow happens after the program has finished.
    report.command = options.command;
    report.cpus = cpus;
    report.samples = samples.size();
    report.intervals = coreprobe::interval_stats(samples);
    report.phases = coreprobe::phase_stats(samples);
    if (!options.quiet) coreprobe::print_summary(stderr, report);
    if (trace) {
        coreprobe::write_csv(*trace, samples);
        if (!options.quiet) {
            std::fprintf(stderr, "\nTrace written to %s\n", options.trace_path.c_str());
        }
    }
    if (json) json->write(coreprobe::summary_json(report));
    return report.exit.shell_code();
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
