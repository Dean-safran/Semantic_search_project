import argparse
import csv
import statistics
import subprocess
import sys
from pathlib import Path

COLUMNS = ["mode", "workers", "batch", "queue", "rows", "posts", "time_ms", "read_ms", "process_ms", "merge_ms",
           "reader_window_wait_ms", "reader_queue_wait_ms", "worker_idle_ms", "max_queue_depth", "reorder_high_water", "peak_memory_mib"]
MEDIAN_COLUMNS = ["time_ms", "read_ms", "process_ms", "merge_ms", "reader_window_wait_ms", "reader_queue_wait_ms", "worker_idle_ms",
                  "max_queue_depth", "reorder_high_water", "peak_memory_mib"]

def focus_configurations():
    yield ("sequential", 1, 1, 1)
    for workers in (1, 2, 4, 8):
        yield ("parallel", workers, 1024, 1)
        yield ("bounded_queue", workers, 1024, 4)

def configurations():
    yield ("sequential", 1, 1, 1)
    for workers in (1, 2, 4, 8):
        for batch in (64, 1024, 8192):
            yield ("parallel", workers, batch, 1)
            yield ("bounded_queue", workers, batch, 4)
    for queue in (1, 16, 64):
        yield ("bounded_queue", 4, 1024, queue)

def measure(binary, raw, config):
    mode, workers, batch, queue = config
    result = subprocess.run([binary, raw, mode, str(workers), str(batch), str(queue)],
                            capture_output=True, text=True, check=True)
    return dict(zip(COLUMNS, result.stdout.strip().split(",")))

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary")
    parser.add_argument("inputs", nargs="+", help="LABEL=path")
    parser.add_argument("--repeats", type=int, default=5)
    parser.add_argument("--grid", choices=("full", "focus"), default="full")
    parser.add_argument("--out", type=Path, default=Path(__file__).resolve().parent)
    args = parser.parse_args()
    here = args.out
    here.mkdir(parents=True, exist_ok=True)
    grid = focus_configurations if args.grid == "focus" else configurations

    runs, summary = [], []
    for item in args.inputs:
        label, raw = item.split("=", 1)
        baseline = None
        for config in grid():
            measure(args.binary, raw, config)
            samples = [measure(args.binary, raw, config) for _ in range(args.repeats)]
            for index, sample in enumerate(samples):
                runs.append({"input": label, "run": index, **sample})
            row = {"input": label, **{k: samples[0][k] for k in COLUMNS[:6]}}
            for column in MEDIAN_COLUMNS:
                values = [float(s[column]) for s in samples if s[column] != ""]
                row[column] = f"{statistics.median(values):.3f}" if values else ""
            if config[0] == "sequential":
                baseline = float(row["time_ms"])
            row["speedup"] = f"{baseline / float(row['time_ms']):.2f}"
            summary.append(row)
            print(f"{label:>6} {config[0]:>13} w={config[1]} b={config[2]:<5} q={config[3]:<3} "
                  f"time={row['time_ms']:>9} ms speedup={row['speedup']:>5} mem={row['peak_memory_mib']} MiB",
                  file=sys.stderr)

    with open(here / "results.csv", "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=["input", "run", *COLUMNS])
        writer.writeheader()
        writer.writerows(runs)
    with open(here / "summary.csv", "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=["input", *COLUMNS[:6], *MEDIAN_COLUMNS, "speedup"])
        writer.writeheader()
        writer.writerows(summary)

if __name__ == "__main__":
    main()
