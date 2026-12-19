#!/usr/bin/env python3
"""Plot a spectrum saved on the board with "vibration-reader --save <file.csv>".

Usage: tools/plot_spectrum.py spectrum.csv
Writes spectrum.png next to the CSV: one panel per axis, amplitude in mg against frequency.
"""
import csv
import sys
from pathlib import Path

import matplotlib

matplotlib.use("Agg")  # draw straight into a file: no window needed (WSL may have no display)
import matplotlib.pyplot as plt

AXES = ["X", "Y", "Z"]
LINE_COLOR = "#257de0"
TEXT = "#191919"
TEXT_SECONDARY = "#666666"
GRID = "#e7e7e7"


def read_spectrum(path):
    """Returns the comment line (without '#') and the columns as lists of floats."""
    title = ""
    rows = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#"):
                title = line[1:].strip()
            else:
                rows.append(line)
    # The first row left is the column names: bin,frequency_hz,x_mg,y_mg,z_mg.
    reader = csv.DictReader(rows)
    columns = {name: [] for name in reader.fieldnames}
    for row in reader:
        for name in reader.fieldnames:
            columns[name].append(float(row[name]))
    return title, columns


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    csv_path = Path(sys.argv[1])
    title, columns = read_spectrum(csv_path)
    frequency = columns["frequency_hz"]

    # Three panels sharing both scales, so the axes' amplitudes compare at a glance.
    figure, panels = plt.subplots(3, 1, sharex=True, sharey=True, figsize=(11, 7.5))
    for panel, axis in zip(panels, AXES):
        amplitude = columns[f"{axis.lower()}_mg"]
        panel.plot(frequency, amplitude, color=LINE_COLOR, linewidth=1.4)

        # Name only the strongest peak. Bin 0 (the mean, removed on the M33) and the last bin are
        # left out, as in the M33's find_peaks().
        strongest = max(range(1, len(amplitude) - 1), key=lambda bin: amplitude[bin])
        panel.annotate(f"{frequency[strongest]:.1f} Hz, {amplitude[strongest]:.1f} mg",
                       xy=(frequency[strongest], amplitude[strongest]),
                       xytext=(6, -2), textcoords="offset points", fontsize=9, color=TEXT,
                       va="top")

        panel.set_ylabel(f"{axis} (mg)", color=TEXT_SECONDARY)
        panel.grid(True, color=GRID, linewidth=0.6)
        panel.set_axisbelow(True)
        for side in ("top", "right"):
            panel.spines[side].set_visible(False)
        panel.tick_params(colors=TEXT_SECONDARY)

    panels[-1].set_xlabel("Frequency (Hz)", color=TEXT_SECONDARY)
    panels[-1].set_xlim(0, frequency[-1])
    panels[-1].set_ylim(bottom=0)
    figure.suptitle(title or csv_path.name, color=TEXT)
    figure.tight_layout()

    png_path = csv_path.with_suffix(".png")
    figure.savefig(png_path, dpi=120)
    print(f"saved {png_path}")


if __name__ == "__main__":
    main()
