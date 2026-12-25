#include "cli.h"

#include <getopt.h>

#include <cerrno>
#include <climits>
#include <cstdlib>

namespace coreprobe {
namespace {

long parse_number(const char* option, const char* text, long min, long max) {
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < min || value > max) {
        throw UsageError(std::string(option) + ": expected a whole number from " +
                         std::to_string(min) + " to " + std::to_string(max) + ", got '" + text +
                         "'");
    }
    return value;
}

}  // namespace

const char* usage_text() {
    return "Usage: coreprobe [options] [--] program [arguments]\n"
           "\n"
           "Runs a program on one CPU core and observes it from another.\n"
           "\n"
           "Core placement\n"
           "  --exec-cpu N       CPU for the program (default: chosen for you)\n"
           "  --mon-cpu N        CPU for the monitor (default: chosen for you)\n"
           "  --show-cpus        print the CPU layout and the chosen pair, then exit\n"
           "\n"
           "Sampling\n"
           "  -i, --interval-us N  time between samples (default: 2; 0: as fast as possible)\n"
           "  --max-samples N    samples to keep, 40 bytes each (default: 4000000)\n"
           "  --no-monitor       run and pin the program, but do not sample it (baseline)\n"
           "\n"
           "Watchdog (kills the program and its process group)\n"
           "  --timeout-ms N     limit on wall time\n"
           "  --max-rss-mb N     limit on resident memory, in MiB\n"
           "\n"
           "Output\n"
           "  -o, --output FILE  trace file (default: trace.csv)\n"
           "  --no-trace         do not write a trace\n"
           "  --json FILE        also write the summary as JSON\n"
           "  -q, --quiet        do not print the summary\n"
           "\n"
           "  -h, --help         show this text\n"
           "\n"
           "Exit code: the program's own; 128+N if signal N ended it; 124 if the watchdog\n"
           "did; 125 if coreprobe failed; 126 or 127 if the program could not be started.\n";
}

Options parse_options(int argc, char** argv) {
    enum { kExecCpu = 256, kMonCpu, kShowCpus, kMaxSamples, kNoMonitor, kNoTrace, kJson, kTimeout, kMaxRss };
    static const option kLong[] = {
        {"exec-cpu", required_argument, nullptr, kExecCpu},
        {"mon-cpu", required_argument, nullptr, kMonCpu},
        {"show-cpus", no_argument, nullptr, kShowCpus},
        {"interval-us", required_argument, nullptr, 'i'},
        {"max-samples", required_argument, nullptr, kMaxSamples},
        {"no-monitor", no_argument, nullptr, kNoMonitor},
        {"timeout-ms", required_argument, nullptr, kTimeout},
        {"max-rss-mb", required_argument, nullptr, kMaxRss},
        {"output", required_argument, nullptr, 'o'},
        {"no-trace", no_argument, nullptr, kNoTrace},
        {"json", required_argument, nullptr, kJson},
        {"quiet", no_argument, nullptr, 'q'},
        {"help", no_argument, nullptr, 'h'},
        {nullptr, 0, nullptr, 0},
    };

    Options options;
    opterr = 0;
    int choice = 0;
    while ((choice = getopt_long(argc, argv, "+:hi:o:q", kLong, nullptr)) != -1) {
        switch (choice) {
            case kExecCpu:
                options.executor_cpu =
                    static_cast<int>(parse_number("--exec-cpu", optarg, 0, 1023));
                break;
            case kMonCpu:
                options.monitor_cpu = static_cast<int>(parse_number("--mon-cpu", optarg, 0, 1023));
                break;
            case kShowCpus:
                options.show_cpus = true;
                break;
            case 'i':
                options.interval_ns =
                    static_cast<std::uint64_t>(parse_number("--interval-us", optarg, 0, 1'000'000)) *
                    1000;
                break;
            case kMaxSamples:
                options.max_samples = static_cast<std::size_t>(
                    parse_number("--max-samples", optarg, 1, 1'000'000'000));
                break;
            case kNoMonitor:
                options.no_monitor = true;
                break;
            case kTimeout:
                options.timeout_ns = static_cast<std::uint64_t>(parse_number(
                                         "--timeout-ms", optarg, 1, 1'000'000'000)) *
                                     1'000'000;
                break;
            case kMaxRss:
                options.max_rss_bytes = static_cast<std::uint64_t>(parse_number(
                                            "--max-rss-mb", optarg, 1, 1'000'000'000))
                                        << 20;
                break;
            case 'o':
                options.trace_path = optarg;
                break;
            case kNoTrace:
                options.trace_path.clear();
                break;
            case kJson:
                options.json_path = optarg;
                break;
            case 'q':
                options.quiet = true;
                break;
            case 'h':
                options.help = true;
                return options;
            case ':':
                throw UsageError(std::string(argv[optind - 1]) + " needs a value");
            default:
                throw UsageError("unknown option " + std::string(argv[optind - 1]));
        }
    }
    options.command.assign(argv + optind, argv + argc);
    if (options.command.empty() && !options.show_cpus) {
        throw UsageError("no program given");
    }
    if (options.no_monitor && (options.timeout_ns != 0 || options.max_rss_bytes != 0)) {
        throw UsageError("the watchdog is part of the monitor, so limits need it running");
    }
    return options;
}

}  // namespace coreprobe
