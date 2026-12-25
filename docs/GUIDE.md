# Step-by-step guide for Windows

This guide uses WSL2, which runs a real Linux kernel in a small virtual machine
inside Windows. No second operating system and no repartitioning are needed.

**You need:** Windows 11, or Windows 10 version 2004 or later, and about 5 GB of free disk space.

Blocks marked **PowerShell** run on Windows. Blocks marked **Ubuntu** run in the
Linux window.

## 1. Install WSL2

Right-click the Start button and open *Terminal (Admin)* or *PowerShell (Admin)*.

**PowerShell**
```powershell
wsl --install -d Ubuntu-24.04
```

Restart Windows if asked. Open **Ubuntu** from the Start menu and choose a user
name and a password. Nothing appears while you type the password. That is normal.

**PowerShell**
```powershell
wsl --list --verbose
```

✅ *Check:* the VERSION column shows `2`. If it shows `1`, run
`wsl --set-version Ubuntu-24.04 2`.

## 2. Get the tools and the code

**Ubuntu**
```sh
sudo apt update
sudo apt install -y build-essential cmake python3 git
cd ~
git clone https://github.com/vivekmathurwork/micro-profiler
cd micro-profiler
```

If the repository is private, sign in first (step 8 shows how), then clone.

Stay in the Linux home folder (`~`). Folders under `/mnt/c` belong to Windows and are much slower.

## 3. Build and test

**Ubuntu**
```sh
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

✅ *Check:* the last lines say `100% tests passed`. A timing test can fail when
the computer is very busy. Close other programs and run
`ctest --test-dir build --rerun-failed --output-on-failure`.

## 4. Your first profile

**Ubuntu**
```sh
./build/coreprobe --show-cpus
./build/coreprobe -o phases.csv -- ./build/phases
python3 tools/plot.py phases.csv --names 0=start,1=build,2=sort,3=sum
explorer.exe .
```

The last command opens the folder in Windows. Double-click `phases.svg` to see
the graph in your browser.

How to read the summary:

| Line | Meaning |
|---|---|
| Wall time | how long the program ran |
| CPU time | how long it was actually computing; the rest was waiting |
| Peak memory | the highest value seen by sampling, and by the kernel as a cross-check |
| Samples, gap | the real sampling rate; `max` is the longest blind spot |
| Interference | how often another task took the core; lower is better |
| State updates | how many the program sent, and how many were seen one by one |

A `max` gap of several milliseconds is common under WSL2. Windows paused the
virtual core for a moment. It does not mean that anything is broken.

## 5. Try the watchdog

**Ubuntu**
```sh
./build/coreprobe --no-trace --max-rss-mb 100 ./build/misbehave leak
./build/coreprobe --no-trace --timeout-ms 500 ./build/misbehave hang
```

✅ *Check:* both print a `KILLED` line, and `echo $?` right afterwards prints `124`.

## 6. Profile your own program

Any program works as it is:

```sh
./build/coreprobe -o mine.csv -- python3 my_script.py
./build/coreprobe -o mine.csv -- ./my_program argument1 argument2
python3 tools/plot.py mine.csv
```

To see phases, add the header to a C or C++ program:

```cpp
#include "coreprobe.h"

int main() {
    coreprobe_phase(1);
    load_data();
    coreprobe_phase(2);
    compute();
}
```
```sh
g++ -O2 -I include my_program.cpp -o my_program
```

Two tips:
- **Long runs:** the buffer holds about 8 seconds at the default rate. Use
  `-i 20` for about 80 seconds, or `-i 100` for more than 6 minutes.
- **Excel:** a sheet holds about one million rows. Use a larger `-i`, or the plot tool, for big traces.

## 7. (Optional) Isolate the cores

By default, other Linux tasks may use the two cores. You can reserve them. This
needs at least 4 logical processors.

Open Notepad and create the file `C:\Users\<your name>\.wslconfig`. The name begins with a
dot and has no `.txt` at the end.

```ini
[wsl2]
kernelCommandLine = isolcpus=2,3
```

**PowerShell** (this closes all Linux windows)
```powershell
wsl --shutdown
```

Open Ubuntu again.

**Ubuntu**
```sh
cat /sys/devices/system/cpu/isolated
cd ~/micro-profiler && ./build/coreprobe --show-cpus
```

✅ *Check:* the first command prints `2-3`, and coreprobe chooses isolated CPUs. If
it warns about hyper-threads of one core, isolate one CPU from each of two physical
cores instead, for example `isolcpus=1,3`. The `core` column shows which belong together.

To undo this, delete the line and run `wsl --shutdown` again.

This keeps *Linux* tasks away. Windows still decides when the virtual cores
run, so WSL2 cannot give fully clean timings.

## 8. Measure the overhead on your machine

Plug in the charger, close heavy programs, then:

**Ubuntu**
```sh
mkdir -p results
python3 bench/overhead.py --json results/overhead.json | tee results/overhead.md
```

It takes a few minutes. The *Noise* column compares two identical set-ups. If an
overhead falls within the noise, the honest description is "not measurable".

For more convincing numbers, run steps 2, 3 and 8 on a native Linux computer, for
example in a college lab.

To add your results to the repository, sign in to GitHub once:

```sh
sudo apt install -y gh
gh auth login          # choose GitHub.com, HTTPS, and "Login with a web browser"
git config --global user.name "Your Name"
git config --global user.email "the address of your GitHub account"
```

`results/` is ignored by git, so copy the table into a file that is not:

```sh
cp results/overhead.md docs/my-results.md
git add docs/my-results.md
git commit -m "Add overhead measured on my machine"
git push
```

Add one line to that file with your processor's name (`lscpu | grep "Model name"`),
because the numbers mean little without it.

## 9. Understand it well enough to explain it

1. Read the notes [01](01-core-selection.md) to [07](07-overhead.md) in order, with
   `git show <commit>` for each stage. `git log --oneline --reverse` lists them.
2. Change something and watch what happens. Good first experiments:
   - Remove the retry condition in `read_snapshot` (`src/telemetry.h`) and run
     `./build/unit_tests`. It reports torn reads.
   - Put both roles on one physical core with `--exec-cpu` and `--mon-cpu`, and
     compare the benchmark results.
   - Run `./build/coreprobe -o a.csv -- ./build/misbehave alternate 10` and plot it.
3. Answer the [questions](08-questions.md) aloud without looking.

When describing the project, quote your own measurements, name the machine, and
say "low, measured overhead" instead of "zero overhead".

## Troubleshooting

| Problem | What to do |
|---|---|
| `wsl --install` complains about virtualization | Turn on virtualization (Intel VT-x or AMD SVM) in the BIOS/UEFI settings |
| `wsl --install` stops at 0.0% | `wsl --install --web-download -d Ubuntu-24.04` |
| `two CPUs are needed` | Remove a `processors=1` line from `.wslconfig`, then `wsl --shutdown` |
| `cannot pin to CPU N` | That CPU is not available; check `--show-cpus` |
| `the buffer filled up` | Use a larger `-i`, or raise `--max-samples` |
| `cannot allocate a buffer`, or coreprobe is killed at once | Too little memory; use `--max-samples 500000` |
| Tests fail now and then | Close heavy programs, plug in the charger, run them again |
| Low disk space | Delete `build/` and old CSV files; a full 4-million-sample trace takes roughly 150 MB |

WSL settings are documented at <https://learn.microsoft.com/windows/wsl/wsl-config>.
