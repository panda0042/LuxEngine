"""Compare two built versions of the native-resolution frame pacing fixture."""

import argparse
import csv
import math
from pathlib import Path
import re
from statistics import median
import subprocess
import sys


SETTINGS = (
    "--benchmark", "--view", "breakers", "--size", "1280x720",
    "--ocean-grid", "128", "--dlss", "off", "--rt", "off", "--taa", "on",
    "--post", "on", "--sea-mist", "on",
)

NUMBER = r"\d+(?:\.\d+)?(?:[eE][+-]?\d+)?"
COMMON_METRICS = {
    "fps": rf"({NUMBER}) frames/s",
    "present_p95_ms": rf"present ms p95 ({NUMBER})",
    "present_p99_ms": rf"present ms p95 {NUMBER} p99 ({NUMBER})",
}
METRICS = {
    **COMMON_METRICS,
    "upload_wait_p95_ms": rf"upload wait ms p95 ({NUMBER})",
    "cpu_gpu_wait_p95_ms": rf"CPU GPU wait ms p95 ({NUMBER})",
}


def measure(executable: Path, log: Path, *, cinematic: bool = False) -> dict[str, float]:
    scene = "--cinematic" if cinematic else "--showcase"
    with log.open("wb") as output:
        subprocess.run(
            [str(executable), scene, *SETTINGS], cwd=executable.parent,
            stdout=output, stderr=subprocess.STDOUT, check=True, timeout=120,
        )
    return read_metrics(log, cinematic=cinematic)


def read_metrics(log: Path, *, cinematic: bool = False) -> dict[str, float]:
    records = [line for line in log.read_bytes().decode("utf-8", errors="replace").splitlines()
               if "frames/s" in line]
    if len(records) != 1 or not all(re.search(r"\b" + word + r"\b", records[0]) for word in (
        "1280x720", "240 GPU frames", "DLSS passes 0", "ray-traced passes 0",
    )):
        raise ValueError(f"Missing native 240-frame run: {log}")
    metrics = {}
    for name, pattern in (COMMON_METRICS if cinematic else METRICS).items():
        match = re.search(pattern, records[0])
        if not match:
            raise ValueError(f"Missing {name}: {log}")
        metrics[name] = float(match.group(1))
    return metrics


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path, help="Baseline SampleLakesideOcean executable")
    parser.add_argument("after", type=Path, help="Candidate SampleLakesideOcean executable")
    parser.add_argument("output", type=Path, help="Folder for run logs and comparison.csv")
    parser.add_argument("--trials", type=int, default=3)
    parser.add_argument("--cinematic", action="store_true",
                        help="Use the cinematic scene and metrics shared with older builds")
    parser.add_argument("--max-p99-regression", type=float, metavar="PERCENT")
    args = parser.parse_args()
    if args.trials < 1:
        parser.error("--trials must be positive")
    if args.max_p99_regression is not None and not (
        math.isfinite(args.max_p99_regression) and args.max_p99_regression >= 0
    ):
        parser.error("--max-p99-regression must be nonnegative")

    paths = {"before": args.before.resolve(strict=True), "after": args.after.resolve(strict=True)}
    fields = COMMON_METRICS if args.cinematic else METRICS
    args.output.mkdir(parents=True, exist_ok=True)
    rows = []
    for trial in range(1, args.trials + 1):
        order = ("before", "after") if trial % 2 else ("after", "before")
        for version in order:
            log = args.output / f"{version}-{trial}.log"
            metrics = measure(paths[version], log, cinematic=args.cinematic)
            rows.append({"version": version, "trial": trial, **metrics})
            print(f"{version} {trial}: {metrics['present_p99_ms']:.2f} ms p99", flush=True)

    with (args.output / "comparison.csv").open("w", encoding="utf-8", newline="") as output:
        writer = csv.DictWriter(output, fieldnames=["version", "trial", *fields])
        writer.writeheader()
        writer.writerows(rows)
    summaries = {
        version: {metric: median(row[metric] for row in rows if row["version"] == version)
                  for metric in fields}
        for version in paths
    }
    for name in fields:
        print(f"{name}: {summaries['before'][name]:.3f} -> {summaries['after'][name]:.3f}")
    if args.max_p99_regression is not None:
        maximum = summaries["before"]["present_p99_ms"] * (1 + args.max_p99_regression / 100)
        if summaries["after"]["present_p99_ms"] > maximum:
            print(f"Candidate p99 exceeds the allowed {maximum:.3f} ms", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(error, file=sys.stderr)
        sys.exit(1)
