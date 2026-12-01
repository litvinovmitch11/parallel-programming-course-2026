"""Collect stage 2 load sweeps and render the three plots required by README."""

import argparse
import csv
import json
import platform
import subprocess
from pathlib import Path

STUDENT = Path(__file__).resolve().parents[1]
DEFAULT_OUTPUT = STUDENT / "out/pricer-bench"
DEFAULT_CONNECTIONS = 16
COLUMNS = (
    "rate", "n", "p50ms", "p99ms", "maxms", "late_pct", "partial_pct",
    "answered_pct", "wrong", "orphans", "limit", "req_per_search", "threads", "rss_mb", "status",
)
DIAGNOSTICS = (
    "searches", "pool_wait_ms_per_search", "airline_wait_ms_per_search",
    "blocking_get_ms_per_search", "peak_attempts", "max_timer_lag_ms",
)


def parse_run(output, rate):
    rows = [line.split() for line in output.splitlines() if line.split()[-1:] in (["HOLDS"], ["fails"])]
    if len(rows) != 1 or len(rows[0]) != len(COLUMNS) or int(rows[0][0]) != rate:
        raise ValueError(f"Expected one harness result at rate {rate}")
    (line,) = rows
    for value in line[:-1]:
        float(value)
    diagnostics = [line.removeprefix("PRICER_DIAG ").split() for line in output.splitlines()
                   if line.startswith("PRICER_DIAG ")]
    if len(diagnostics) != 1:
        raise ValueError("Expected one PRICER_DIAG line. Rebuild the harness with both current implementations.")
    diag = dict(item.split("=", 1) for item in diagnostics[0])
    for key in DIAGNOSTICS:
        if key not in diag:
            raise ValueError(f"Missing diagnostic field: {key}")
        float(diag[key])
    return dict(zip(COLUMNS, line)) | {f"diag_{key}": diag[key] for key in DIAGNOSTICS}


def collect(args):
    rates = [int(rate) for rate in args.rates.split(",")]
    if not rates or any(rate <= 0 for rate in rates) or rates != sorted(set(rates)):
        raise ValueError("--rates must be a strictly increasing list of positive integers")
    if not 1 <= args.guard_ms < 300 or args.warmup < 0 or args.seconds <= 0 or args.pool <= 0:
        raise ValueError("Require 1 <= guard_ms < 300, warmup >= 0, seconds > 0 and pool > 0")
    if args.connections <= 0:
        raise ValueError("--connections must be positive")

    variants = {
        f"student-{args.pool}": ("student", args.pool),
        f"student-{2 * args.pool}": ("student", 2 * args.pool),
        "async": ("async", None),
    }
    output = args.output.resolve()
    output.mkdir(parents=True)
    info = {
        "machine": platform.node(), "seconds": args.seconds, "warmup": args.warmup,
        "guard_ms": args.guard_ms, "connections": args.connections,
        "rates": rates, "variants": variants,
    }
    (output / "run.json").write_text(json.dumps(info, indent=2) + "\n")
    fields = ["variant", *COLUMNS, *(f"diag_{key}" for key in DIAGNOSTICS)]
    with (output / "results.csv").open("w", newline="") as file:
        writer = csv.DictWriter(file, fieldnames=fields)
        writer.writeheader()
        for name, (impl, pool) in variants.items():
            for rate in rates:
                print(f"{name}, rate={rate}", flush=True)
                command = [
                    "bash", str(STUDENT / "run.sh"), "--impl", impl, "--rate", str(rate),
                    "--host", args.host, "--port", str(args.port), "--seconds", str(args.seconds),
                    "--connections", str(args.connections),
                    "--warmup", str(args.warmup), "--opt", f"guard_ms={args.guard_ms}", "--opt", "diag=1",
                ]
                if pool is not None:
                    command += ["--opt", f"pool={pool}"]
                result = subprocess.run(command, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                log = output / f"{name}-{rate}.log"
                log.write_text(result.stdout)
                if result.returncode != 0:
                    raise ValueError(f"Harness exited with code {result.returncode}. See {log}")
                row = parse_run(result.stdout, rate)
                writer.writerow({"variant": name, **row})
                file.flush()
                print(f"  {row['status']}  p99={row['p99ms']} ms  answered={row['answered_pct']}%")
                if row["status"] == "fails":
                    break
            else:
                print(f"  No fails recorded for {name}. Extend the rate list for the full report.")
    print(output / "results.csv")


def plot(output):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    info = json.loads((output / "run.json").read_text())
    with (output / "results.csv").open(newline="") as file:
        rows = list(csv.DictReader(file))
    variants = info["variants"]
    points = {name: [row for row in rows if row["variant"] == name] for name in variants}
    if any(not series for series in points.values()):
        raise ValueError("No measured rows for one or more configurations")
    failures = {name: next((row for row in series if row["status"] == "fails"), None)
                for name, series in points.items()}
    colors = dict(zip(points, ("tab:blue", "tab:orange", "tab:green")))

    pools = [name for name, (_, pool) in variants.items() if pool is not None]

    def draw(axis, selected, column, threshold, ylabel):
        for name in selected:
            series = points[name]
            _, pool = variants[name]
            label = name if pool is None else f"student-{pool}"
            axis.plot([int(row["rate"]) for row in series],
                      [float(row[column]) for row in series], "o-", label=label, color=colors[name])
            failed = failures[name]
            if failed is not None:
                axis.scatter(int(failed["rate"]), float(failed[column]), marker="x",
                             s=110, color=colors[name], zorder=5)
        axis.axhline(threshold, linestyle="--", color="gray", label=f"Порог {threshold:g}")
        axis.set(xlabel="Поиски/с", ylabel=ylabel)
        axis.grid(alpha=0.25)
        axis.legend()

    for filename, column, threshold, label in (
        ("pricer-p99.png", "p99ms", 300, "p99, мс"),
        ("pricer-answered.png", "answered_pct", 98, "Ключи с OK, %"),
    ):
        fig, axis = plt.subplots(layout="constrained")
        draw(axis, points, column, threshold, label)
        fig.savefig(output / filename, dpi=160)
        plt.close(fig)

    fig, axes = plt.subplots(1, 2, figsize=(10, 4), layout="constrained")
    draw(axes[0], pools, "p99ms", 300, "p99, мс")
    draw(axes[1], pools, "answered_pct", 98, "Ключи с OK, %")
    fig.savefig(output / "pricer-pools.png", dpi=160)
    plt.close(fig)
    print(f"Plots: {output}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    collect_args = commands.add_parser("collect")
    collect_args.add_argument("--output", type=Path, default=DEFAULT_OUTPUT, help="new directory")
    collect_args.add_argument("--rates", default="25,50,75,100,150,200,300,400")
    collect_args.add_argument("--pool", type=int, default=128, help="compare this pool with twice its size")
    collect_args.add_argument("--guard-ms", type=int, default=15)
    collect_args.add_argument("--seconds", type=float, default=20)
    collect_args.add_argument("--warmup", type=float, default=5)
    collect_args.add_argument("--host", default="127.0.0.1")
    collect_args.add_argument("--port", type=int, default=7700)
    collect_args.add_argument("--connections", type=int, default=DEFAULT_CONNECTIONS,
                              help="airline TCP connections per configuration")
    plot_args = commands.add_parser("plot")
    plot_args.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    args = parser.parse_args()
    try:
        if args.action == "collect":
            collect(args)
        else:
            plot(args.output)
    except (OSError, ValueError, ModuleNotFoundError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
