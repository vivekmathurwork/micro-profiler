#!/usr/bin/env python3
"""End-to-end tests: run the real binary and check what it does.

Usage: integration.py BUILD_DIR
"""
import csv
import json
import os
import pty
import signal
import subprocess
import sys
import tempfile
import time
import unittest
import xml.etree.ElementTree

BUILD = os.path.abspath(sys.argv.pop(1)) if len(sys.argv) > 1 else os.path.abspath("build")
COREPROBE = os.path.join(BUILD, "coreprobe")
MISBEHAVE = os.path.join(BUILD, "misbehave")
PHASES = os.path.join(BUILD, "phases")
MIB = 1024 * 1024


def run(*args, **kwargs):
    kwargs.setdefault("timeout", 60)
    return subprocess.run([COREPROBE, *map(str, args)], capture_output=True, text=True, **kwargs)


def is_running(pid):
    """True for a live process, False for a missing one or a zombie."""
    try:
        with open(f"/proc/{pid}/stat") as stat:
            return stat.read().rsplit(")", 1)[1].split()[0] != "Z"
    except FileNotFoundError:
        return False


def wait_until(condition, seconds=5):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if condition():
            return True
        time.sleep(0.01)
    return False


class TempDirTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.dir = directory.name
        self.addCleanup(os.chdir, os.getcwd())
        os.chdir(self.dir)


class Launching(TempDirTest):
    def test_exit_codes_pass_through(self):
        self.assertEqual(run(MISBEHAVE, "exit", 0).returncode, 0)
        self.assertEqual(run(MISBEHAVE, "exit", 7).returncode, 7)

    def test_crash_is_reported_as_128_plus_signal(self):
        self.assertEqual(run(MISBEHAVE, "crash").returncode, 128 + signal.SIGSEGV)

    def test_launch_failures(self):
        missing = run("./does-not-exist")
        self.assertEqual(missing.returncode, 127)
        self.assertIn("No such file", missing.stderr)
        open("not-executable", "w").close()
        self.assertEqual(run("./not-executable").returncode, 126)

    def test_usage_errors(self):
        for args in ([], ["--exec-cpu"], ["--exec-cpu", "x", "true"], ["--nonsense", "true"]):
            self.assertEqual(run(*args).returncode, 125, args)

    def test_program_runs_on_the_requested_cpu(self):
        for executor, monitor in ((0, 1), (1, 0)):
            result = run("--exec-cpu", executor, "--mon-cpu", monitor, "--", MISBEHAVE, "cpu")
            self.assertEqual(result.stdout.strip(), str(executor))

    def test_arguments_and_stdin_reach_the_program(self):
        result = run("sh", "-c", 'cat; echo "$1"', "sh", "a  b", input="from stdin\n")
        self.assertEqual(result.stdout, "from stdin\na  b\n")

    def test_program_can_read_from_a_terminal(self):
        pid, terminal = pty.fork()
        if pid == 0:
            os.execv(COREPROBE, [COREPROBE, "sh", "-c", "read x; echo got-$x"])
        os.write(terminal, b"hello\n")
        output = b""
        try:
            while b"got-hello" not in output:
                output += os.read(terminal, 1024)
        except OSError:
            pass
        os.close(terminal)
        os.waitpid(pid, 0)
        self.assertIn(b"got-hello", output)


class Sampling(TempDirTest):
    def profile(self, *command, options=()):
        """Runs a command and returns (summary, trace rows)."""
        result = run("-q", "-o", "t.csv", "--json", "s.json", *options, "--", *command)
        self.assertEqual(result.stderr, "")
        with open("s.json") as file:
            summary = json.load(file)
        with open("t.csv") as file:
            rows = list(csv.DictReader(file))
        self.assertEqual(len(rows), summary["samples"])
        return summary, rows

    def test_trace_format_and_order(self):
        summary, rows = self.profile(MISBEHAVE, "burn", 50)
        self.assertEqual(list(rows[0]), ["timestamp_ns", "status", "phase", "custom_val",
                                         "rss_bytes", "cpu_ns"])
        for column in ("timestamp_ns", "cpu_ns"):
            numbers = [int(row[column]) for row in rows]
            self.assertEqual(numbers, sorted(numbers), column)
        self.assertGreater(len(rows), 1000)

    def test_memory_matches_a_known_allocation(self):
        summary, rows = self.profile(MISBEHAVE, "alloc", 64)
        peak = {}
        for row in rows:
            peak[row["phase"]] = max(peak.get(row["phase"], 0), int(row["rss_bytes"]))
        final = int(rows[-1]["rss_bytes"])
        # The tolerance covers the kernel's batched page counters.
        self.assertAlmostEqual((peak["2"] - peak["0"]) / MIB, 64, delta=3)
        self.assertAlmostEqual((peak["2"] - final) / MIB, 64, delta=3)
        self.assertAlmostEqual(summary["peak_rss_kernel_bytes"] / MIB,
                               summary["peak_rss_sampled_bytes"] / MIB, delta=3)

    def test_the_buffer_does_not_count_as_program_memory(self):
        summary, _ = self.profile("true", options=["--max-samples", 4_000_000])
        self.assertLess(summary["peak_rss_kernel_bytes"], 20 * MIB)

    def test_cpu_time_of_busy_and_idle_programs(self):
        # The program burns until 200 ms of wall time have passed. Its CPU time
        # can be lower on a loaded machine, but never higher than the wall time.
        busy, _ = self.profile(MISBEHAVE, "burn", 200)
        self.assertGreater(busy["cpu_ns"], 100e6)
        self.assertLess(busy["cpu_ns"], busy["wall_ns"] * 1.005)
        idle, _ = self.profile(MISBEHAVE, "sleep", 200)
        self.assertGreater(idle["wall_ns"], 200e6)
        self.assertLess(idle["cpu_ns"], 20e6)

    def test_cpu_time_is_finer_than_the_scheduler_tick(self):
        # Ticks are 1 to 10 ms apart, so raw kernel readings could not separate
        # these 1 ms phases.
        summary, rows = self.profile(MISBEHAVE, "alternate", 50)
        busy, asleep = summary["phases"][1:3]
        self.assertGreater(busy["cpu_ns"], 0.8 * busy["time_ns"])
        self.assertLess(asleep["cpu_ns"], 0.2 * asleep["time_ns"])
        changes = sum(a["cpu_ns"] != b["cpu_ns"] for a, b in zip(rows, rows[1:]))
        self.assertGreater(changes, len(rows) / 4)

    def test_phases_values_and_pause(self):
        summary, rows = self.profile(PHASES)
        self.assertEqual([phase["phase"] for phase in summary["phases"]], [0, 1, 2, 3])
        self.assertEqual(rows[-1]["status"], "DONE")
        self.assertEqual(rows[-1]["custom_val"], "2000000")
        self.assertEqual(summary["updates_published"], 45)
        paused = [i for i, row in enumerate(rows) if row["status"] == "PAUSED"]
        self.assertEqual(len(paused), 1)  # one marker, then silence
        gap = int(rows[paused[0] + 1]["timestamp_ns"]) - int(rows[paused[0]]["timestamp_ns"])
        self.assertGreater(gap, 19e6)

    def test_plot_tool(self):
        self.profile(PHASES)
        tool = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "plot.py")
        subprocess.run([sys.executable, tool, "t.csv", "--names", "2=<sort>"], check=True,
                       capture_output=True)
        labels = {node.text for node in xml.etree.ElementTree.parse("t.svg").iter()}
        self.assertTrue({"<sort>", "CPU use (% of one core)"} <= labels)

    def test_interval_is_respected(self):
        summary, _ = self.profile(MISBEHAVE, "burn", 100, options=["-i", 100])
        self.assertAlmostEqual(summary["gap_median_ns"] / 1000, 100, delta=10)

    def test_full_buffer_is_reported_and_peak_still_tracked(self):
        summary, rows = self.profile(MISBEHAVE, "alloc", 64, options=["--max-samples", 100])
        self.assertEqual(len(rows), 100)
        self.assertGreater(summary["samples_dropped"], 0)
        self.assertGreater(summary["peak_rss_sampled_bytes"], 60 * MIB)

    def test_program_whose_main_thread_has_ended(self):
        summary, rows = self.profile(MISBEHAVE, "threads", 50)
        self.assertEqual(summary["exit_code"], 5)
        self.assertGreater(int(rows[-1]["timestamp_ns"]), 40e6)
        self.assertTrue(all(int(row["rss_bytes"]) > 0 for row in rows))

    def test_bad_output_path_fails_before_the_program_runs(self):
        result = run("-o", "missing/t.csv", "--", "touch", "ran")
        self.assertEqual(result.returncode, 125)
        self.assertFalse(os.path.exists("ran"))

    def test_no_monitor_only_runs_the_program(self):
        self.assertEqual(run("--no-monitor", MISBEHAVE, "exit", 3).returncode, 3)
        self.assertEqual(os.listdir("."), [])


class Watchdog(TempDirTest):
    def stop(self, *args):
        started = time.monotonic()
        result = run("-q", "--no-trace", "--json", "s.json", *args)
        self.assertEqual(result.returncode, 124, result.stderr)
        with open("s.json") as file:
            return json.load(file), time.monotonic() - started

    def test_hanging_programs_are_stopped(self):
        # Neither pausing nor claiming to be done may switch the watchdog off.
        for mode in ("hang", "hang-paused", "hang-after-done"):
            with self.subTest(mode):
                summary, seconds = self.stop("--timeout-ms", 100, "--", MISBEHAVE, mode)
                self.assertEqual(summary["stopped_by"], "timeout")
                self.assertGreater(summary["wall_ns"], 100e6)
                self.assertLess(seconds, 5)

    def test_sleeping_and_stopped_programs_are_stopped(self):
        self.stop("--timeout-ms", 100, "--", "sleep", 60)
        self.stop("--timeout-ms", 100, "--", "sh", "-c", "kill -STOP $$")

    def test_memory_limit(self):
        summary, _ = self.stop("--max-rss-mb", 50, "--", MISBEHAVE, "leak")
        self.assertEqual(summary["stopped_by"], "memory")
        self.assertGreater(summary["rss_at_stop_bytes"], 50 * MIB)
        # Generous, because a shared machine can pause the monitor at any time.
        self.assertLess(summary["peak_rss_kernel_bytes"], 200 * MIB)

    def test_children_are_stopped_too(self):
        result = run("-q", "--no-trace", "--timeout-ms", 200, "--", "sh", "-c",
                     "sleep 60 & echo $!; wait")
        self.assertEqual(result.returncode, 124)
        self.assertTrue(wait_until(lambda: not is_running(int(result.stdout))))

    def test_programs_within_the_limits_are_left_alone(self):
        result = run("-q", "--timeout-ms", 5000, "--max-rss-mb", 500, "--", MISBEHAVE, "exit", 4)
        self.assertEqual(result.returncode, 4)

    def test_limits_need_the_monitor(self):
        self.assertEqual(run("--no-monitor", "--timeout-ms", 5, "true").returncode, 125)

    def test_interrupting_the_profiler_keeps_the_trace(self):
        for number in (signal.SIGINT, signal.SIGTERM):
            for options in ([], ["--no-monitor"]):
                with self.subTest(number=number, options=options):
                    with subprocess.Popen(
                            [COREPROBE, "-q", "-o", "t.csv", *options, "--",
                             "sh", "-c", f"echo $$; exec {MISBEHAVE} hang"],
                            stdout=subprocess.PIPE, text=True) as profiler:
                        program = int(profiler.stdout.readline())
                        time.sleep(0.05)
                        profiler.send_signal(number)
                        self.assertEqual(profiler.wait(10), 128 + number)
                    self.assertFalse(is_running(program))
                    if not options:
                        with open("t.csv") as file:
                            self.assertGreater(len(file.readlines()), 100)


class CleaningUp(TempDirTest):
    def test_no_shared_memory_is_left_behind(self):
        run(MISBEHAVE, "crash")
        self.assertEqual([n for n in os.listdir("/dev/shm") if n.startswith("coreprobe")], [])

    def test_background_processes_are_killed(self):
        orphan = int(run(MISBEHAVE, "orphan").stdout)
        self.assertTrue(wait_until(lambda: not is_running(orphan)))

    def test_program_dies_with_a_killed_profiler(self):
        with subprocess.Popen([COREPROBE, "sh", "-c", f"echo $$; exec {MISBEHAVE} hang"],
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                              text=True) as profiler:
            program = int(profiler.stdout.readline())
            self.assertTrue(is_running(program))
            profiler.kill()
        self.assertTrue(wait_until(lambda: not is_running(program)))


if __name__ == "__main__":
    unittest.main(verbosity=2)
