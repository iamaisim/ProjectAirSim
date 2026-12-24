"""
Copyright (C) 2026 IAMAI CONSULTING CORP
MIT License.

Spawns the Chaos SUV driven by PX4 v1.18 SITL and logs its motion.

Loads scene_unreal_vehicle_px4_sitl.jsonc and prints the SUV's position,
heading, and speed every second until Ctrl+C. Driving is left to PX4 and a
ground station.

1. Start the simulator (Blocks with the SUV assets) and run this script.
2. Start PX4 with the stock Ackermann rover airframe:

       PX4_SIMULATOR=mavlink PX4_SYS_AUTOSTART=10045 \\
           <PX4>/build/px4_sitl_default/bin/px4 <PX4>/build/px4_sitl_default/etc

3. Drive the SUV once PX4 is connected, for example from QGroundControl
   (Manual mode with the virtual joystick) or from your own pymavlink script
   that sends HEARTBEAT and MANUAL_CONTROL continuously, then switches PX4 to
   Manual mode and arms it. PX4 refuses to arm without that stick input.

The throttle sets the SUV's speed: release it and the SUV brakes to a stop, pull
it back and the SUV drives in reverse. In Hold mode PX4 also arms without stick
input and accepts go-to commands and missions.
"""

import asyncio
import math

from projectairsim import ProjectAirSimClient, Rover, World
from projectairsim.utils import projectairsim_log


def log_motion(rover: Rover, last: dict) -> dict:
    kin = rover.get_ground_truth_kinematics()
    p, q = kin["pose"]["position"], kin["pose"]["orientation"]
    v = kin["twist"]["linear"]
    yaw = math.degrees(
        math.atan2(2 * (q["w"] * q["z"] + q["x"] * q["y"]), 1 - 2 * (q["y"] ** 2 + q["z"] ** 2))
    )
    now = {"x": p["x"], "y": p["y"]}
    moved = math.hypot(now["x"] - last["x"], now["y"] - last["y"]) if last else 0.0
    projectairsim_log().info(
        f"position ({p['x']:.1f}, {p['y']:.1f}) m, heading {yaw:+.0f} deg, "
        f"speed {math.hypot(v['x'], v['y']):.1f} m/s, moved {moved:.1f} m"
    )
    return now


async def main():
    client = ProjectAirSimClient()
    try:
        client.connect()
        world = World(client, "scene_unreal_vehicle_px4_sitl.jsonc", delay_after_load_sec=2)
        rover = Rover(client, world, "UnrealVehicle")
        projectairsim_log().info(
            "SUV spawned. Start PX4 and drive it from a ground station; Ctrl+C to stop."
        )
        last = None
        while True:
            last = log_motion(rover, last)
            await asyncio.sleep(1.0)
    finally:
        client.disconnect()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
