#!/usr/bin/env python3
"""Summarize complete ten-second samples from the Retro PlayStation log."""

import argparse
from pathlib import Path
import re
import statistics


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("log", type=Path)
parser.add_argument("--warmup", type=int, default=3, help="ten-second samples to skip")
args = parser.parse_args()
log = args.log.read_text(errors="replace")
samples = [
    (float(fps), float(target), float(frame_mean), float(frame_max), int(missed), float(rss))
    for fps, target, frame_mean, frame_max, missed, rss in re.findall(
        r"speed: (\d+\.\d+) fps emulated \(core (\d+\.\d+)\).*?run avg (\d+\.\d+) ms max (\d+\.\d+) ms\n"
        r"audio: (\d+) silent frames .*?\n"
        r"memory running: .*?process RSS (\d+\.\d+) MiB",
        log,
    )
][args.warmup:]
if not samples:
    raise SystemExit("No complete performance samples after warmup")
print(f"{len(samples)} samples, approximately {len(samples) * 10 / 60:.1f} minutes after warmup")
print(f"Median emulated rate {statistics.median(s[0] for s in samples):.1f} fps "
      f"({statistics.median(100 * s[0] / s[1] for s in samples):.1f}% of the core target)")
print(f"Median mean run time {statistics.median(s[2] for s in samples):.1f} ms, "
      f"highest observed run time {max(s[3] for s in samples):.1f} ms")
print(f"Underrun-free windows: {sum(s[4] == 0 for s in samples)}/{len(samples)}. "
      f"Silent frames: {sum(s[4] for s in samples)}.")
print(f"RSS: median {statistics.median(s[5] for s in samples):.1f} MiB, peak {max(s[5] for s in samples):.1f} MiB")
