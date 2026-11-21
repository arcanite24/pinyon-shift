#!/usr/bin/env python3
"""Chase camera at speed for SPEC-CAMERAS (docs/specs/CAMERAS.md, Q51).

Our own tooling; nothing here contains game data.

    python -I tools/re/chase.py export <run> --output <csv> [--first F --last L]
    python -I tools/re/chase.py fit <run> [--first F --last L]

<run> is a tools/run-fh1-render-test.py output directory of a hidden run
with `--game-argument=--pinyon_shift_camera_trace=true` on the base build.
Every frame the runtime records one fh1.camera_trace event: the camera
controller's mode, its view matrix (world to camera, row vectors: the
first three rows hold the right, up and forward axes in their columns,
the fourth the translation), its vertical FOV, the active chase camera's own
state (its eye and look-at before the camera layers, heading, height
spring and slope hold time), the summed layer outputs, and the player
car's body pose (centre of mass, axes, velocity, speed, wheel contacts).

Samples whose state repeats the previous one exactly (two trace tasks run
in one game frame) are dropped. The game's frame time varies, so each
sample's dt comes from the car's displacement along its velocity (within
0.05 % of the height spring's own step, h += dt h', on the lap), or from
that step when the car is nearly still;
t is the sum of dt from the first exported sample.

`export` writes one CSV row per kept sample in the chase cameras (modes 0
and 1). `fit` replays the yaw and height springs of SPEC-CAMERAS from the
car's pose and prints how far the replay is from the trace.
"""
from __future__ import annotations

import argparse
import csv
import json
import math
import statistics
from pathlib import Path


def events(run: Path) -> list[dict]:
    found = []
    paths = sorted(Path(str(run) + ".state").glob("logs/*.jsonl")) + sorted(run.glob("**/logs/*.jsonl"))
    for path in paths:
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            if '"fh1.camera_trace"' in line:
                try:
                    found.append(json.loads(line))
                except json.JSONDecodeError:
                    pass
    return found


def nums(text: str) -> list[float]:
    return [float(v) for v in text.split(",")] if text else []


def dot(a, b) -> float:
    return sum(x * y for x, y in zip(a, b))


def sub(a, b) -> list[float]:
    return [x - y for x, y in zip(a, b)]


def wrap(a: float) -> float:
    return (a + math.pi) % (2 * math.pi) - math.pi


def parse(e: dict) -> dict | None:
    if not e.get("car") or not e.get("cam"):
        return None
    pos, axes, vel, speed, contact = e["car"].split(";")
    a = nums(axes)
    v = nums(e["view"])
    rot = [v[0:3], v[4:7], v[8:11]]
    trans = v[12:15]
    # Eye = -R t; the view's columns are the camera axes in the world
    # (right, up, forward).
    eye = [-sum(rot[j][i] * trans[i] for i in range(3)) for j in range(3)]
    col = lambda k: [rot[0][k], rot[1][k], rot[2][k]]
    cam = nums(e["cam"])
    return dict(frame=int(e["frame"]), mode=int(e["mode"]), pos=nums(pos), right=a[0:3], up=a[3:6],
                fwd=a[6:9], vel=nums(vel), speed=float(speed),
                contacts=sum(1 for c in contact.split(",") if int(c)), eye=eye,
                view_fwd=col(2), view_up=col(1), fov=math.degrees(float(e["fov"])),
                raw_eye=cam[4:7], raw_look=cam[8:11], theta=cam[12], omega=cam[13], h=cam[14],
                h_rate=cam[15], hold=cam[16], layers=nums(e.get("layers", "")))


def samples(run: Path, first: int, last: int) -> list[dict]:
    rows = []
    for e in events(run):
        r = parse(e)
        if not r or r["mode"] not in (0, 1) or not (first <= r["frame"] <= last):
            continue
        if rows and r["raw_eye"] == rows[-1]["raw_eye"] and r["pos"] == rows[-1]["pos"]:
            continue
        rows.append(r)
    if not rows:
        raise SystemExit("no chase samples")
    rows[0]["dt"], rows[0]["t"] = 0.0, 0.0
    for a, b in zip(rows, rows[1:]):
        dt = None
        vv = dot(b["vel"], b["vel"])
        if vv > 1.0:
            dt = dot(sub(b["pos"], a["pos"]), b["vel"]) / vv
        if (dt is None or not 0.004 < dt < 0.1) and abs(b["h_rate"]) > 0.05:
            dt = (b["h"] - a["h"]) / b["h_rate"]
        if dt is None or not 0.004 < dt < 0.1:
            dt = max(1, b["frame"] - a["frame"]) / 60   # parked: nothing moves
        b["dt"], b["t"] = dt, a["t"] + dt
        b["yaw_rate"] = wrap(heading(b) - heading(a)) / dt
    rows[0]["yaw_rate"] = 0.0
    return rows


def heading(r: dict) -> float:
    """Car heading in the chase camera's angle convention (the eye sits
    behind the centre of mass at world direction -(sin, cos) of
    -(theta + pi/2) in x, z)."""
    return -math.pi / 2 - math.atan2(r["fwd"][0], r["fwd"][2])


COLUMNS = ["t", "dt", "frame", "mode", "car_x", "car_y", "car_z", "car_right_x", "car_right_y", "car_right_z",
           "car_up_x", "car_up_y", "car_up_z", "car_fwd_x", "car_fwd_y", "car_fwd_z", "car_vx", "car_vy", "car_vz",
           "speed", "contacts", "eye_x", "eye_y", "eye_z", "view_fwd_x", "view_fwd_y", "view_fwd_z",
           "view_up_x", "view_up_y", "view_up_z", "fov_deg", "chase_eye_x", "chase_eye_y", "chase_eye_z",
           "chase_look_x", "chase_look_y", "chase_look_z", "chase_heading", "chase_heading_rate", "chase_h",
           "chase_h_rate", "slope_hold", "layer_dx", "layer_dy", "layer_dz", "layer_yaw_deg", "layer_pitch_deg",
           "layer_roll_deg", "layer_fov_deg"]


def layer_sums(r: dict) -> list[float]:
    """Summed camera layer outputs: car-space eye offset (x right, y up,
    z forward, m) and car-space yaw, pitch (positive down) and roll, and
    the FOV, in degrees."""
    L = r["layers"]
    if len(L) < 21:
        return [0.0] * 7
    return [L[8], L[9], L[10], *(math.degrees(v) for v in (L[4], L[5], L[6], L[20]))]


def cmd_export(args) -> None:
    rows = samples(args.run, args.first, args.last)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(COLUMNS)
        for r in rows:
            w.writerow([f"{r['t']:.5f}", f"{r['dt']:.5f}", r["frame"], r["mode"], *r["pos"], *r["right"], *r["up"],
                        *r["fwd"], *r["vel"], r["speed"], r["contacts"], *[f"{x:.4f}" for x in r["eye"]],
                        *[f"{x:.5f}" for x in r["view_fwd"]], *[f"{x:.5f}" for x in r["view_up"]],
                        f"{r['fov']:.4f}", *r["raw_eye"], *r["raw_look"], r["theta"], r["omega"], r["h"],
                        r["h_rate"], r["hold"], *[f"{x:.5f}" for x in layer_sums(r)]])
    print(f"wrote {len(rows)} chase samples, {rows[-1]['t']:.2f} s, to {args.output}")


def rms(xs) -> float:
    return math.sqrt(statistics.mean(x * x for x in xs))


def cmd_fit(args) -> None:
    rows = samples(args.run, args.first, args.last)
    k, d, s, wmax = 4.5, 4.4, 0.67, 2.0          # CameraSettings.ini FollowLowCam springs
    kh, dh = 30.0, 11.85
    out = {}
    for sign in (1, -1):
        th, w = rows[0]["theta"], rows[0]["omega"]
        err = []
        for a, b in zip(rows, rows[1:]):
            g = b["contacts"] / 4
            w += b["dt"] * g * (k * wrap(heading(a) - th) - d * (w + sign * s * b["yaw_rate"]))
            w = max(-wmax, min(wmax, w))
            th = wrap(th + w * b["dt"])
            err.append(wrap(th - b["theta"]))
        out[f"heading replay, yaw-rate term {'+' if sign > 0 else '-'}"] = dict(
            rms_deg=round(math.degrees(rms(err)), 3), max_deg=round(math.degrees(max(map(abs, err))), 3))
    # Height: implied target against the tilted plane under the car.
    pts = []
    for a, b in zip(rows, rows[1:]):
        target = a["h"] + ((b["h_rate"] - a["h_rate"]) / b["dt"] + dh * a["h_rate"]) / kh
        # This frame's eye direction and car up axis (the previous frame's
        # fit 50 times worse).
        dx, dz = b["raw_eye"][0] - b["pos"][0], b["raw_eye"][2] - b["pos"][2]
        n = b["up"]
        plane = -(n[0] * dx + n[2] * dz) / n[1]
        pts.append((plane, target))
    mx = statistics.mean(p for p, _ in pts)
    my = statistics.mean(t for _, t in pts)
    slope = sum((p - mx) * (t - my) for p, t in pts) / sum((p - mx) ** 2 for p, _ in pts)
    base = my - slope * mx
    out["height target = base + slope x plane"] = dict(
        base=round(base, 4), slope=round(slope, 4), rms_m=round(rms([t - base - slope * p for p, t in pts]), 4),
        plane_range=[round(min(p for p, _ in pts), 3), round(max(p for p, _ in pts), 3)])
    # Height replay with the plane term.
    h, hd = rows[0]["h"], rows[0]["h_rate"]
    err = []
    for (a, b), (plane, _) in zip(zip(rows, rows[1:]), pts):
        hd += b["dt"] * (kh * (base + plane - h) - dh * hd)
        h += b["dt"] * hd
        err.append(h - b["h"])
    out["height replay"] = dict(rms_m=round(rms(err), 4), max_m=round(max(map(abs, err)), 4))
    # Distance: r0 times sin(F) / sin(F + dF), F the tuning FOV, dF the FOV
    # layers' sum (the trace's FOV minus F).
    tune = 48.5 if rows[0]["mode"] == 0 else 58.0
    still = [r for r in rows if r["speed"] < 0.05 and abs(r["fov"] - tune) < 0.01]
    if still:
        f = math.radians(tune)
        r0 = statistics.mean(math.hypot(r["raw_eye"][0] - r["pos"][0], r["raw_eye"][2] - r["pos"][2]) for r in still)
        for name, fn in (("sin full", lambda d: math.sin(f) / math.sin(f + d)),
                         ("tan full", lambda d: math.tan(f) / math.tan(f + d)),
                         ("tan half", lambda d: math.tan(f / 2) / math.tan((f + d) / 2))):
            e = [math.hypot(r["raw_eye"][0] - r["pos"][0], r["raw_eye"][2] - r["pos"][2])
                 - r0 * fn(math.radians(r["fov"] - tune)) for r in rows if r["fov"] >= tune]
            out[f"distance, factor {name}"] = dict(r0=round(r0, 4), rms_m=round(rms(e), 4), max_m=round(max(map(abs, e)), 4))
    # Final view: chase eye plus the car-space offset along the car's axes;
    # chase direction pitched by the layers' pitch sum (positive down).
    if rows[0]["layers"]:
        de, dd = [], []
        for r in rows:
            dx, dy, dz, _, pitch, _, _ = layer_sums(r)
            eye = [r["raw_eye"][i] + dx * r["right"][i] + dy * r["up"][i] + dz * r["fwd"][i] for i in range(3)]
            de.append(math.dist(eye, r["eye"]))
            v = sub(r["raw_look"], r["raw_eye"])
            n = math.sqrt(dot(v, v))
            p0 = math.asin(v[1] / n) - math.radians(pitch)
            yaw = math.atan2(v[0], v[2])
            pred = [math.cos(p0) * math.sin(yaw), math.sin(p0), math.cos(p0) * math.cos(yaw)]
            dd.append(math.degrees(math.acos(max(-1.0, min(1.0, dot(pred, r["view_fwd"]))))))
        out["final eye from chase eye + offsets"] = dict(rms_m=round(rms(de), 4), max_m=round(max(de), 4))
        out["final direction from chase direction + pitch"] = dict(rms_deg=round(rms(dd), 3), max_deg=round(max(dd), 3))
    print(json.dumps(out, indent=1))


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub_ = p.add_subparsers(dest="command", required=True)
    for name, fn in (("export", cmd_export), ("fit", cmd_fit)):
        x = sub_.add_parser(name)
        x.add_argument("run", type=Path)
        x.add_argument("--first", type=int, default=0, help="first route frame")
        x.add_argument("--last", type=int, default=10 ** 9, help="last route frame")
        if name == "export":
            x.add_argument("--output", type=Path, required=True)
        x.set_defaults(func=fn)
    args = p.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
