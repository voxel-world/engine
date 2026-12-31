import argparse
import csv
import math

COUNTERS = {
    "index", "elapsed_ms", "since_last_ms", "light_bricks", "light_waiting", "sky_uploads",
    "sky_waiting", "occupancy_packed", "occupancy_queued", "cascades drawn", "jobs_terrain",
    "meshes_pending", "meshes_waiting", "meshes_meshing", "meshes_writing",
    "jobs_mesh", "grid_pending", "grid_staged", "grid_ready", "tiles_pending", "reads_pending",
}
TOTALS = {"frame", "world_render", "renderer", "gpu_frame", "gpu_world_pass", "begin_frame"}


def load(path):
    with open(path, newline="", encoding="utf-8-sig") as source:
        reader = csv.reader(source)
        head = next(reader, [])
        columns = {name: [] for name in head}
        required = {"frame", "elapsed_ms", "since_last_ms", "begin_frame"}
        if not required.issubset(columns) or len(columns) != len(head):
            raise ValueError("missing or duplicate trace columns")
        for row in reader:
            if len(row) != len(head):
                raise ValueError(f"incomplete trace row {reader.line_num}")
            for name, text in zip(head, row):
                value = float(text)
                if not math.isfinite(value):
                    raise ValueError(f"invalid {name} in trace row {reader.line_num}")
                columns[name].append(value)
    if not columns["frame"]:
        raise ValueError("empty trace")
    return head, columns


def percentile(values, share):
    if not values:
        return math.nan
    ordered = sorted(values)
    at = min(len(ordered) - 1, max(0, math.ceil(share * len(ordered)) - 1))
    return ordered[at]


def describe(title, picked, columns, head, budget):
    if not picked:
        print(f"{title}: no frames")
        return
    cpu = [columns["frame"][i] - columns["begin_frame"][i] for i in picked]
    gpu = [columns["gpu_frame"][i] for i in picked] if "gpu_frame" in columns else []
    work = [max(c, g) for c, g in zip(cpu, gpu)] if gpu else cpu
    gap = [columns["since_last_ms"][i] for i in picked]
    seconds = (columns["elapsed_ms"][picked[-1]] - columns["elapsed_ms"][picked[0]]) / 1000.0

    print(f"{title}: {len(picked)} frames over {seconds:.1f} s")
    if not gpu:
        print("  GPU timestamps unavailable, work includes CPU only")
    print(f"  {'':10} {'p50':>6} {'p99':>6} {'p99.9':>6} {'max':>6} {'over':>7}")
    for name, values in (("work", work), ("cpu work", cpu), ("gpu", gpu), ("interval", gap)):
        if not values:
            continue
        over = 100.0 * sum(v > budget for v in values) / len(values)
        print(
            f"  {name:10} {percentile(values, 0.5):6.2f} {percentile(values, 0.99):6.2f} "
            f"{percentile(values, 0.999):6.2f} {max(values):6.2f} {over:6.2f}%"
        )

    late = [i for i, w in zip(picked, work) if w > budget]
    if not late:
        return
    stages = [name for name in head if name not in COUNTERS and name not in TOTALS]
    spent = {name: sum(columns[name][i] for i in late) / len(late) for name in stages}
    worst = {name: max(columns[name][i] for i in picked) for name in stages}
    print(f"  stages in the {len(late)} frames over {budget:g} ms (mean there, max in phase):")
    for name, mean in sorted(spent.items(), key=lambda item: -item[1])[:10]:
        print(f"    {name:24} {mean:6.3f} {worst[name]:7.2f}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("trace")
    parser.add_argument("--budget", type=float, default=1.0)
    parser.add_argument("--start-ms", type=float, default=1500.0)
    args = parser.parse_args()

    try:
        head, columns = load(args.trace)
    except (OSError, ValueError, csv.Error) as error:
        parser.error(str(error))
    elapsed = columns["elapsed_ms"]
    start = [i for i, t in enumerate(elapsed) if t <= args.start_ms]
    run = [i for i, t in enumerate(elapsed) if t > args.start_ms]

    print(f"{args.trace}: first frame at {elapsed[0]:.0f} ms")
    describe(f"start (to {args.start_ms:g} ms)", start, columns, head, args.budget)
    describe("run", run, columns, head, args.budget)


main()
