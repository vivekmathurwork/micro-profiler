// Turns a finished run into a trace file and a summary.
#pragma once

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "cpu.h"
#include "monitor.h"
#include "target.h"

namespace coreprobe {

struct PhaseStats {
    std::uint64_t time_ns = 0;
    std::uint64_t cpu_ns = 0;
    std::uint64_t peak_rss_bytes = 0;
    std::uint64_t samples = 0;
};

// Gaps between neighbouring samples, leaving out pauses.
struct IntervalStats {
    std::uint64_t median_ns = 0;
    std::uint64_t p99_ns = 0;
    std::uint64_t max_ns = 0;
};

std::map<std::uint32_t, PhaseStats> phase_stats(const SampleBuffer& samples);
IntervalStats interval_stats(const SampleBuffer& samples);

// Opened before the run, so that a bad path fails early instead of after it.
class OutputFile {
public:
    explicit OutputFile(const std::string& path);
    ~OutputFile();
    OutputFile(const OutputFile&) = delete;
    OutputFile& operator=(const OutputFile&) = delete;

    void write(const std::string& text);

private:
    std::string path_;
    int fd_ = -1;
    bool truncated_ = false;
};

void write_csv(OutputFile& file, const SampleBuffer& samples);

struct RunReport {
    std::vector<std::string> command;
    CpuPair cpus;
    ExitInfo exit;
    MonitorResult monitor;
    std::uint64_t cpu_ns = 0;
    std::uint64_t samples = 0;
    IntervalStats intervals;
    std::map<std::uint32_t, PhaseStats> phases;
};

void print_summary(std::FILE* out, const RunReport& report);
std::string summary_json(const RunReport& report);

}  // namespace coreprobe
