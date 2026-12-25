// Command line options.
#pragma once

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
    std::vector<std::string> command;  // the program and its arguments
};

Options parse_options(int argc, char** argv);
const char* usage_text();

}  // namespace coreprobe
