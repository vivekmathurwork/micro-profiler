#!/usr/bin/env python3
"""Draws a trace as an SVG picture: memory and CPU use over time, by phase.

Needs only Python. Open the result in any web browser.

Usage: plot.py trace.csv [-o trace.svg] [--names 0=start,1=load,...]
"""
import argparse
import csv
import html
import math
import os
import sys

WIDTH, LEFT, RIGHT = 960, 64, 24
PANEL_HEIGHT, PANEL_GAP, TOP = 170, 62, 104
PLOT = WIDTH - LEFT - RIGHT
CPU_BUCKETS = 160

SURFACE, INK, MUTED = "#ffffff", "#191919", "#666666"
GRID, AXIS, BAND, SERIES = "#e7e7e7", "#c2c2c2", "#f5f5f5", "#257de0"
MIB = 1024 * 1024


def read_trace(path):
    """Returns a list of (time_ns, status, phase, rss_bytes, cpu_ns)."""
    with open(path, newline="") as file:
        rows = [(int(r["timestamp_ns"]), r["status"], int(r["phase"]), int(r["rss_bytes"]),
                 int(r["cpu_ns"])) for r in csv.DictReader(file)]
    if len(rows) < 2:
        sys.exit(f"{path}: not enough samples to draw")
    return rows


def segments(rows):
    """Splits the trace where the phase or status changes: (start, end, status, phase)."""
    result = []
    start = rows[0]
    for row in rows[1:]:
        if row[1:3] != start[1:3]:
            result.append((start[0], row[0], start[1], start[2]))
            start = row
    result.append((start[0], rows[-1][0], start[1], start[2]))
    return [s for s in result if s[1] > s[0]]


def memory_points(rows, x):
    """The highest memory value in every pixel column, so short peaks survive."""
    columns = {}
    for time, _, _, rss, _ in rows:
        column = int(x(time))
        columns[column] = max(columns.get(column, 0), rss / MIB)
    return sorted(columns.items())


def cpu_steps(rows):
    """CPU use in percent for equal slices of time: (start, end, percent)."""
    begin, end = rows[0][0], rows[-1][0]
    width = (end - begin) / CPU_BUCKETS
    steps = []
    index = 0

    def cpu_at(time):
        nonlocal index
        while index + 2 < len(rows) and rows[index + 1][0] < time:
            index += 1
        a, b = rows[index], rows[index + 1]
        if b[0] == a[0]:
            return b[4]
        share = min(1.0, max(0.0, (time - a[0]) / (b[0] - a[0])))
        return a[4] + share * (b[4] - a[4])

    previous = cpu_at(begin)
    for i in range(CPU_BUCKETS):
        start, stop = begin + i * width, begin + (i + 1) * width
        current = cpu_at(stop)
        steps.append((start, stop, max(0.0, 100 * (current - previous) / width)))
        previous = current
    return steps


def round_ticks(maximum, count=4):
    """A round step size and the ticks from 0 to just above the maximum."""
    raw = max(maximum, 1e-9) / count
    magnitude = 10 ** math.floor(math.log10(raw))
    step = next(m * magnitude for m in (1, 2, 2.5, 5, 10) if m * magnitude >= raw)
    return [i * step for i in range(math.ceil(maximum / step - 1e-9) + 1)]


def text(x, y, content, size=12, color=MUTED, anchor="start", weight="400"):
    return (f'<text x="{x:.1f}" y="{y:.1f}" font-size="{size}" fill="{color}" '
            f'text-anchor="{anchor}" font-weight="{weight}">{html.escape(content)}</text>')


def line(x1, y1, x2, y2, color):
    return (f'<line x1="{x1:.1f}" y1="{y1:.1f}" x2="{x2:.1f}" y2="{y2:.1f}" '
            f'stroke="{color}" stroke-width="1"/>')


def draw(rows, title, names):
    end = rows[-1][0]
    height = TOP + 2 * PANEL_HEIGHT + PANEL_GAP + 52
    bottom = TOP + 2 * PANEL_HEIGHT + PANEL_GAP

    def x(time):
        return LEFT + PLOT * time / end

    out = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {WIDTH} {height}" '
           f'width="{WIDTH}" height="{height}" role="img" '
           f'font-family="system-ui, -apple-system, Segoe UI, sans-serif">',
           f"<title>{html.escape(title)}</title>",
           f'<rect width="{WIDTH}" height="{height}" fill="{SURFACE}"/>',
           text(LEFT, 30, title, 16, INK, weight="600")]

    # Every other phase gets a light band. The names sit above the first panel.
    label_end = 0.0
    for number, (start, stop, status, phase) in enumerate(segments(rows)):
        left, right = x(start), x(stop)
        if number % 2 == 1:
            for top in (TOP, TOP + PANEL_HEIGHT + PANEL_GAP):
                out.append(f'<rect x="{left:.1f}" y="{top}" width="{right - left:.1f}" '
                           f'height="{PANEL_HEIGHT}" fill="{BAND}"/>')
        label = "paused" if status == "PAUSED" else names.get(phase, f"phase {phase}")
        if right - left >= 7 * len(label) and left >= label_end:  # only where it fits
            out.append(text((left + right) / 2, TOP - 34, label, 12, INK, "middle"))
            label_end = right

    def panel(top, heading, ticks, unit):
        def y(value):
            return top + PANEL_HEIGHT * (1 - value / ticks[-1])
        out.append(text(LEFT, top - 12, heading, 13, INK, weight="600"))
        for tick in ticks:
            out.append(line(LEFT, y(tick), WIDTH - RIGHT, y(tick), AXIS if tick == 0 else GRID))
            out.append(text(LEFT - 8, y(tick) + 4, f"{tick:g}{unit}", anchor="end"))
        return y

    memory = memory_points(rows, x)
    y = panel(TOP, "Resident memory (MiB)", round_ticks(max(v for _, v in memory)), "")
    path = "M" + " L".join(f"{column} {y(value):.1f}" for column, value in memory)
    base = y(0)
    out.append(f'<path d="{path} L{memory[-1][0]} {base} L{memory[0][0]} {base} Z" '
               f'fill="{SERIES}" fill-opacity="0.1"/>')
    out.append(f'<path d="{path}" fill="none" stroke="{SERIES}" stroke-width="2" '
               f'stroke-linejoin="round" stroke-linecap="round"/>')

    steps = cpu_steps(rows)
    y = panel(TOP + PANEL_HEIGHT + PANEL_GAP, "CPU use (% of one core)", [0, 25, 50, 75, 100], "%")
    path = " ".join(f"{'M' if i == 0 else 'L'}{x(a):.1f} {y(min(p, 100)):.1f} "
                    f"L{x(b):.1f} {y(min(p, 100)):.1f}" for i, (a, b, p) in enumerate(steps))
    out.append(f'<path d="{path} L{x(end):.1f} {y(0):.1f} L{x(0):.1f} {y(0):.1f} Z" '
               f'fill="{SERIES}" fill-opacity="0.1"/>')
    out.append(f'<path d="{path}" fill="none" stroke="{SERIES}" stroke-width="2" '
               f'stroke-linejoin="round"/>')

    for tick in round_ticks(end / 1e6, 8):
        if tick * 1e6 <= end:
            out.append(text(x(tick * 1e6), bottom + 20, f"{tick:g}", anchor="middle"))
    out.append(text(LEFT + PLOT / 2, bottom + 40, "Time since the program started (ms)",
                    anchor="middle"))
    out.append("</svg>\n")
    return "\n".join(out)


def parse_names(value):
    names = {}
    for item in filter(None, value.split(",")):
        number, _, name = item.partition("=")
        if not number.strip().isdigit() or not name:
            raise argparse.ArgumentTypeError(f"expected NUMBER=NAME, got '{item}'")
        names[int(number)] = name
    return names


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("trace", help="CSV file written by coreprobe")
    parser.add_argument("-o", "--output", help="SVG file (default: next to the trace)")
    parser.add_argument("--names", type=parse_names, default={}, help="0=start,1=load,...")
    parser.add_argument("--title")
    args = parser.parse_args()
    output = args.output or os.path.splitext(args.trace)[0] + ".svg"
    rows = read_trace(args.trace)
    title = args.title or f"{os.path.basename(args.trace)}, {len(rows):,} samples"
    with open(output, "w", encoding="utf-8") as file:
        file.write(draw(rows, title, args.names))
    print(f"Wrote {output}")


if __name__ == "__main__":
    main()
