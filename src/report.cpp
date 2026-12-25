#include "report.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstring>
#include <system_error>

namespace coreprobe {
namespace {

const char* status_name(std::uint32_t status) {
    switch (status) {
        case COREPROBE_INIT: return "INIT";
        case COREPROBE_RUNNING: return "RUNNING";
        case COREPROBE_PAUSED: return "PAUSED";
        case COREPROBE_DONE: return "DONE";
        default: return "UNKNOWN";
    }
}

template <typename Integer>
void append(std::string& out, Integer value) {
    char digits[24];
    const auto end = std::to_chars(digits, digits + sizeof digits, value).ptr;
    out.append(digits, end);
}

std::string json_string(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            char escaped[8];
            std::snprintf(escaped, sizeof escaped, "\\u%04x", static_cast<unsigned>(c));
            out += escaped;
        } else {
            out += c;
        }
    }
    return out + '"';
}

double ms(std::uint64_t ns) { return static_cast<double>(ns) / 1e6; }
double us(std::uint64_t ns) { return static_cast<double>(ns) / 1e3; }
double mib(std::uint64_t bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); }

using Count = unsigned long long;  // matches %llu on every platform

}  // namespace

// The time between two samples belongs to the state seen at the first one.
std::map<std::uint32_t, PhaseStats> phase_stats(const SampleBuffer& samples) {
    std::map<std::uint32_t, PhaseStats> phases;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const Sample& sample = samples[i];
        if (sample.status != COREPROBE_RUNNING) continue;
        PhaseStats& phase = phases[sample.phase];
        ++phase.samples;
        phase.peak_rss_bytes = std::max(phase.peak_rss_bytes, sample.rss_bytes);
        if (i + 1 < samples.size()) {
            phase.time_ns += samples[i + 1].time_ns - sample.time_ns;
            phase.cpu_ns += samples[i + 1].cpu_ns - sample.cpu_ns;
        }
    }
    return phases;
}

IntervalStats interval_stats(const SampleBuffer& samples) {
    std::vector<std::uint64_t> gaps;
    gaps.reserve(samples.size());
    for (std::size_t i = 1; i < samples.size(); ++i) {
        if (samples[i - 1].status != COREPROBE_RUNNING) continue;
        gaps.push_back(samples[i].time_ns - samples[i - 1].time_ns);
    }
    IntervalStats stats;
    if (gaps.empty()) return stats;
    const auto at = [&](std::size_t index) {
        std::nth_element(gaps.begin(), gaps.begin() + static_cast<std::ptrdiff_t>(index),
                         gaps.end());
        return gaps[index];
    };
    stats.median_ns = at(gaps.size() / 2);
    stats.p99_ns = at(gaps.size() * 99 / 100);
    stats.max_ns = *std::max_element(gaps.begin(), gaps.end());
    return stats;
}

OutputFile::OutputFile(const std::string& path) : path_(path) {
    fd_ = open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    if (fd_ < 0) throw std::system_error(errno, std::generic_category(), "cannot write " + path);
}

OutputFile::~OutputFile() { close(fd_); }

void OutputFile::write(const std::string& text) {
    // Old contents go only now, so a run that never started destroys nothing.
    if (!truncated_) {
        const int ignored = ftruncate(fd_, 0);  // fails harmlessly on /dev/stdout
        (void)ignored;
        truncated_ = true;
    }
    std::size_t done = 0;
    while (done < text.size()) {
        const ssize_t count = ::write(fd_, text.data() + done, text.size() - done);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            throw std::system_error(errno, std::generic_category(), "cannot write " + path_);
        }
        done += static_cast<std::size_t>(count);
    }
}

void write_csv(OutputFile& file, const SampleBuffer& samples) {
    constexpr std::size_t kFlushAt = 1 << 20;
    std::string out;
    out.reserve(kFlushAt + 256);
    out += "timestamp_ns,status,phase,custom_val,rss_bytes,cpu_ns\n";
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const Sample& sample = samples[i];
        append(out, sample.time_ns);
        out += ',';
        out += status_name(sample.status);
        out += ',';
        append(out, sample.phase);
        out += ',';
        append(out, sample.value);
        out += ',';
        append(out, sample.rss_bytes);
        out += ',';
        append(out, sample.cpu_ns);
        out += '\n';
        if (out.size() >= kFlushAt) {
            file.write(out);
            out.clear();
        }
    }
    file.write(out);
}

void print_summary(std::FILE* out, const RunReport& r) {
    std::fprintf(out, "\n--- coreprobe: %s ", r.command.front().c_str());
    if (r.exit.signal != 0) {
        std::fprintf(out, "was ended by signal %d (%s) ---\n", r.exit.signal,
                     strsignal(r.exit.signal));
    } else {
        std::fprintf(out, "exited with code %d ---\n", r.exit.exit_code);
    }

    const char* reason = nullptr;
    switch (r.monitor.stop_reason) {
        case StopReason::kNone: break;
        case StopReason::kTimeout: reason = "time limit reached"; break;
        case StopReason::kMemory: reason = "memory limit exceeded"; break;
        case StopReason::kInterrupted: reason = "coreprobe was interrupted"; break;
    }
    if (reason != nullptr) {
        std::fprintf(out, "KILLED          %s at %.2f MiB; gone %.1f us after detection\n", reason,
                     mib(r.monitor.rss_at_stop_bytes), us(r.monitor.stop_latency_ns));
    }

    const double run = ms(r.monitor.run_ns);
    std::fprintf(out, "CPUs            program on %d, monitor on %d%s%s\n", r.cpus.executor,
                 r.cpus.monitor, r.cpus.isolated ? " (isolated)" : "",
                 r.cpus.shares_core ? " (WARNING: hyper-threads of one core)" : "");
    std::fprintf(out, "Wall time       %.3f ms\n", run);
    std::fprintf(out, "CPU time        %.3f ms (%.1f%% of one core)\n", ms(r.exit.cpu_ns),
                 run > 0 ? 100.0 * ms(r.exit.cpu_ns) / run : 0.0);
    std::fprintf(out, "Peak memory     %.2f MiB sampled, %.2f MiB according to the kernel\n",
                 mib(r.monitor.peak_rss_bytes), mib(r.exit.peak_rss_bytes));
    std::fprintf(out, "Samples         %llu, gap: median %.2f us, p99 %.2f us, max %.2f us\n",
                 static_cast<Count>(r.samples), us(r.intervals.median_ns), us(r.intervals.p99_ns),
                 us(r.intervals.max_ns));
    std::fprintf(out, "Interference    program lost its core %ld times, monitor %ld times\n",
                 r.exit.involuntary_switches, r.monitor.interruptions);
    if (r.monitor.updates_published > 0) {
        std::fprintf(out, "State updates   %llu published, %llu seen individually\n",
                     static_cast<Count>(r.monitor.updates_published),
                     static_cast<Count>(r.monitor.updates_seen));
    }
    if (r.monitor.dropped > 0) {
        std::fprintf(out,
                     "WARNING         the buffer filled up and %llu later samples were not kept;\n"
                     "                raise --interval-us or --max-samples to cover the whole run\n",
                     static_cast<Count>(r.monitor.dropped));
    }
    if (r.phases.size() > 1) {
        std::fprintf(out, "\n     phase      time ms       cpu ms    peak MiB     samples\n");
        for (const auto& [id, phase] : r.phases) {
            std::fprintf(out, "%10u %12.3f %12.3f %11.2f %11llu\n", id, ms(phase.time_ns),
                         ms(phase.cpu_ns), mib(phase.peak_rss_bytes),
                         static_cast<Count>(phase.samples));
        }
    }
}

std::string summary_json(const RunReport& r) {
    std::string out = "{\n  \"command\": [";
    for (std::size_t i = 0; i < r.command.size(); ++i) {
        if (i > 0) out += ", ";
        out += json_string(r.command[i]);
    }
    out += "]";
    const auto field = [&](const char* name, auto value) {
        out += ",\n  \"";
        out += name;
        out += "\": ";
        append(out, value);
    };
    field("executor_cpu", r.cpus.executor);
    field("monitor_cpu", r.cpus.monitor);
    field("exit_code", r.exit.exit_code);
    field("signal", r.exit.signal);
    field("wall_ns", r.monitor.run_ns);
    field("cpu_ns", r.exit.cpu_ns);
    field("peak_rss_sampled_bytes", r.monitor.peak_rss_bytes);
    field("peak_rss_kernel_bytes", r.exit.peak_rss_bytes);
    field("samples", r.samples);
    field("samples_dropped", r.monitor.dropped);
    field("loop_iterations", r.monitor.iterations);
    field("gap_median_ns", r.intervals.median_ns);
    field("gap_p99_ns", r.intervals.p99_ns);
    field("gap_max_ns", r.intervals.max_ns);
    field("updates_published", r.monitor.updates_published);
    field("updates_seen", r.monitor.updates_seen);
    field("program_involuntary_switches", r.exit.involuntary_switches);
    field("program_voluntary_switches", r.exit.voluntary_switches);
    field("program_minor_faults", r.exit.minor_faults);
    field("program_major_faults", r.exit.major_faults);
    field("monitor_involuntary_switches", r.monitor.interruptions);
    field("stop_latency_ns", r.monitor.stop_latency_ns);
    field("rss_at_stop_bytes", r.monitor.rss_at_stop_bytes);
    out += ",\n  \"stopped_by\": ";
    switch (r.monitor.stop_reason) {
        case StopReason::kNone: out += "null"; break;
        case StopReason::kTimeout: out += "\"timeout\""; break;
        case StopReason::kMemory: out += "\"memory\""; break;
        case StopReason::kInterrupted: out += "\"interrupt\""; break;
    }
    out += ",\n  \"phases\": [";
    bool first = true;
    for (const auto& [id, phase] : r.phases) {
        out += first ? "\n    {\"phase\": " : ",\n    {\"phase\": ";
        first = false;
        append(out, id);
        out += ", \"time_ns\": ";
        append(out, phase.time_ns);
        out += ", \"cpu_ns\": ";
        append(out, phase.cpu_ns);
        out += ", \"peak_rss_bytes\": ";
        append(out, phase.peak_rss_bytes);
        out += ", \"samples\": ";
        append(out, phase.samples);
        out += "}";
    }
    out += r.phases.empty() ? "]\n}\n" : "\n  ]\n}\n";
    return out;
}

}  // namespace coreprobe
