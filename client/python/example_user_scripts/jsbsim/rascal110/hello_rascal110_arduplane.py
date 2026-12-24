"""
Copyright (C) 2026 IAMAI CONSULTING CORP
MIT License.

Load the JSBSim Rascal 110 + ArduPlane SITL scene and hold the simulator connection.

Start ArduPlane SITL with the JSON simulator interface after the scene is loaded:

    build/sitl/bin/arduplane -w --model json:127.0.0.1 --speedup 1 \
        --home 29.4296741,-95.16384722,7.5,180 \
        --defaults Tools/autotest/models/plane.parm,<this directory>/rascal110_arduplane.parm \
        --serial0 udpclient:127.0.0.1:14550

Then connect a ground station on UDP port 14550, switch to TAKEOFF mode and arm.
See docs/controllers/ardupilot.md.
"""

import argparse
import asyncio
from pathlib import Path

from projectairsim import Drone, ProjectAirSimClient, World
from projectairsim.utils import projectairsim_log


DEFAULT_SCENE = (
    Path(__file__).resolve().parent
    / "sim_config"
    / "scene_rascal110_arduplane.jsonc"
)


async def main(scene: str) -> None:
    scene_path = Path(scene).resolve()
    client = ProjectAirSimClient()
    try:
        client.connect()
        world = World(
            client,
            scene_path.name,
            delay_after_load_sec=2,
            sim_config_path=str(scene_path.parent),
        )
        Drone(client, world, "rascal110_arduplane")
        projectairsim_log().info(
            "Loaded scene '%s'; holding connection for ArduPlane SITL.",
            scene_path.name,
        )
        while True:
            await asyncio.sleep(1)
    finally:
        client.disconnect()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(
        description="Load the JSBSim Rascal 110 + ArduPlane SITL scene."
    )
    parser.add_argument("--scene", default=str(DEFAULT_SCENE))
    args = parser.parse_args()
    try:
        asyncio.run(main(args.scene))
    except KeyboardInterrupt:
        pass
