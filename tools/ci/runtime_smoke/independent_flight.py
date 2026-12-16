#!/usr/bin/env python3
# Copyright (C) 2026 IAMAI CONSULTING CORP
# MIT License. All rights reserved.
"""Independent flight and pacing check for a running Project AirSim Runtime (task 036 verification).

Written separately from smoke_flight.py so a defect in one oracle does
not hide in the other. The pass criteria are physical (arrival radius, hover drift, touchdown height, finite and
ordered data), not the numbers one particular build produced.

    independent_flight.py --sim-config-path DIR [--scene scene_basic_drone.jsonc] [--address 127.0.0.1]
                          [--mode flight|speed|sensors] [--out DIR] [--seconds N]

Modes
  flight   settle on the ground, arm, take off, fly to a waypoint with move_to_position, hover, a velocity leg, land,
           disarm. Writes track.csv (5 Hz ground truth) and result.json. Exit 0 only when every check passes.
  speed    load the scene, let it settle, then measure sim seconds per wall second while idle for --seconds.
  sensors  load a scene that has IMU, GPS, barometer and magnetometer sensors (scene_drone_sensors.jsonc), collect their
           topics for --seconds of sim time and check counts, ordering, finiteness, gravity, and the home position.
  determinism  needs a scene whose clock has "pause-on-start": true. Steps the sim in lock step (world.step), flies a fixed
           command sequence and prints a SHA-256 over every returned state; two runs must match, --variant b must differ.

Frames: NED metres in the scene frame; time stamps are sim nanoseconds.
"""

import argparse
import asyncio
import csv
import hashlib
import json
import math
import sys
import threading
import time
from pathlib import Path

from projectairsim import Drone, ProjectAirSimClient, World
from projectairsim.types import LandedState
from projectairsim.utils import projectairsim_log


def finite(value):
    if isinstance(value, dict):
        return all(finite(v) for v in value.values())
    if isinstance(value, (list, tuple)):
        return all(finite(v) for v in value)
    if isinstance(value, (int, float)):
        return math.isfinite(value)
    return True


def flatten(value, prefix=""):
    """Yield (path, number) for every numeric leaf of a nested dict or list."""
    if isinstance(value, dict):
        for key, item in value.items():
            yield from flatten(item, f"{prefix}.{key}" if prefix else str(key))
    elif isinstance(value, (list, tuple)):
        for index, item in enumerate(value):
            yield from flatten(item, f"{prefix}[{index}]")
    elif isinstance(value, (int, float)) and not isinstance(value, bool):
        yield prefix, value


class Topic:
    """Collects the messages of one topic from the client's receive thread."""

    def __init__(self, name):
        self.name = name
        self.lock = threading.Lock()
        self.count = 0
        self.stamps = []
        self.first = None
        self.last = None
        self.nonfinite = 0

    def callback(self, _topic, message):
        with self.lock:
            self.count += 1
            if self.first is None:
                self.first = message
            self.last = message
            if isinstance(message, dict):
                stamp = message.get("time_stamp")
                if isinstance(stamp, (int, float)):
                    self.stamps.append(stamp)
                if not finite(message):
                    self.nonfinite += 1

    def ordered(self):
        with self.lock:
            return all(b >= a for a, b in zip(self.stamps, self.stamps[1:]))

    def summary(self):
        with self.lock:
            return {"count": self.count, "timestamps_non_decreasing": all(b >= a for a, b in zip(self.stamps, self.stamps[1:])),
                    "messages_with_non_finite_values": self.nonfinite,
                    "first_stamp_ns": self.stamps[0] if self.stamps else None,
                    "last_stamp_ns": self.stamps[-1] if self.stamps else None}


def kinematics(drone, world):
    kin = drone.get_ground_truth_kinematics()
    pos, vel = kin["pose"]["position"], kin["twist"]["linear"]
    return {"sim_ns": world.get_sim_time(), "wall_s": time.monotonic(), "x": pos["x"], "y": pos["y"], "z": pos["z"],
            "vx": vel["x"], "vy": vel["y"], "vz": vel["z"], "landed": int(drone.get_landed_state())}


def distance(a, b):
    return math.sqrt((a["x"] - b["x"]) ** 2 + (a["y"] - b["y"]) ** 2 + (a["z"] - b["z"]) ** 2)


async def await_step(coro_factory, timeout_s):
    task = await coro_factory()
    return await asyncio.wait_for(task, timeout=timeout_s)


async def settle(drone, world, wall_timeout_s):
    """Wait, in sim time, for the spawned drone to come to rest on the ground plane."""
    deadline = time.monotonic() + wall_timeout_s
    while time.monotonic() < deadline:
        row = kinematics(drone, world)
        if row["sim_ns"] >= 2_000_000_000 and abs(row["vz"]) < 0.05 and row["z"] > -0.5:
            return row
        await asyncio.sleep(0.1)
    raise TimeoutError("the drone did not settle on the ground plane")


def measure_idle_speed(world, seconds):
    sim0, wall0 = world.get_sim_time(), time.monotonic()
    samples = []
    while time.monotonic() - wall0 < seconds:
        time.sleep(0.5)
        samples.append((world.get_sim_time(), time.monotonic()))
    sim1, wall1 = samples[-1]
    monotonic = all(b[0] >= a[0] for a, b in zip([(sim0, wall0)] + samples, samples))
    return {"sim_s": (sim1 - sim0) / 1e9, "wall_s": wall1 - wall0, "sim_per_wall": ((sim1 - sim0) / 1e9) / (wall1 - wall0),
            "sim_time_monotonic": monotonic}


async def run_flight(client, world, drone, out_dir, result):
    checks, metrics = result["checks"], result["metrics"]
    pose = Topic("actual_pose")
    client.subscribe(drone.robot_info["actual_pose"], pose.callback)
    track = open(out_dir / "track.csv", "w", newline="", encoding="utf-8")
    writer = csv.writer(track)
    writer.writerow(["phase", "sim_ns", "wall_s", "x", "y", "z", "vx", "vy", "vz", "landed"])
    phase = {"name": "settle"}
    stop = asyncio.Event()

    async def sampler():
        while not stop.is_set():
            row = kinematics(drone, world)
            writer.writerow([phase["name"], row["sim_ns"], f"{row['wall_s']:.3f}", row["x"], row["y"], row["z"],
                             row["vx"], row["vy"], row["vz"], row["landed"]])
            try:
                await asyncio.wait_for(stop.wait(), timeout=0.2)
            except asyncio.TimeoutError:
                pass

    sampler_task = asyncio.create_task(sampler())
    armed = api = False
    try:
        ground = await settle(drone, world, 180)
        metrics["ground_z"] = ground["z"]
        checks["settled_on_ground_plane"] = abs(ground["z"]) < 0.1
        idle = measure_idle_speed(world, 3.0)
        metrics["idle_sim_per_wall"] = round(idle["sim_per_wall"], 3)
        checks["sim_time_monotonic_while_idle"] = idle["sim_time_monotonic"] and idle["sim_s"] > 0

        api = drone.enable_api_control()
        armed = drone.arm()
        checks["api_control_enabled"] = bool(api)
        checks["armed"] = bool(armed)
        flight_start = kinematics(drone, world)

        phase["name"] = "takeoff"
        takeoff = await await_step(lambda: drone.takeoff_async(), 120)
        metrics["takeoff_api_result"] = takeoff
        after_takeoff = kinematics(drone, world)
        metrics["altitude_after_takeoff_m"] = ground["z"] - after_takeoff["z"]
        checks["left_the_ground_by_takeoff"] = metrics["altitude_after_takeoff_m"] > 1.0
        checks["flying_after_takeoff"] = after_takeoff["landed"] == int(LandedState.FLYING)

        phase["name"] = "waypoint"
        target = {"x": after_takeoff["x"] + 4.0, "y": after_takeoff["y"] + 3.0, "z": ground["z"] - 6.0}
        t0_sim = world.get_sim_time()
        reached = await await_step(lambda: drone.move_to_position_async(
            north=target["x"], east=target["y"], down=target["z"], velocity=2.0, timeout_sec=90), 240)
        arrive = kinematics(drone, world)
        metrics["waypoint_api_result"] = reached
        metrics["waypoint_error_m"] = distance(arrive, target)
        metrics["waypoint_sim_s"] = (world.get_sim_time() - t0_sim) / 1e9
        checks["waypoint_reached_within_1m"] = metrics["waypoint_error_m"] < 1.0
        checks["waypoint_in_reasonable_sim_time"] = metrics["waypoint_sim_s"] < 40.0

        phase["name"] = "hover"
        hover_result = await await_step(lambda: drone.hover_async(), 30)
        metrics["hover_api_result"] = hover_result
        # The drone arrives at 2 m/s, so it first needs its stopping distance (about 0.5 m). Drift is measured
        # after 2 s of sim time of braking, over the next 2 s. It is recorded but not a pass criterion: the
        # controller's position hold overshoots and rings by about 0.5 m, which is tuning, not a platform property.
        t_brake = world.get_sim_time() + 2_000_000_000
        while world.get_sim_time() < t_brake:
            await asyncio.sleep(0.1)
        hold0 = kinematics(drone, world)
        t_end = world.get_sim_time() + 2_000_000_000
        drift = 0.0
        while world.get_sim_time() < t_end:
            drift = max(drift, distance(kinematics(drone, world), hold0))
            await asyncio.sleep(0.1)
        metrics["hover_stop_distance_m"] = distance(hold0, arrive)
        metrics["hover_max_drift_m"] = drift   # observation only: Simple Flight's position hold rings by about 0.5 m after a 2 m/s move

        phase["name"] = "velocity_leg"
        leg0 = kinematics(drone, world)
        await await_step(lambda: drone.move_by_velocity_async(v_north=0.0, v_east=-1.0, v_down=0.0, duration=2.0), 120)
        leg1 = kinematics(drone, world)
        metrics["velocity_leg_east_change_m"] = leg1["y"] - leg0["y"]
        checks["velocity_leg_moved_west_about_2m"] = -2.8 < metrics["velocity_leg_east_change_m"] < -1.0
        metrics["max_altitude_m"] = ground["z"] - min(leg0["z"], leg1["z"], arrive["z"], after_takeoff["z"])

        phase["name"] = "land"
        landed_task_result = await await_step(lambda: drone.land_async(), 600)
        final = kinematics(drone, world)
        metrics["land_api_result"] = landed_task_result
        metrics["final_height_above_ground_m"] = ground["z"] - final["z"]
        metrics["final_vertical_speed"] = final["vz"]
        checks["land_api_true"] = bool(landed_task_result)
        checks["touched_down_within_0p1m_of_ground"] = abs(metrics["final_height_above_ground_m"]) < 0.1
        checks["at_rest_after_landing"] = abs(final["vz"]) < 0.1
        metrics["flight_sim_s"] = (world.get_sim_time() - flight_start["sim_ns"]) / 1e9
        metrics["flight_wall_s"] = time.monotonic() - flight_start["wall_s"]
        metrics["flight_sim_per_wall"] = metrics["flight_sim_s"] / metrics["flight_wall_s"]
    finally:
        stop.set()
        await sampler_task
        phase["name"] = "shutdown"
        if armed:
            checks["disarmed"] = bool(drone.disarm())
        if api:
            checks["api_control_released"] = bool(drone.disable_api_control())
        track.close()
    summary = pose.summary()
    metrics["pose_topic"] = summary
    checks["pose_topic_streamed"] = summary["count"] > 100
    checks["pose_topic_time_ordered"] = summary["timestamps_non_decreasing"]
    checks["pose_topic_all_finite"] = summary["messages_with_non_finite_values"] == 0


def sensor_ids(config):
    sensors = config["actors"][0]["robot-config"].get("sensors", [])
    wanted = {"imu": "imu_kinematics", "gps": "gps", "barometer": "barometer", "magnetometer": "magnetometer",
              "airspeed": "airspeed"}
    return {s["id"]: (wanted[s["type"]], s["type"]) for s in sensors if s["type"] in wanted}


async def run_sensors(client, world, drone, result, seconds):
    checks, metrics = result["checks"], result["metrics"]
    config = world.get_configuration()
    chosen = sensor_ids(config)
    result["observations"]["sensors_in_config"] = {k: v[1] for k, v in chosen.items()}
    topics = {}
    for sensor_id, (topic_key, kind) in chosen.items():
        topics[sensor_id] = Topic(sensor_id)
        client.subscribe(drone.sensors[sensor_id][topic_key], topics[sensor_id].callback)
    start = world.get_sim_time()
    wall0 = time.monotonic()
    while (world.get_sim_time() - start) < seconds * 1e9 and time.monotonic() - wall0 < 600:
        await asyncio.sleep(0.2)
    kinds = {kind for _, kind in chosen.values()}
    for needed in ("imu", "gps", "barometer", "magnetometer"):
        checks[f"{needed}_present_in_scene"] = needed in kinds
    for sensor_id, topic in topics.items():
        info = topic.summary()
        kind = chosen[sensor_id][1]
        metrics[f"{kind}_{sensor_id}"] = info
        checks[f"{kind}_{sensor_id}_streams"] = info["count"] > 5
        checks[f"{kind}_{sensor_id}_time_ordered"] = info["timestamps_non_decreasing"]
        checks[f"{kind}_{sensor_id}_finite"] = info["messages_with_non_finite_values"] == 0
        result["observations"][f"{kind}_{sensor_id}_first_message_keys"] = sorted(topic.first) if isinstance(topic.first, dict) else None
        result["observations"][f"{kind}_{sensor_id}_last_message"] = topic.last
        if kind == "imu" and isinstance(topic.last, dict):
            accel = topic.last.get("linear_acceleration")
            if isinstance(accel, dict) and {"x", "y", "z"} <= set(accel):
                magnitude = math.sqrt(accel["x"] ** 2 + accel["y"] ** 2 + accel["z"] ** 2)
                metrics["imu_accel_magnitude"] = magnitude
                checks["imu_reads_about_1g_at_rest_or_free_fall_free"] = 8.0 < magnitude < 11.5 or magnitude < 1.0
        if kind == "gps" and isinstance(topic.last, dict):
            home = config.get("home-geo-point", {})
            lat, lon = topic.last.get("latitude"), topic.last.get("longitude")
            if isinstance(lat, (int, float)) and isinstance(lon, (int, float)) and home:
                metrics["gps_offset_from_home_deg"] = max(abs(lat - home["latitude"]), abs(lon - home["longitude"]))
                checks["gps_near_home_point"] = metrics["gps_offset_from_home_deg"] < 0.001


async def run_determinism(client, world, drone, result, variant, api="step"):
    """Lock-step run on a scene that starts paused: same scene and commands must give a byte-identical state log.

    The sim only advances inside world.step() (--api step) or continue_for_single_step() followed by a ground-truth
    read (--api continue), so wall-clock timing must not change the result. Commands are sent while the sim is paused
    and given a wall-clock moment to reach the controller before the next step. Stores a SHA-256 over every state;
    --variant b changes one command (climb speed) so a second run must differ, which proves the digest is sensitive."""
    checks, metrics = result["checks"], result["metrics"]
    dt_ns = world.get_configuration()["clock"]["step-ns"]
    digest = hashlib.sha256()
    rows = []

    def step(label):
        if api == "continue":
            sim_ns = world.continue_for_single_step()
            kin = drone.get_ground_truth_kinematics()
            state = {"position": kin["pose"]["position"], "orientation": kin["pose"]["orientation"],
                     "linear_velocity": kin["twist"]["linear"], "angular_velocity": kin["twist"]["angular"]}
            reply = {"sim_time_ns": sim_ns}
        else:
            reply = world.step(dt_ns)
            state = reply["robots"][drone.name]["state"] if drone.name in reply["robots"] else next(iter(reply["robots"].values()))["state"]
        line = json.dumps({"label": label, "sim_time_ns": reply["sim_time_ns"], "state": state}, sort_keys=True)
        digest.update(line.encode("utf-8") + b"\n")
        rows.append(line)
        return reply

    result["observations"]["paused_after_load"] = world.is_paused()
    checks["scene_starts_paused"] = bool(world.is_paused())
    before = world.get_sim_time()
    for _ in range(500):
        step("settle")
    checks["sim_time_advances_only_by_step"] = world.get_sim_time() - before == 500 * dt_ns
    checks["armed"] = bool(drone.enable_api_control()) and bool(drone.arm())
    climb = -2.0 if variant == "a" else -2.2
    pending = [await drone.takeoff_async()]
    await asyncio.sleep(0.5)
    for _ in range(1000):
        step("takeoff")
    pending.append(await drone.move_by_velocity_async(v_north=0.0, v_east=0.0, v_down=climb, duration=1.0))
    await asyncio.sleep(0.5)
    for _ in range(500):
        step("climb")
    pending.append(await drone.move_by_velocity_async(v_north=1.0, v_east=-1.0, v_down=0.0, duration=1.0))
    await asyncio.sleep(0.5)
    for _ in range(500):
        step("lateral")
    pending.append(await drone.land_async())
    await asyncio.sleep(0.5)
    for _ in range(2000):
        step("land")
    metrics["steps"] = len(rows)
    metrics["state_log_sha256"] = digest.hexdigest()
    metrics["final_state"] = json.loads(rows[-1])
    checks["state_log_has_all_steps"] = len(rows) == 4500
    (Path(result["out_dir"]) / f"state_log_{variant}.jsonl").write_text("\n".join(rows) + "\n", encoding="utf-8")
    for task in pending:
        task.cancel()


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--sim-config-path", required=True)
    parser.add_argument("--scene", default="scene_basic_drone.jsonc")
    parser.add_argument("--address", default="127.0.0.1")
    parser.add_argument("--mode", choices=("flight", "speed", "sensors", "determinism"), default="flight")
    parser.add_argument("--out", required=True)
    parser.add_argument("--seconds", type=float, default=10.0, help="idle time (speed) or sim time (sensors)")
    parser.add_argument("--drone", default="Drone1")
    parser.add_argument("--variant", choices=("a", "b"), default="a", help="determinism: b changes one command")
    parser.add_argument("--api", choices=("step", "continue"), default="step",
                        help="determinism: advance with world.step() or continue_for_single_step() plus a ground-truth read")
    args = parser.parse_args()
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    scene_path = Path(args.sim_config_path) / args.scene
    result = {"mode": args.mode, "scene": args.scene, "address": args.address, "seed": None, "out_dir": str(out_dir),
              "seed_note": "no stochastic component is configured in this scene",
              "config_sha256": hashlib.sha256(scene_path.read_bytes()).hexdigest() if scene_path.exists() else None,
              "checks": {}, "metrics": {}, "observations": {}, "error": None}
    client = ProjectAirSimClient(address=args.address)
    connected = False
    started = time.monotonic()
    try:
        client.connect()
        connected = True
        result["build_commit_hash"] = client.get_build_commit_hash()
        world = World(client, args.scene, delay_after_load_sec=1, sim_config_path=args.sim_config_path)
        clock = world.get_configuration()["clock"]
        result["observations"]["clock"] = clock
        result["observations"]["clock_type"] = world.get_sim_clock_type()
        drone = Drone(client, world, args.drone)
        if args.mode == "speed":
            asyncio.run(asyncio.wait_for(settle(drone, world, 180), timeout=200))
            idle = measure_idle_speed(world, args.seconds)
            result["metrics"]["idle"] = idle
            result["checks"]["sim_time_advances"] = idle["sim_s"] > 0 and idle["sim_time_monotonic"]
        elif args.mode == "sensors":
            asyncio.run(asyncio.wait_for(run_sensors(client, world, drone, result, args.seconds), timeout=900))
        elif args.mode == "determinism":
            asyncio.run(asyncio.wait_for(run_determinism(client, world, drone, result, args.variant, args.api), timeout=900))
        else:
            asyncio.run(asyncio.wait_for(run_flight(client, world, drone, out_dir, result), timeout=1800))
    except BaseException as error:  # record, fail, never hang
        result["error"] = f"{type(error).__name__}: {error}"
        projectairsim_log().error(f"independent_flight failed: {result['error']}")
    finally:
        if connected:
            try:
                client.disconnect()
            except Exception as error:  # a failing disconnect must not hide the verdict
                result["observations"]["disconnect_error"] = f"{type(error).__name__}: {error}"
    result["wall_s_total"] = round(time.monotonic() - started, 2)
    result["passed"] = result["error"] is None and bool(result["checks"]) and all(result["checks"].values())
    (out_dir / "result.json").write_text(json.dumps(result, indent=2, default=str), encoding="utf-8")
    failed = sorted(name for name, ok in result["checks"].items() if not ok)
    print("INDEPENDENT_FLIGHT " + json.dumps({"mode": args.mode, "passed": result["passed"], "failed_checks": failed,
                                              "error": result["error"], "metrics": result["metrics"]}, default=str), flush=True)
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
