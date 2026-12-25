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
           "  -h, --help         show this text\n";
}

Options parse_options(int argc, char** argv) {
    enum { kExecCpu = 256, kMonCpu, kShowCpus };
    static const option kLong[] = {
        {"exec-cpu", required_argument, nullptr, kExecCpu},
        {"mon-cpu", required_argument, nullptr, kMonCpu},
        {"show-cpus", no_argument, nullptr, kShowCpus},
        {"help", no_argument, nullptr, 'h'},
        {nullptr, 0, nullptr, 0},
    };

    Options options;
    opterr = 0;
    int choice = 0;
    while ((choice = getopt_long(argc, argv, "+:h", kLong, nullptr)) != -1) {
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
    return options;
}

}  // namespace coreprobe
