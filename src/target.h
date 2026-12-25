// Starts the program under test in its own pinned process and reaps it.
#pragma once

#include <sys/types.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace coreprobe {

// The program could not be started. exit_code follows the shell convention.
struct LaunchError : std::runtime_error {
    LaunchError(const std::string& message, int code)
        : std::runtime_error(message), exit_code(code) {}
    int exit_code;
};

struct ExitInfo {
    int exit_code = 0;    // valid when signal is 0
    int signal = 0;       // the signal that ended the program, or 0
    std::uint64_t peak_rss_bytes = 0;  // tracked by the kernel, not by sampling
    long voluntary_switches = 0;       // the program blocked or slept
    long involuntary_switches = 0;     // something else took its core
    long minor_faults = 0;
    long major_faults = 0;

    // What a shell would report as $?.
    int shell_code() const { return signal != 0 ? 128 + signal : exit_code; }
};

class Target {
public:
    // Forks a child that pins itself to `cpu` and then waits at a gate.
    Target(const std::vector<std::string>& command, int cpu, int telemetry_fd);
    // Kills and reaps the program if it is still there.
    ~Target();
    Target(const Target&) = delete;
    Target& operator=(const Target&) = delete;

    pid_t pid() const { return pid_; }

    // Opens the gate and returns once the new program image is in place.
    // Throws LaunchError if it could not be executed.
    void start();

    // The process CPU clock: all threads, including the work before start(). It
    // moves in steps while the program is running; see cpu_time.h.
    std::uint64_t cpu_clock_ns() const;

    // True once the program has ended. Never blocks.
    bool has_exited() const;
    // Blocks until the program ends. Returns false if a signal arrives first.
    bool wait() const;

    // Sends SIGKILL to the program and everything in its process group.
    void kill_group() const;

    // Collects the exit status. Processes left in the group are killed.
    ExitInfo reap();

private:
    bool exited(int extra_flags) const;
    void give_terminal_to(pid_t group) const;

    pid_t pid_ = -1;
    int gate_fd_ = -1;
    int exec_error_fd_ = -1;
    clockid_t cpu_clock_ = 0;
    bool owns_terminal_ = false;
    std::string name_;
};

}  // namespace coreprobe
