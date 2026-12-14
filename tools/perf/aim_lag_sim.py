"""Offline closed-loop model of the shipped aim controller on a constant-velocity target.

NOT a measurement of the running game. It replays, tick by tick, the exact
arithmetic of the live path with the parameters read from the live config
(build/cuda/Release/config.ini + node_graphs.ini, UNIFIED profile):

  speed curve      mouse.cpp:832-845   graphSpeedCurve
  mouse delta      mouse.cpp:847-875   graphMouseDelta (fov_scaled=0, legacy_fps=0)
  FPS normalizer   node_graph.cpp:2893-2907  NormalizeFps (base_fps=30, enabled=1,
                   preserve_fraction=0 -> trunc(float) to int counts; factor=base/fps)
  tick cadence     mouse.cpp:23-29     1 / captureFps
  live wiring      SpeedCurve(9) -> Target(5/16..) -> MouseDelta(10) ->
                   NormalizeFps(33, FPS pin <- CaptureFps(34)) ->
                   WindMotion(11, enabled=0) -> output(6)
  live params      detection 320, fov_x 106, fov_y 74, sens 1, yaw=pitch=0.022,
                   min_speed=max_speed=0.1, snap_radius 1.5, near_radius 25,
                   exponent 3, snap_boost 1.15, capture_fps 60

Assumption: the in-game sensitivity matches yaw/pitch, so 1 emitted count moves
the crosshair by yaw*sens degrees = 0.022*320/106 = 0.0664 detection px.
If the real sensitivity is lower, the real gain is lower and the lag larger.

Usage: python tools/perf/aim_lag_sim.py [--speed 200]
"""
from __future__ import annotations

import argparse
import math

W = H = 320.0
FOV_X, FOV_Y = 106.0, 74.0
SENS, YAW, PITCH = 1.0, 0.022, 0.022
SNAP_RADIUS, NEAR_RADIUS, EXPONENT, SNAP_BOOST = 1.5, 25.0, 3.0, 1.15
MAX_DISTANCE = 0.0
BASE_FPS = 30.0
SCREEN_SCALE = 1920.0 / W
COUNTS_PER_PX_X = (FOV_X / W) / (SENS * YAW)          # mouse.cpp:864
PX_PER_COUNT_X = 1.0 / COUNTS_PER_PX_X                 # calibrated game


def speed_curve(distance: float, min_s: float, max_s: float) -> float:
    if distance < SNAP_RADIUS:
        return min_s * SNAP_BOOST
    if NEAR_RADIUS > 0 and distance < NEAR_RADIUS:
        curve = 1.0 - (1.0 - distance / NEAR_RADIUS) ** EXPONENT
        return min_s + (max_s - min_s) * curve
    return min_s + (max_s - min_s) * min(1.0, distance / max(1.0, MAX_DISTANCE))


def tick(cx: float, tx: float, min_s: float, max_s: float, fps: float,
         normalize: bool, truncate: bool) -> float:
    ex = tx - cx
    sp = speed_curve(abs(ex), min_s, max_s)
    dx = ex * COUNTS_PER_PX_X * sp                     # graphMouseDelta
    if normalize:
        factor = BASE_FPS / fps if fps > BASE_FPS else 1.0
        dx *= factor
    if truncate:                                       # NormalizeFps truncates; MouseDelta too
        dx = math.trunc(max(-32767.0, min(32767.0, dx)))
    return cx + dx * PX_PER_COUNT_X


def run(R: float, min_s: float, max_s: float, fps: float, normalize: bool = True,
        truncate: bool = True, ticks: int = 4000):
    dt = 1.0 / fps
    cx = tx = W / 2.0
    errs = []
    for i in range(ticks):
        tx += R * dt
        cx = tick(cx, tx, min_s, max_s, fps, normalize, truncate)
        if tx > W - 40:                                # keep target in frame, preserve error
            tx -= 240.0
            cx -= 240.0
        if i >= ticks * 3 // 4:
            errs.append(abs(tx - cx))
    mean_err = sum(errs) / len(errs)
    return mean_err, mean_err / R * 1000.0


def settle(min_s: float, max_s: float, fps: float, tol: float = 2.0,
           start: float = 100.0, ticks: int = 6000):
    cx, tx = W / 2.0, W / 2.0 + start
    for i in range(ticks):
        cx = tick(cx, tx, min_s, max_s, fps, True, True)
        if abs(tx - cx) < tol:
            return i + 1, abs(tx - cx)
    return -1, abs(tx - cx)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--speed", type=float, default=200.0, help="target speed in detection px/s")
    R = ap.parse_args().speed
    fps_list = [60.0, 120.0, 240.0]
    print(f"target {R:.0f} detection px/s = {R * SCREEN_SCALE:.0f} screen px/s at 1920 "
          f"(1 det px = {SCREEN_SCALE:.0f} screen px)")
    print("cells: steady-state error det px / equivalent ms of target motion")

    print("\n1) live config: min=max=0.1, NormalizeFps ON (factor 30/fps), truncation ON")
    for f in fps_list:
        e, ms = run(R, 0.1, 0.1, f)
        print(f"  fps {f:3.0f}: {e:7.2f} det px = {e * SCREEN_SCALE:6.0f} screen px / {ms:5.0f} ms")

    print("\n2) same, NormalizeFps OFF (enabled=0): what raw fps would give")
    for g in [0.1, 0.2, 0.3, 0.5, 1.0]:
        cells = [f"fps {int(f)}: {run(R, g, g, f, normalize=False)[1]:5.0f} ms" for f in fps_list]
        print(f"  gain {g:<4} " + "  ".join(cells))

    print("\n3) NormalizeFps ON (live), varying max_speed with min_speed=0.1, fps 60")
    for mx in [0.1, 0.2, 0.3, 0.5, 1.0]:
        e, ms = run(R, 0.1, mx, 60.0)
        print(f"  min 0.1 max {mx:<4}: {e:6.2f} det px = {e * SCREEN_SCALE:5.0f} screen px / {ms:5.0f} ms")

    print("\n4) truncation dead zone (static target, fps 60 vs 240, live min=max=0.1)")
    for f in fps_list:
        n, res = settle(0.1, 0.1, f)
        # largest error whose per-tick count truncates to 0
        dead = 1.0 / (COUNTS_PER_PX_X * 0.1 * (BASE_FPS / f if f > BASE_FPS else 1.0))
        print(f"  fps {f:3.0f}: truncates counts below {dead:4.2f} det px "
              f"({dead * SCREEN_SCALE:4.1f} screen px); settle<2px: "
              f"{'never' if n < 0 else f'{n} ticks ({n / f:.2f} s)'}; residual {res:.2f} det px")

    print("\n5) settle from 100 px error to <2 px, fps 60, live min=max=gain")
    for g in [0.1, 0.2, 0.3, 0.5, 1.0]:
        n, res = settle(g, g, 60.0)
        print(f"  gain {g:<4}: {n} ticks ({n / 60:.2f} s), residual {res:.2f} det px")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
