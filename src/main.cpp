#include <csignal>
#include <cstdio>
#include <exception>
#include <optional>

#include "cli.h"
#include "cpu.h"
#include "cpu_time.h"
#include "monitor.h"
#include "report.h"
#include "target.h"
#include "telemetry.h"

namespace {

constexpr int kStoppedByWatchdog = 124;
constexpr int kProfilerFailed = 125;

volatile std::sig_atomic_t g_interrupt = 0;

// Ctrl-C and friends end the program under test but keep the samples. They set
// a flag, because very little is safe to do inside a signal handler.
void catch_signals() {
    struct sigaction action {};
    action.sa_handler = [](int signal) { g_interrupt = signal; };
    for (const int signal : {SIGINT, SIGTERM, SIGHUP}) {
        struct sigaction current {};
        sigaction(signal, nullptr, &current);
        // Stay immune to signals the caller ignores, as nohup does with SIGHUP.
        if (current.sa_handler != SIG_IGN) sigaction(signal, &action, nullptr);
    }
}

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
        if (g_interrupt != 0) target.kill_group();
    }
    const coreprobe::ExitInfo exit = target.reap();
    return g_interrupt != 0 ? 128 + g_interrupt : exit.shell_code();
}

int run(const coreprobe::Options& options, const coreprobe::CpuPair& cpus) {
    coreprobe::SharedTelemetry telemetry;
    std::optional<coreprobe::OutputFile> trace;
    std::optional<coreprobe::OutputFile> json;
    if (!options.no_monitor) {
        if (!options.trace_path.empty()) trace.emplace(options.trace_path);
        if (!options.json_path.empty()) json.emplace(options.json_path);
    }

    catch_signals();

    // Fork before allocating the sample buffer. The child starts as a copy of
    // this process, and the kernel would count the buffer in its peak memory.
    coreprobe::Target target(options.command, cpus.executor, telemetry.fd());
    coreprobe::pin_to_cpu(cpus.monitor);
    if (options.no_monitor) return run_unmonitored(target);

    coreprobe::SampleBuffer samples(options.max_samples);
    coreprobe::CpuUpdateBuffer cpu_updates(1'000'000);
    coreprobe::MonitorOptions monitor_options;
    monitor_options.interval_ns = options.interval_ns;
    monitor_options.timeout_ns = options.timeout_ns;
    monitor_options.max_rss_bytes = options.max_rss_bytes;
    monitor_options.interrupt = &g_interrupt;

    coreprobe::RunReport report;
    report.monitor = 
        coreprobe::monitor(target, telemetry.data(), samples, cpu_updates, monitor_options);
    report.exit = target.reap();

    // Everything slow happens after the program has finished.
    report.command = options.command;
    report.cpus = cpus;
    report.cpu_ns = coreprobe::rebuild_cpu_time(samples, cpu_updates);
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

    switch (report.monitor.stop_reason) {
        case coreprobe::StopReason::kInterrupted:
            return 128 + g_interrupt;
        case coreprobe::StopReason::kTimeout:
        case coreprobe::StopReason::kMemory:
            return kStoppedByWatchdog;
        case coreprobe::StopReason::kNone:
            break;
    }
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
