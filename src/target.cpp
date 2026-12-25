#include "target.h"

#include <fcntl.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <system_error>

#include "clock.h"
#include "coreprobe.h"

namespace coreprobe {
namespace {

[[noreturn]] void throw_errno(const char* what) {
    throw std::system_error(errno, std::generic_category(), what);
}

// Runs in the child between fork and exec, so it only makes async-signal-safe
// calls. An errno written to `error_fd` tells the parent what went wrong.
[[noreturn]] void run_child(char* const* argv, int cpu, int telemetry_fd, int gate_fd,
                            int error_fd, pid_t parent) {
    const auto fail = [&] {
        const int error = errno;
        const ssize_t ignored = write(error_fd, &error, sizeof error);
        (void)ignored;
        _exit(127);
    };

    setpgid(0, 0);
    // If the profiler dies, even by SIGKILL, the program must not run on.
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    if (getppid() != parent) _exit(127);

    cpu_set_t mask;
    CPU_ZERO(&mask);
    CPU_SET(cpu, &mask);
    if (sched_setaffinity(0, sizeof mask, &mask) != 0) fail();
    if (fcntl(telemetry_fd, F_SETFD, 0) != 0) fail();  // survive exec

    char go = 0;
    ssize_t got = 0;
    do {
        got = read(gate_fd, &go, 1);
    } while (got < 0 && errno == EINTR);
    if (got != 1) _exit(127);  // the profiler gave up before opening the gate

    execvp(argv[0], argv);
    fail();
    _exit(127);
}

}  // namespace

Target::Target(const std::vector<std::string>& command, int cpu, int telemetry_fd)
    : name_(command.at(0)) {
    std::vector<char*> argv;
    for (const std::string& word : command) argv.push_back(const_cast<char*>(word.c_str()));
    argv.push_back(nullptr);
    setenv(COREPROBE_FD_ENV, std::to_string(telemetry_fd).c_str(), 1);

    int gate[2];
    int exec_error[2];
    if (pipe2(gate, O_CLOEXEC) != 0) throw_errno("pipe2");
    if (pipe2(exec_error, O_CLOEXEC) != 0) {
        const int error = errno;
        close(gate[0]);
        close(gate[1]);
        errno = error;
        throw_errno("pipe2");
    }

    const pid_t parent = getpid();
    pid_ = fork();
    const int fork_error = errno;
    if (pid_ == 0) {
        close(gate[1]);
        run_child(argv.data(), cpu, telemetry_fd, gate[0], exec_error[1], parent);
    }
    close(gate[0]);
    close(exec_error[1]);
    gate_fd_ = gate[1];
    exec_error_fd_ = exec_error[0];
    if (pid_ < 0) {
        close(gate_fd_);
        close(exec_error_fd_);
        errno = fork_error;
        throw_errno("fork");
    }

    setpgid(pid_, pid_);  // also done by the child; whoever runs first wins
    clock_getcpuclockid(pid_, &cpu_clock_);

    // The program runs in its own process group. On a terminal it must be the
    // foreground group, or it would be stopped when it reads its input.
    if (isatty(STDIN_FILENO) && tcgetpgrp(STDIN_FILENO) == getpgrp()) {
        owns_terminal_ = true;
        give_terminal_to(pid_);
    }
}

Target::~Target() {
    if (pid_ > 0) {
        kill_group();
        while (!wait()) {
        }
        reap();
    }
    if (gate_fd_ >= 0) close(gate_fd_);
    if (exec_error_fd_ >= 0) close(exec_error_fd_);
}

void Target::give_terminal_to(pid_t group) const {
    // Taking the terminal back from the background raises SIGTTOU.
    struct sigaction ignore {};
    struct sigaction previous {};
    ignore.sa_handler = SIG_IGN;
    sigaction(SIGTTOU, &ignore, &previous);
    tcsetpgrp(STDIN_FILENO, group);
    sigaction(SIGTTOU, &previous, nullptr);
}

void Target::start() {
    const char go = 1;
    fcntl(exec_error_fd_, F_SETFL, O_NONBLOCK);
    if (write(gate_fd_, &go, 1) != 1) throw_errno("cannot start the program");

    // A successful exec closes the pipe, which reads as end of file. Spinning
    // instead of blocking avoids a wake-up delay, so sampling starts with the
    // first instructions of the new program.
    int error = 0;
    ssize_t got = 0;
    do {
        got = read(exec_error_fd_, &error, sizeof error);
    } while (got < 0 && (errno == EAGAIN || errno == EINTR));
    cpu_start_ns_ = read_clock(cpu_clock_);

    if (got > 0) {
        throw LaunchError("cannot run '" + name_ + "': " + std::strerror(error),
                          error == ENOENT ? 127 : 126);
    }
}

std::uint64_t Target::cpu_ns() const {
    const std::uint64_t now = read_clock(cpu_clock_);
    return now > cpu_start_ns_ ? now - cpu_start_ns_ : 0;
}

bool Target::exited(int extra_flags) const {
    // WNOWAIT leaves the zombie in place, so the pid cannot be reused and the
    // CPU clock stays readable until reap().
    siginfo_t info{};
    const int result =
        waitid(P_PID, static_cast<id_t>(pid_), &info, WEXITED | WNOWAIT | extra_flags);
    return result == 0 && info.si_pid == pid_;
}

bool Target::has_exited() const { return exited(WNOHANG); }
bool Target::wait() const { return exited(0); }

void Target::kill_group() const {
    // The group may not exist yet if the child has not run at all.
    if (kill(-pid_, SIGKILL) != 0) kill(pid_, SIGKILL);
}

ExitInfo Target::reap() {
    ExitInfo info;
    info.cpu_ns = cpu_ns();
    kill(-pid_, SIGKILL);  // background processes the program left behind

    int status = 0;
    rusage usage{};
    pid_t result = 0;
    do {
        result = wait4(pid_, &status, 0, &usage);
    } while (result < 0 && errno == EINTR);
    pid_ = -1;
    if (owns_terminal_) give_terminal_to(getpgrp());
    if (result < 0) throw_errno("wait4");

    if (WIFSIGNALED(status)) {
        info.signal = WTERMSIG(status);
    } else {
        info.exit_code = WEXITSTATUS(status);
    }
    info.peak_rss_bytes = static_cast<std::uint64_t>(usage.ru_maxrss) * 1024;
    info.voluntary_switches = usage.ru_nvcsw;
    info.involuntary_switches = usage.ru_nivcsw;
    info.minor_faults = usage.ru_minflt;
    info.major_faults = usage.ru_majflt;
    return info;
}

}  // namespace coreprobe
