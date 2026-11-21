#!/usr/bin/env python3
"""Race routes, AI lines and oracle races for M5 (docs/specs/EVENTS.md,
docs/specs/RACE_AI.md).

Nothing here contains game data: it reads the player's extracted files and
run logs and prints counts and measured times.

  census  the disc's events, tracks, route files and AI lines:
            race.py census --game-root .local/game/base --lines DIR
  line    one OWTM AI line file: layout check, length, offsets:
            race.py line DIR/route_158.owt
  run     an oracle race (config/render-tests/fh1-oracle-race.fh1test):
          every car's start slot, line crossings, lap and finish times,
          order, and the player's race time:
            race.py run .local/runs/m5-fr22-a --game-root .local/game/base --route 143

DIR is the extracted `aiopenworld.zip` member folder
`colorado/Ribbon_00` (route_NNN.owt).
"""
from __future__ import annotations

import argparse
import collections
import json
import math
import re
import sqlite3
import struct
import sys
from pathlib import Path

ROUTES = "media/tracks/colorado/Ribbon_00"


# ------------------------------------------------------------- route files

def route_file(game: Path, number: int) -> dict[str, tuple] | None:
    """NamedTransform name -> (position, facing, extra attributes)."""
    path = game / ROUTES / f"TrackRoute{number:03d}.xml"
    if not path.exists():
        return None
    text = path.read_text(encoding="utf-8", errors="replace")
    out = {}
    for m in re.finditer(r"<NamedTransform name='([^']*)'([^>]*)>\s*<Transform ([^/]*)/>", text):
        a = dict(re.findall(r"([\w.]+)='([^']*)'", m.group(3)))
        extra = dict(re.findall(r"([\w.]+)='([^']*)'", m.group(2)))
        out[m.group(1)] = (tuple(float(a[f"pos.{k}"]) for k in "xyz"),
                           tuple(float(a[f"facing.{k}"]) for k in "xyz"), extra)
    return out


def kind(name: str) -> str:
    return re.sub(r"_\d+[a-z]?$", "", name)


# ---------------------------------------------------------------- AI lines

LINE_HEADER = struct.Struct(">4s7I")   # magic, version, 0, 0, count, closed, 0, 0
LINE_POINT = struct.Struct(">12f")     # centre xyz w, lateral xyz w, offset, 3 x 0
LINE_TRAILER = 16                      # magic and version again, 8 zero bytes


def read_line(path: Path) -> dict:
    data = path.read_bytes()
    magic, version, _, _, count, closed, _, _ = LINE_HEADER.unpack_from(data, 0)
    if magic != b"OWTM":
        raise ValueError(f"{path}: not an OWTM file")
    size = LINE_HEADER.size + count * LINE_POINT.size + LINE_TRAILER
    if len(data) != size:
        raise ValueError(f"{path}: {len(data)} bytes, expected {size}")
    points = [LINE_POINT.unpack_from(data, LINE_HEADER.size + i * LINE_POINT.size)
              for i in range(count)]
    trailer = data[-LINE_TRAILER:]
    return dict(version=version, closed=closed, points=points,
                trailer_ok=trailer[:8] == data[:8] and not any(trailer[8:]))


def racing_line(points) -> list[tuple[float, float, float]]:
    """The line the AI follows: centre + offset x lateral vector."""
    return [(p[0] + p[8] * p[4], p[1] + p[8] * p[5], p[2] + p[8] * p[6]) for p in points]


def path_length(xyz, closed=False) -> float:
    total = sum(math.dist(a, b) for a, b in zip(xyz, xyz[1:]))
    return total + (math.dist(xyz[-1], xyz[0]) if closed else 0.0)


def cmd_line(args) -> int:
    line = read_line(args.file)
    pts = line["points"]
    centre = [p[:3] for p in pts]
    lateral = [math.hypot(*p[4:7]) for p in pts]
    steps = [math.dist(a, b) for a, b in zip(centre, centre[1:])]
    perp = []
    for a, b in zip(pts, pts[1:]):
        d = [b[k] - a[k] for k in range(3)]
        n = math.hypot(*d) * math.hypot(*a[4:7])
        perp.append(abs(sum(d[k] * a[4 + k] for k in range(3))) / n if n else 0.0)
    print(json.dumps(dict(
        points=len(pts), closed=line["closed"], trailer_ok=line["trailer_ok"],
        centre_length_m=round(path_length(centre, line["closed"]), 1),
        line_length_m=round(path_length(racing_line(pts), line["closed"]), 1),
        step_m=[round(min(steps), 3), round(sorted(steps)[len(steps) // 2], 3), round(max(steps), 3)],
        lateral_m=[round(min(lateral), 3), round(max(lateral), 3)],
        offset=[round(min(p[8] for p in pts), 3), round(max(p[8] for p in pts), 3)],
        max_cos_lateral_tangent=round(max(perp), 4),
        zero_words=all(p[3] == p[7] == p[9] == p[10] == p[11] == 0 for p in pts)), indent=2))
    return 0


# ------------------------------------------------------------------ census

def cmd_census(args) -> int:
    game = args.game_root
    db = sqlite3.connect(f"file:{game / 'media/db/gamedb.slt'}?mode=ro", uri=True)
    q = lambda s, *a: db.execute(s, a).fetchall()
    files = sorted(int(p.name[10:13]) for p in (game / ROUTES).glob("TrackRoute*.xml"))
    lines = {}
    if args.lines:
        for p in sorted(args.lines.glob("route_*.owt")):
            lines[int(p.stem[6:])] = read_line(p)
    tracks = {r[0]: r for r in q("SELECT id, RouteId, RibbonConfiguration, Length FROM Tracks")}
    races = q("SELECT r.TrackId, r.NumLaps, e.CareerTypeId, e.NumberOfDrivers, "
              "e.PlayerGridPosition FROM Races r JOIN Events e ON e.Id = r.EventId")
    out = dict(route_files=len(files), line_files=len(lines),
               lines_closed=collections.Counter(l["closed"] for l in lines.values()),
               line_trailers_ok=sum(l["trailer_ok"] for l in lines.values()),
               tracks=len(tracks), races=len(races), events=q("SELECT COUNT(*) FROM Events")[0][0])
    by = collections.Counter()
    for track, laps, ctype, drivers, grid in races:
        t = tracks[track]
        rt = route_file(game, t[1]) if t[1] >= 0 else None
        cps = sum(1 for n in (rt or {}) if re.fullmatch(r"route_checkpoint_\d+", n))
        by[(ctype, t[2], "line" if t[1] in lines else "no line", "checkpoints" if cps else "none")] += 1
    out["races_by_type_ribbon_line_checkpoints"] = {str(k): v for k, v in sorted(by.items())}
    kinds = collections.Counter()
    for n in files:
        for name in route_file(game, n):
            kinds[kind(name)] += 1
    out["transform_kinds"] = dict(kinds.most_common(12))
    out["laps"] = dict(sorted(collections.Counter(r[1] for r in races).items()))
    out["player_grid"] = dict(sorted(collections.Counter(r[4] for r in races).items()))
    out["drivers"] = dict(sorted(collections.Counter(r[3] for r in races).items()))
    print(json.dumps(out, indent=2, default=str))
    return 0


# --------------------------------------------------------------- oracle run

def log_events(run: Path) -> list[dict]:
    found = []
    for path in sorted(Path(str(run) + ".state").glob("logs/*.jsonl")) + sorted(run.glob("**/logs/*.jsonl")):
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            if '"event":"fh1.physics_trace"' in line or '"event":"ai.' in line or "race_trace" in line:
                try:
                    found.append(json.loads(line))
                except json.JSONDecodeError:
                    pass
    return found


def cmd_run(args) -> int:
    game = args.game_root
    rt = route_file(game, args.route)
    slots = [rt[n] for n in sorted(rt) if n.startswith("start_location")]
    gantry = rt.get("start_gantry_cannon_00")
    trigger = rt.get("end_race_cannon_trigger")
    if args.gate == "cannons":
        # sprint finish: the last pair of finish cannons, along their facing,
        # moved --gate-offset metres forward (docs/specs/EVENTS.md)
        left = rt[max(n for n in rt if n.startswith("end_race_cannon_left_"))]
        right = rt[max(n for n in rt if n.startswith("end_race_cannon_right_"))]
        forward = left[1]
        fn = math.hypot(forward[0], forward[2])
        fx, fz = forward[0] / fn, forward[2] / fn
        gate = ((left[0][0] + right[0][0]) / 2 + args.gate_offset * fx, 0.0,
                (left[0][2] + right[0][2]) / 2 + args.gate_offset * fz)
    else:
        forward = slots[0][1]
        fn = math.hypot(forward[0], forward[2])
        fx, fz = forward[0] / fn, forward[2] / fn
        gate = gantry[0] if gantry and args.gate == "gantry" else trigger[0]
    events = log_events(args.run)
    traces = [e for e in events if e.get("event") == "fh1.physics_trace" and e.get("poses")
              and e.get("mode") == args.mode]
    # car pointer -> list of (frame, t_ms, x, y, z, speed, driver, mass, path)
    cars = collections.defaultdict(list)
    for e in traces:
        poses = {}
        for item in e["poses"].split("|"):
            f = item.split(":")
            poses[f[0]] = f
        for item in e["cars"].split("|"):
            c = item.split(":")
            pose = poses.get(c[0])
            if not pose:
                continue
            cars[c[1]].append((int(e["frame"]), float(e["t_ms"]) / 1000.0, float(pose[1]), float(pose[2]),
                               float(pose[3]), float(c[3]), int(c[2]), float(pose[4]), int(pose[5]),
                               float(c[6]), float(c[7])))
    result = dict(cars={})
    for samples in cars.values():
        samples.sort()
    # The start signal: the player's car is under the title's AI (the seed's
    # autopilot), whose gas opens within one step of race time 0
    # (CAR_PHYSICS.md, "Oracle lap for the M3 gate"). Opponents rev on the
    # grid before it, so their gas is no start mark.
    player = next(s for s in cars.values() if s[0][6] == 0)
    t0 = next(s[1] for s in player if s[9] > 0.5)
    result["start_t_host_first_gas"] = t0
    # With the race statistics trace (PINYON_SHIFT_RALLY_TRACE, set by the
    # runner for expect-race-finish), bound the race clock's zero on the host
    # clock: each running sample's race time against the host times of the
    # trace events in the same UTC second. The bounds also test that the race
    # clock runs at the host's rate.
    host_by_second = collections.defaultdict(list)
    for e in traces:
        host_by_second[e["utc"]].append(float(e["t_ms"]) / 1000.0)
    low, high = -math.inf, math.inf
    for e in events:
        if "race_trace" in e.get("event", "") and e.get("started") == "1" and e.get("ended") == "0"                 and float(e.get("time_72", 0)) > 0 and e["utc"] in host_by_second:
            hosts = host_by_second[e["utc"]]
            low = max(low, min(hosts) - float(e["time_72"]))
            high = min(high, max(hosts) - float(e["time_72"]))
    if low > -math.inf:
        result["race_clock_zero_host_bounds"] = (round(low, 3), round(high, 3))
        t0 = (low + high) / 2
    result["start_t_host"] = t0
    for car, samples in cars.items():
        before = [s for s in samples if s[1] < t0]
        start = before[-1] if before else samples[0]
        slot = min(range(len(slots)), key=lambda i: (slots[i][0][0] - start[2]) ** 2 + (slots[i][0][2] - start[4]) ** 2)
        slot_d = math.dist((slots[slot][0][0], slots[slot][0][2]), (start[2], start[4]))
        rev = next((s[1] for s in before if s[9] > 0.5), None)
        moved = next((s[1] for s in samples if s[1] >= t0 - 1 and
                      math.dist((s[2], s[4]), (start[2], start[4])) > 0.5), None)
        cross = []
        race = [s for s in samples if s[1] >= t0]
        for a, b in zip(race, race[1:]):
            da = (a[2] - gate[0]) * fx + (a[4] - gate[2]) * fz
            db_ = (b[2] - gate[0]) * fx + (b[4] - gate[2]) * fz
            near = math.dist((a[2], a[4]), (gate[0], gate[2])) < 60 and a[1] > t0
            if da < 0 <= db_ and near:
                w = -da / (db_ - da)
                cross.append(round(a[1] + w * (b[1] - a[1]) - t0, 3))
        finish = None
        if args.laps:
            # the grid stands behind the line, so crossing 0 is the start
            finish = cross[args.laps] if len(cross) > args.laps else None
        elif cross:
            finish = cross[0]
        dist = sum(math.dist(a[2:5], b[2:5]) for a, b in zip(race, race[1:])
                   if finish is None or a[1] - t0 <= finish)
        result["cars"][car] = dict(
            driver=start[6], mass=round(start[7], 2), slot=slot, slot_offset_m=round(slot_d, 2),
            grid_xz=(round(start[2], 2), round(start[4], 2)),
            rev_before_start_s=round(t0 - rev, 3) if rev else None,
            moved_after_start_s=round(moved - t0, 3) if moved else None,
            crossings_s=cross, finish_s=finish,
            laps_s=[round(b - a, 3) for a, b in zip(cross, cross[1:])],
            distance_to_finish_m=round(dist, 1),
            step_paths=sorted(collections.Counter(s[8] for s in race).items()))
    order = sorted((v["finish_s"], k) for k, v in result["cars"].items() if v["finish_s"] is not None)
    for place, (_, k) in enumerate(order, 1):
        result["cars"][k]["place"] = place
    race = [e for e in events if "race_trace" in e.get("event", "")]
    if race:
        result["player_race_trace_last"] = race[-1]
    ai = [e for e in events if e.get("event") == "ai.trace"]
    result["ai_trace"] = dict(samples=len(ai),
                              modes=dict(collections.Counter(e.get("mode") for e in ai)),
                              rubber_band_on=sum(e.get("rubber_band") == "1" for e in ai),
                              catch_up_on=sum(e.get("catch_up") == "1" for e in ai),
                              skills=sorted({e.get("skill_id") for e in ai}),
                              rubber_band_ids=sorted({e.get("rubber_band_id") for e in ai}))
    print(json.dumps(result, indent=1))
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("census")
    p.add_argument("--game-root", type=Path, required=True)
    p.add_argument("--lines", type=Path)
    p.set_defaults(func=cmd_census)
    p = sub.add_parser("line")
    p.add_argument("file", type=Path)
    p.set_defaults(func=cmd_line)
    p = sub.add_parser("run")
    p.add_argument("run", type=Path)
    p.add_argument("--game-root", type=Path, required=True)
    p.add_argument("--route", type=int, required=True)
    p.add_argument("--gate", choices=("gantry", "trigger", "cannons"), default="gantry")
    p.add_argument("--gate-offset", type=float, default=0.0)
    p.add_argument("--mode", default="3", help="game mode of the race's trace events (3 festival race)")
    p.add_argument("--laps", type=int, help="circuit laps (the finish is crossing number LAPS); "
                   "without it the first crossing of the gate is the finish")
    p.set_defaults(func=cmd_run)
    args = parser.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
