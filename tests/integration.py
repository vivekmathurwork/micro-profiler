#!/usr/bin/env python3
"""End-to-end tests: run the real binary and check what it does.

Usage: integration.py BUILD_DIR
"""
import os
import pty
import signal
import subprocess
import sys
import tempfile
import time
import unittest

BUILD = os.path.abspath(sys.argv.pop(1)) if len(sys.argv) > 1 else os.path.abspath("build")
COREPROBE = os.path.join(BUILD, "coreprobe")
MISBEHAVE = os.path.join(BUILD, "misbehave")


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
