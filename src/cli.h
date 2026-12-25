// Command line options.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace coreprobe {

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Options {
    bool help = false;
    bool show_cpus = false;
    std::optional<int> executor_cpu;
    std::optional<int> monitor_cpu;
    std::uint64_t interval_ns = 2000;
    std::size_t max_samples = 4'000'000;
    std::string trace_path = "trace.csv";  // empty means no trace
    std::string json_path;                 // empty means no JSON summary
    std::uint64_t timeout_ns = 0;          // 0 means no limit
    std::uint64_t max_rss_bytes = 0;       // 0 means no limit
    bool quiet = false;
    bool no_monitor = false;
    std::vector<std::string> command;  // the program and its arguments
};

Options parse_options(int argc, char** argv);
const char* usage_text();

}  // namespace coreprobe
