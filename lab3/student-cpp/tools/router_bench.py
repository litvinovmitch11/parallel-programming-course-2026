"""Collect stage 1 router timings and plot the results of a completed collection."""

import argparse
import csv
import json
import platform
import re
import subprocess
from dataclasses import dataclass
from pathlib import Path
from statistics import median
from tempfile import TemporaryDirectory

LAB = Path(__file__).resolve().parents[2]
DEFAULT_OUTPUT = LAB / "student-cpp/out/router-bench"
HEAVY_QUERIES = (1, 2, 6)


@dataclass(frozen=True)
class Config:
    mode: str
    threads: int = 1
    chunk: int = 0

    def flags(self):
        if self.mode == "static":
            return ["--static", str(self.threads)]
        if self.mode == "dynamic":
            return ["--dynamic", str(self.threads), str(self.chunk)]
        return []


@dataclass
class Sample:
    elapsed_ns: int
    first_legs: int
    count: int
    worker_routes: list[int]
    worker_elapsed_ns: list[int]


def thread_counts(cpu_count):
    powers = []
    threads = 1
    while threads < cpu_count:
        powers.append(threads)
        threads *= 2
    return [*powers, cpu_count, 2 * cpu_count]


def chunk_sizes(first_legs):
    # At the largest size the query has at most four chunks.
    largest = max(5, (first_legs + 3) // 4)
    sizes = {round(largest ** (step / 6)) for step in range(7)}
    for size in range(1, 6):
        if len(sizes) >= 5:
            break
        sizes.add(size)
    return sorted(sizes)


def measure(router, schedule, query_file, query_ids, config, warmup, runs, expected):
    command = [str(router), str(schedule), str(query_file), *config.flags(),
               "--metrics", str(warmup), str(runs)]
    output = subprocess.run(command, check=True, text=True, stdout=subprocess.PIPE).stdout
    samples = {number: [] for number in query_ids}
    for row in csv.reader(output.splitlines()):
        position, run, elapsed_ns, count, first_legs, *worker_values = map(int, row)
        if not 1 <= position <= len(query_ids):
            raise ValueError(f"Unexpected query position {position}")
        query = query_ids[position - 1]
        observations = samples[query]
        worker_routes = worker_values[:config.threads]
        worker_elapsed_ns = worker_values[config.threads:]
        if (run != len(observations) + 1 or elapsed_ns <= 0 or first_legs < 0
                or count != expected[query] or len(worker_routes) != config.threads
                or len(worker_elapsed_ns) != config.threads
                or any(not 0 <= elapsed <= elapsed_ns for elapsed in worker_elapsed_ns)
                or any(routes < 0 for routes in worker_routes) or sum(worker_routes) != count):
            raise ValueError(f"Inconsistent metrics for {config}, Q{query}, sample {run}")
        observations.append(Sample(elapsed_ns, first_legs, count, worker_routes, worker_elapsed_ns))
    if any(len(observations) != runs for observations in samples.values()):
        raise ValueError(f"Incomplete metrics for {config}")
    return samples


def write_csv(path, header, rows):
    with path.open("w", newline="", encoding="utf-8") as file:
        writer = csv.writer(file)
        writer.writerow(header)
        writer.writerows(rows)


def collect(args):
    if args.warmup < 1 or args.runs < 5 or args.chunk < 1:
        raise ValueError("Require --warmup >= 1, --runs >= 5 and --chunk >= 1")
    cpu_count = int(subprocess.check_output(["nproc"], text=True))
    threads = thread_counts(cpu_count)
    data = LAB / "data"
    heavy = HEAVY_QUERIES[0]
    query_ids = (*HEAVY_QUERIES, args.light_query)
    queries = (data / "queries.txt").read_text().splitlines()
    expected = {
        int(query): int(count) for query, count in
        re.findall(r"^Q(\d+) \S+ \S+ \d+ count=(\d+)", (data / "expected-stage1.txt").read_text(), re.M)
    }
    router = args.router.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True)
    results = {}
    first_legs = {}

    with TemporaryDirectory(prefix="router-queries-") as directory, \
            (output / "samples.csv").open("w", newline="", encoding="utf-8") as raw:
        selected = Path(directory) / "selected.txt"
        selected.write_text("".join(f"{queries[number - 1]}\n" for number in query_ids))
        heavy_file = Path(directory) / "heavy.txt"
        heavy_file.write_text(queries[heavy - 1] + "\n")
        writer = csv.writer(raw)
        writer.writerow(("query", "mode", "threads", "chunk", "sample", "elapsed_ns",
                         "count", "first_legs", "worker_routes", "worker_elapsed_ns"))

        def run(config, numbers, query_file):
            print(f"{config.mode}: threads={config.threads}, chunk={config.chunk}; "
                  f"{', '.join(f'Q{number}' for number in numbers)}", flush=True)
            measured = measure(router, data / "schedule.bin", query_file, numbers, config,
                               args.warmup, args.runs, expected)
            for number, observations in measured.items():
                first_legs.setdefault(number, observations[0].first_legs)
                if any(sample.first_legs != first_legs[number] for sample in observations):
                    raise ValueError(f"Inconsistent number of first legs for Q{number}")
                results[number, config] = observations
                writer.writerows(
                    (f"Q{number}", config.mode, config.threads, config.chunk, run_number,
                     sample.elapsed_ns, sample.count, sample.first_legs,
                     ";".join(map(str, sample.worker_routes)),
                     ";".join(map(str, sample.worker_elapsed_ns)))
                    for run_number, sample in enumerate(observations, 1)
                )
            raw.flush()

        sequential = Config("sequential")
        scaling = [Config(mode, count, args.chunk if mode == "dynamic" else 0)
                   for count in threads for mode in ("static", "dynamic")]
        run(sequential, query_ids, selected)
        for config in scaling:
            run(config, query_ids, selected)

        sweep = [
            Config("dynamic", cpu_count, size) for size in chunk_sizes(first_legs[heavy])
        ]
        for config in sweep:
            if (heavy, config) not in results:
                run(config, (heavy,), heavy_file)

    elapsed = {key: [sample.elapsed_ns for sample in observations]
               for key, observations in results.items()}
    medians = {key: median(times) for key, times in elapsed.items()}
    write_csv(output / "speedup.csv",
              ("query", "mode", "threads", "chunk", "median_ns", "speedup", "min_ns", "max_ns"),
              ((f"Q{number}", config.mode, config.threads, config.chunk,
                medians[number, config], medians[number, sequential] / medians[number, config],
                min(elapsed[number, config]), max(elapsed[number, config]))
               for number in query_ids for config in (sequential, *scaling)))
    write_csv(output / "chunk_size.csv", ("query", "threads", "chunk", "tasks", "median_ns"),
              ((f"Q{heavy}", cpu_count, config.chunk,
                (first_legs[heavy] + config.chunk - 1) // config.chunk, medians[heavy, config])
               for config in sweep))

    simplest = Config("static", cpu_count)
    fastest = min([*scaling, *sweep], key=lambda config: medians[heavy, config])
    rows = []
    for role, config in (("simplest", simplest), ("fastest", fastest)):
        observations = results[heavy, config]
        sample_index, sample = min(enumerate(observations, 1),
                                   key=lambda item: abs(item[1].elapsed_ns - medians[heavy, config]))
        rows.extend((f"Q{heavy}", role, config.mode, config.threads, config.chunk,
                     sample_index, sample.elapsed_ns, worker, routes,
                     sample.worker_elapsed_ns[worker - 1])
                    for worker, routes in enumerate(sample.worker_routes, 1))
    write_csv(output / "workers.csv",
              ("query", "role", "mode", "threads", "chunk", "sample",
               "elapsed_ns", "worker", "routes", "worker_elapsed_ns"), rows)
    info = {
        "P": cpu_count, "machine": platform.node(), "os": platform.platform(), "router": str(router),
        "threads": sorted({config.threads for config in scaling}),
        "warmup_per_query": args.warmup, "samples_per_query": args.runs,
        "scaling_chunk": args.chunk,
        "queries": {f"Q{number}": queries[number - 1] for number in query_ids},
        "profile_query": f"Q{heavy}", "profile_first_legs": first_legs[heavy],
    }
    (output / "run.json").write_text(json.dumps(info, ensure_ascii=False, indent=2) + "\n")
    print(f"Done. P={cpu_count}; data: {output}")


def read_csv(path):
    with path.open(newline="", encoding="utf-8") as file:
        return list(csv.DictReader(file))


def plot(output):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.ticker import MaxNLocator

    info = json.loads((output / "run.json").read_text())
    scaling = read_csv(output / "speedup.csv")
    sweep = read_csv(output / "chunk_size.csv")
    profiles = read_csv(output / "workers.csv")
    threads = info["threads"]
    mode_names = {"static": "Статический", "dynamic": "Динамический"}

    def save(fig, filename):
        fig.savefig(output / filename, dpi=160, bbox_inches="tight")
        plt.close(fig)

    for query, description in info["queries"].items():
        fig, axis = plt.subplots(layout="constrained")
        rows = [row for row in scaling if row["query"] == query]
        baseline = float(next(row["median_ns"] for row in rows if row["mode"] == "sequential"))
        for mode, label in mode_names.items():
            series = [row for row in rows if row["mode"] == mode]
            x = [int(row["threads"]) for row in series]
            y = [float(row["speedup"]) for row in series]
            if mode == "dynamic":
                label += f", порция {series[0]['chunk']}"
            lower = [speed - baseline / float(row["max_ns"]) for speed, row in zip(y, series)]
            upper = [baseline / float(row["min_ns"]) - speed for speed, row in zip(y, series)]
            axis.errorbar(x, y, yerr=[lower, upper], fmt="o-", capsize=3, label=label)
        axis.plot(threads, threads, "--", color="gray", label="Идеальное y = x")
        axis.set_xscale("log", base=2)
        axis.set_yscale("log", base=2)
        axis.yaxis.set_major_formatter("{x:g}")
        axis.set_xticks(threads, [str(count) for count in threads])
        axis.set(xlabel="Потоки", ylabel="Ускорение", title=f"{query} · {description}")
        axis.grid(alpha=0.25)
        axis.legend()
        save(fig, f"speedup-{query}.png")

    query = info["profile_query"]
    fig, axis = plt.subplots()
    chunks = [int(row["chunk"]) for row in sweep]
    axis.plot(chunks, [float(row["median_ns"]) / 1e6 for row in sweep], "o-")
    axis.set_xscale("log", base=2)
    axis.set_xticks(chunks, [str(chunk) for chunk in chunks], rotation=40)
    axis.set(xlabel="Первые рейсы в порции", ylabel="Медиана, мс",
             title=f"{query} · динамический режим при P = {info['P']}")
    axis.grid(alpha=0.25)
    save(fig, f"chunk-size-{query}.png")

    fig, axes = plt.subplots(1, 2, figsize=(11, 4), sharey=True, layout="constrained")
    for axis, role in zip(axes, ("simplest", "fastest")):
        series = [row for row in profiles if row["role"] == role]
        config = series[0]
        title = f"{mode_names[config['mode']]} · {config['threads']} пот."
        if int(config["chunk"]):
            title += f", порция {config['chunk']}"
        workers = [int(row["worker"]) for row in series]
        times = [int(row["worker_elapsed_ns"]) / 1e6 for row in series]
        longest = max(times)
        total = int(config["elapsed_ns"]) / 1e6
        active = sum(time > 0 for time in times)
        axis.bar(workers, times, color=["tab:orange" if time == longest else "tab:blue" for time in times])
        axis.axhline(longest, color="tab:orange", linestyle="--", alpha=0.7)
        axis.set(title=f"{title}\nЗапрос {total:.1f} мс · самый долгий поток {longest:.1f} мс\n"
                       f"Работали {active} из {len(workers)}",
                 xlabel="Поток", xlim=(0.5, len(workers) + 0.5))
        axis.xaxis.set_major_locator(MaxNLocator(nbins=10, integer=True))
    axes[0].set_ylabel("Время работы, мс")
    fig.suptitle(f"{query} · работа потоков")
    save(fig, f"workers-{query}.png")
    print(f"Plots: {output}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    collection = commands.add_parser("collect")
    collection.add_argument("--router", type=Path, default=LAB / "student-cpp/build/router")
    collection.add_argument("--output", type=Path, default=DEFAULT_OUTPUT, help="new directory")
    collection.add_argument("--light-query", type=int, choices=range(11, 21), default=11)
    collection.add_argument("--warmup", type=int, default=2)
    collection.add_argument("--runs", type=int, default=5)
    collection.add_argument("--chunk", type=int, default=2, help="dynamic chunk for scaling")
    plots = commands.add_parser("plot")
    plots.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    args = parser.parse_args()
    try:
        if args.command == "collect":
            collect(args)
        else:
            plot(args.output)
    except ModuleNotFoundError as error:
        parser.exit(1, f"Plotting requires Matplotlib ({error}).\n")
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
