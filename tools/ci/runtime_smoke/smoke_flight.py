# Copyright (C) 2026 IAMAI CONSULTING CORP
# MIT License. All rights reserved.
"""Headless Simple Flight smoke flight against a running Project AirSim Runtime (client side).

Derived from the scratch script of task 032 (Runtime on Windows) so that the Windows and Linux smoke tests run the
same checks. It is the sequence of
client/python/example_user_scripts/projectairsim_runtime/projectairsim_runtime_demo.py without the Tk
DronePositionViewer: takeoff, climb at 1 m/s for 2 s, a diagonal move (v_north -1, v_east +1 m/s) for 3 s, plus an
explicit land, disarm and disable of API control. It records:
  pose_topic.jsonl  every actual_pose topic message (sim time, NED position)
  samples.jsonl     ground-truth kinematics + landed state polled at ~4 Hz
  summary.json      phase snapshots, checks, and the overall verdict
Frames: positions are NED metres in the scene frame; time_stamp is sim ns. Exit code 0 only when every check
passes. Run it with the Python of a venv that has projectairsim installed (see smoke_driver_linux.py).
"""

import argparse
import asyncio
import json
import math
import threading
import time
from pathlib import Path

from projectairsim import Drone, ProjectAirSimClient, World
from projectairsim.types import LandedState
from projectairsim.utils import projectairsim_log

STEP_TIMEOUT_S = {"takeoff": 300, "climb": 120, "diagonal": 120, "land": 900}
# Wall-clock timeouts are generous on purpose: with the scene's 3 ms
# real-time-update-rate, Windows sleep granularity (~15.6 ms) paces the sim
# at ~0.2x real time (task 032); the Linux speed is in task 036.
SETTLE_SIM_NS = 2_000_000_000


class Recorder:
    def __init__(self, out_dir: Path):
        self.out_dir = out_dir
        self.lock = threading.Lock()
        self.pose_file = open(out_dir / "pose_topic.jsonl", "w", encoding="utf-8")
        self.sample_file = open(out_dir / "samples.jsonl", "w", encoding="utf-8")
        self.pose_count = 0
        self.sample_count = 0
        # Min NED z (highest point) over commanded-flight phases only; the
        # spawn pose (z = -4 m, before the drop to the ground) must not count.
        self.flight_min_z = math.inf
        self.post_disarm_landed_flip_s = None
        self.phase = "init"
        self.snapshots = []

    def on_pose(self, _topic, msg):
        if not isinstance(msg, dict) or "position" not in msg:
            return
        pos = msg["position"]
        row = {"wall_s": round(time.monotonic(), 4), "phase": self.phase,
               "time_stamp": msg.get("time_stamp"),
               "x": pos["x"], "y": pos["y"], "z": pos["z"]}
        with self.lock:
            self.pose_count += 1
            if row["phase"] in ("takeoff", "climb", "diagonal"):
                self.flight_min_z = min(self.flight_min_z, pos["z"])
            self.pose_file.write(json.dumps(row) + "\n")

    def kinematics_row(self, drone, world, label):
        kin = drone.get_ground_truth_kinematics()
        pos = kin["pose"]["position"]
        vel = kin["twist"]["linear"]
        return {"label": label, "phase": self.phase,
                "wall_s": round(time.monotonic(), 4),
                "sim_time_ns": world.get_sim_time(),
                "kin_time_stamp": kin.get("time_stamp"),
                "landed_state": int(drone.get_landed_state()),
                "x": pos["x"], "y": pos["y"], "z": pos["z"],
                "vx": vel["x"], "vy": vel["y"], "vz": vel["z"]}

    def snap(self, drone, world, label):
        row = self.kinematics_row(drone, world, label)
        self.snapshots.append(row)
        projectairsim_log().info(
            "SNAP %-14s sim_t=%8.3f s  x=%7.3f y=%7.3f z=%7.3f  vz=%6.3f  landed=%d",
            label, row["sim_time_ns"] / 1e9, row["x"], row["y"], row["z"],
            row["vz"], row["landed_state"])
        return row

    def sample(self, drone, world):
        row = self.kinematics_row(drone, world, "sample")
        with self.lock:
            self.sample_count += 1
            self.sample_file.write(json.dumps(row) + "\n")

    def close(self):
        with self.lock:
            self.pose_file.close()
            self.sample_file.close()


async def sampler(rec, drone, world, stop: asyncio.Event, period_s=0.25):
    while not stop.is_set():
        rec.sample(drone, world)
        try:
            await asyncio.wait_for(stop.wait(), timeout=period_s)
        except asyncio.TimeoutError:
            pass


async def run_step(rec, name, make_task):
    rec.phase = name
    t0 = time.monotonic()
    task = await make_task()
    result = await asyncio.wait_for(task, timeout=STEP_TIMEOUT_S[name])
    return {"step": name, "result": result, "wall_s": round(time.monotonic() - t0, 3)}


async def wait_settled(rec, drone, world, wall_timeout_s=180.0):
    """Wait in SIM time for the spawned drone (z = -4 m) to drop and rest on
    the ground plane before arming; a wall-clock delay is not enough when the
    sim runs slower than real time."""
    rec.phase = "settle"
    deadline = time.monotonic() + wall_timeout_s
    while time.monotonic() < deadline:
        row = rec.kinematics_row(drone, world, "settle_poll")
        if (row["sim_time_ns"] >= SETTLE_SIM_NS and abs(row["vz"]) < 0.05
                and row["z"] > -0.5):
            return row
        await asyncio.sleep(0.2)
    raise TimeoutError("drone did not settle on the ground plane")


async def flight(rec, drone, world, steps):
    stop = asyncio.Event()
    sampler_task = asyncio.create_task(sampler(rec, drone, world, stop))
    armed = api = False
    try:
        rec.phase = "preflight"
        rec.snap(drone, world, "preflight")
        await wait_settled(rec, drone, world)
        rec.phase = "preflight"
        rec.snap(drone, world, "settled")
        api = drone.enable_api_control()
        armed = drone.arm()
        steps.append({"step": "enable_api_control", "result": api})
        steps.append({"step": "arm", "result": armed})
        rec.snap(drone, world, "armed")
        steps.append(await run_step(rec, "takeoff", lambda: drone.takeoff_async()))
        rec.snap(drone, world, "after_takeoff")
        steps.append(await run_step(rec, "climb", lambda: drone.move_by_velocity_async(
            v_north=0.0, v_east=0.0, v_down=-1.0, duration=2.0)))
        rec.snap(drone, world, "after_climb")
        steps.append(await run_step(rec, "diagonal", lambda: drone.move_by_velocity_async(
            v_north=-1.0, v_east=1.0, v_down=0.0, duration=3.0)))
        rec.snap(drone, world, "after_diagonal")
        steps.append(await run_step(rec, "land", lambda: drone.land_async()))
        rec.phase = "landed"
        rec.snap(drone, world, "after_land")
    finally:
        stop.set()
        await sampler_task
        rec.phase = "shutdown"
        if armed:
            steps.append({"step": "disarm", "result": drone.disarm()})
        if api:
            steps.append({"step": "disable_api_control", "result": drone.disable_api_control()})
        rec.snap(drone, world, "disarmed")
        # Observe whether the controller's landed flag flips back to LANDED
        # within 3 s of SIM time after disarm (Simple Flight DetectLanding).
        t_dis = world.get_sim_time()
        flip = None
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            now = world.get_sim_time()
            if int(drone.get_landed_state()) == int(LandedState.LANDED):
                flip = (now - t_dis) / 1e9
                break
            if now - t_dis >= 3_000_000_000:
                break
            await asyncio.sleep(0.2)
        rec.post_disarm_landed_flip_s = flip
        rec.snap(drone, world, "post_disarm_poll")


TAKEOFF_Z_DEFAULT_M = -2.0  # Simple Flight Params.hpp takeoff_z default (MC_TKO_Z)


def check(summary):
    snaps = {s["label"]: s for s in summary["snapshots"]}
    settled, tko, climb = snaps["settled"], snaps["after_takeoff"], snaps["after_climb"]
    diag, land = snaps["after_diagonal"], snaps["after_land"]
    step = {s["step"]: s["result"] for s in summary["steps"]}
    gates = {
        "arm_ok": bool(step.get("arm")),
        "takeoff_left_ground": tko["z"] < settled["z"] - 1.0,
        "flying_after_takeoff": tko["landed_state"] == int(LandedState.FLYING),
        "climb_raised_altitude": climb["z"] < tko["z"] - 0.5,
        "climbed_above_2m": (settled["z"] - summary["flight_min_z_topic"]) > 2.0,
        # v_north=-1, v_east=+1 for 3 s: NED x decreases, y increases (south-east).
        "diagonal_moved_south_east": (diag["x"] - climb["x"]) < -1.0 and (diag["y"] - climb["y"]) > 1.0,
        "land_api_true": bool(step.get("land")),
        "touchdown_on_ground_plane": abs(land["z"] - settled["z"]) < 0.05 and abs(land["vz"]) < 0.05,
        "disarm_ok": bool(step.get("disarm")),
        "pose_topic_streamed": summary["pose_topic_count"] > 100,
        "sim_time_advanced": land["sim_time_ns"] > settled["sim_time_ns"],
    }
    observations = {
        "takeoff_api_result": step.get("takeoff"),
        "takeoff_target_z": round(settled["z"] + TAKEOFF_Z_DEFAULT_M, 3),
        "takeoff_reached_z": round(tko["z"], 3),
        "landed_state_after_land": land["landed_state"],
        "landed_state_after_disarm": snaps["disarmed"]["landed_state"],
        "landed_flag_flip_s_after_disarm": summary.get("post_disarm_landed_flip_s"),
        "landed_state_after_poll": snaps["post_disarm_poll"]["landed_state"],
    }
    return gates, observations


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sim-config-path", required=True)
    parser.add_argument("--scene", default="scene_basic_drone.jsonc")
    parser.add_argument("--out", required=True)
    parser.add_argument("--regression-tests-dir", default=None,
                        help="client/python/projectairsim/tests; when set, load the scene through "
                             "regression_support.RegressionWorld (the --sim-host runtime path)")
    args = parser.parse_args()
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)

    rec = Recorder(out_dir)
    summary = {"scene": args.scene, "steps": [], "error": None,
               "load_path": "regression_support.RegressionWorld (runtime)"
               if args.regression_tests_dir else "World (scene file as-is)"}
    client = ProjectAirSimClient()
    connected = False
    t_start = time.monotonic()
    try:
        client.connect()
        connected = True
        summary["build_commit_hash"] = client.get_build_commit_hash()
        if args.regression_tests_dir:
            import sys
            sys.path.insert(0, args.regression_tests_dir)
            import regression_support
            regression_support.HOST = "runtime"
            world = regression_support.RegressionWorld(
                client, args.scene, 2, sim_config_path=args.sim_config_path)
        else:
            world = World(client, args.scene, delay_after_load_sec=2,
                          sim_config_path=args.sim_config_path)
        summary["clock_config"] = world.get_configuration()["clock"]
        summary["sensors_loaded"] = [s["id"] for s in world.get_configuration()["actors"][0]
                                     ["robot-config"].get("sensors", [])]
        summary["clock_type"] = world.get_sim_clock_type()
        drone = Drone(client, world, "Drone1")
        client.subscribe(drone.robot_info["actual_pose"], rec.on_pose)
        asyncio.run(flight(rec, drone, world, summary["steps"]))
    except Exception as err:  # record and fail; never hang
        summary["error"] = f"{type(err).__name__}: {err}"
        projectairsim_log().error(f"Smoke flight failed: {summary['error']}")
    finally:
        if connected:
            client.disconnect()
        rec.close()
    summary["wall_s_total"] = round(time.monotonic() - t_start, 3)
    summary["snapshots"] = rec.snapshots
    snaps = {s["label"]: s for s in rec.snapshots}
    if "settled" in snaps and "after_land" in snaps:
        a, b = snaps["settled"], snaps["after_land"]
        summary["flight_sim_s"] = round((b["sim_time_ns"] - a["sim_time_ns"]) / 1e9, 3)
        summary["flight_wall_s"] = round(b["wall_s"] - a["wall_s"], 3)
        summary["real_time_factor_flight"] = round(summary["flight_sim_s"] / summary["flight_wall_s"], 3)
    summary["pose_topic_count"] = rec.pose_count
    summary["sample_count"] = rec.sample_count
    summary["flight_min_z_topic"] = rec.flight_min_z if math.isfinite(rec.flight_min_z) else None
    summary["post_disarm_landed_flip_s"] = rec.post_disarm_landed_flip_s
    if summary["error"] is None:
        try:
            summary["checks"], summary["observations"] = check(summary)
        except Exception as err:
            summary["error"] = f"check failed: {type(err).__name__}: {err}"
    summary["passed"] = summary["error"] is None and all(summary.get("checks", {"none": False}).values())
    (out_dir / "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print("SMOKE_RESULT " + json.dumps({"passed": summary["passed"], "error": summary["error"],
                                        "checks": summary.get("checks"),
                                        "observations": summary.get("observations"),
                                        "rtf": summary.get("real_time_factor_flight")}), flush=True)
    return 0 if summary["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
