"""
Copyright (C) 2026 IAMAI CONSULTING CORP
MIT License.

Demonstrates flying the JSBSim Rascal 110 fixed-wing model with PX4 SITL.

The script loads the scene, shows the chase camera, and flies one PX4 mission:
a runway takeoff, one waypoint, and a straight-in landing back near the start.

Project AirSim's takeoff and land APIs are written for multirotors (they climb
or descend in place), so the plane is flown through a PX4 mission sent over
MAVLink with pymavlink (pip install pymavlink).

Start PX4 SITL (v1.12.3) with the Rascal airframe before running the script:

    PX4_SIM_MODEL=rascal-electric ./build/px4_sitl_default/bin/px4 \\
        ./build/px4_sitl_default/etc -s etc/init.d-posix/rcS -t ./test_data
"""

import argparse
import math
import time
from pathlib import Path

from pymavlink import mavutil

from projectairsim import Drone, ProjectAirSimClient, World
from projectairsim.image_utils import ImageDisplay
from projectairsim.utils import projectairsim_log

EARTH_RADIUS_M = 6_378_137.0
NAN = float("nan")
M = mavutil.mavlink

# Mission in the runway frame, in meters from the PX4 home: "along" the
# takeoff heading and "cross" to its right. The plane flies out to the
# waypoint, turns back, and lands toward home.
MISSION = {
    "takeoff": (300.0, 30.0),  # along, altitude
    "waypoint": (1200.0, 300.0, 50.0),  # along, cross, altitude
    "approach": (900.0, 0.0, 35.0),  # along, cross, altitude
    "land": (150.0, 0.0),  # along, cross
}


class Px4Link:
    """MAVLink connection to one PX4 instance, acting as a ground station."""

    def __init__(self, connection: str, sysid: int = 1):
        self.conn = mavutil.mavlink_connection(
            connection,
            source_system=255,
            source_component=M.MAV_COMP_ID_MISSIONPLANNER,
        )
        self.sysid = sysid
        self.comp = 1
        self.last_heartbeat = 0.0

    def recv(self, types, timeout=1.0):
        """Next message of the given types from this PX4, or None."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            now = time.monotonic()
            if now - self.last_heartbeat >= 0.5:
                self.conn.mav.heartbeat_send(
                    M.MAV_TYPE_GCS, M.MAV_AUTOPILOT_INVALID, 0, 0, 0
                )
                self.last_heartbeat = now
            msg = self.conn.recv_match(type=types, blocking=True, timeout=0.2)
            # Skip other systems, such as Project AirSim's own GCS heartbeat.
            if msg is not None and msg.get_srcSystem() == self.sysid:
                return msg
        return None

    def command(self, cmd, *params, timeout=3.0):
        """Send a COMMAND_LONG and return its MAV_RESULT, or None."""
        params = list(params) + [0.0] * (7 - len(params))
        self.conn.mav.command_long_send(self.sysid, self.comp, cmd, 0, *params)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            ack = self.recv("COMMAND_ACK", 0.5)
            if ack is not None and ack.command == cmd:
                return ack.result
        return None

    def close(self):
        self.conn.close()


def wait_for_px4(link: Px4Link, timeout: float):
    """Wait for PX4's heartbeat and home position; return the home position."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        msg = link.recv("HEARTBEAT", 1.0)
        if msg is not None and msg.autopilot == M.MAV_AUTOPILOT_PX4:
            link.comp = msg.get_srcComponent()
            break
    else:
        raise TimeoutError(f"no heartbeat from PX4 system {link.sysid}")
    while time.monotonic() < deadline:
        link.conn.mav.command_long_send(
            link.sysid, link.comp, M.MAV_CMD_GET_HOME_POSITION, 0, 0, 0, 0, 0, 0, 0, 0
        )
        home = link.recv("HOME_POSITION", 2.0)
        if home is not None:
            return home
    raise TimeoutError("PX4 did not report a home position")


def mission_items(home, heading_deg: float, mission=MISSION):
    """The mission as (command, lat, lon, alt, params) tuples."""
    home_lat, home_lon = home.latitude * 1e-7, home.longitude * 1e-7
    heading = math.radians(heading_deg)

    def point(along, cross):
        north = along * math.cos(heading) - cross * math.sin(heading)
        east = along * math.sin(heading) + cross * math.cos(heading)
        lat = home_lat + math.degrees(north / EARTH_RADIUS_M)
        lon = home_lon + math.degrees(
            east / (EARTH_RADIUS_M * math.cos(math.radians(home_lat)))
        )
        return lat, lon

    t_along, t_alt = mission["takeoff"]
    w_along, w_cross, w_alt = mission["waypoint"]
    a_along, a_cross, a_alt = mission["approach"]
    l_along, l_cross = mission["land"]
    return [
        (M.MAV_CMD_NAV_TAKEOFF, *point(t_along, 0.0), t_alt, (0, 0, 0, NAN)),
        (M.MAV_CMD_NAV_WAYPOINT, *point(w_along, w_cross), w_alt, (0, 0, 0, NAN)),
        # PX4 rejects a fixed-wing landing without DO_LAND_START before it.
        (M.MAV_CMD_DO_LAND_START, 0.0, 0.0, 0.0, (0, 0, 0, 0)),
        (M.MAV_CMD_NAV_WAYPOINT, *point(a_along, a_cross), a_alt, (0, 0, 0, NAN)),
        (M.MAV_CMD_NAV_LAND, *point(l_along, l_cross), 0.0, (0, 0, 0, NAN)),
    ]


def upload_mission(link: Px4Link, items) -> None:
    link.conn.mav.mission_clear_all_send(
        link.sysid, link.comp, M.MAV_MISSION_TYPE_MISSION
    )
    link.recv("MISSION_ACK", 3.0)
    link.conn.mav.mission_count_send(
        link.sysid, link.comp, len(items), M.MAV_MISSION_TYPE_MISSION
    )
    deadline = time.monotonic() + 30.0
    while time.monotonic() < deadline:
        msg = link.recv(["MISSION_REQUEST_INT", "MISSION_REQUEST", "MISSION_ACK"], 2.0)
        if msg is None:
            continue
        if msg.get_type() == "MISSION_ACK":
            if msg.type != M.MAV_MISSION_ACCEPTED:
                raise RuntimeError(f"PX4 rejected the mission: {msg.type}")
            return
        cmd, lat, lon, alt, params = items[msg.seq]
        # PX4 accepts DO_LAND_START only as a MAV_FRAME_MISSION item.
        frame = (
            M.MAV_FRAME_MISSION
            if cmd == M.MAV_CMD_DO_LAND_START
            else M.MAV_FRAME_GLOBAL_RELATIVE_ALT_INT
        )
        link.conn.mav.mission_item_int_send(
            link.sysid, link.comp, msg.seq, frame, cmd, 0, 1, *params,
            int(lat * 1e7), int(lon * 1e7), alt, M.MAV_MISSION_TYPE_MISSION,
        )
    raise TimeoutError("mission upload timed out")


def fly_mission(link: Px4Link, timeout: float = 900.0, mission=MISSION, log=print) -> None:
    """Upload the mission, arm in mission mode, and return once PX4 disarms."""
    deadline = time.monotonic() + timeout
    home = wait_for_px4(link, timeout)
    attitude = link.recv("ATTITUDE", 10.0)
    if attitude is None:
        raise TimeoutError("PX4 did not publish ATTITUDE")
    heading_deg = math.degrees(attitude.yaw)
    log(f"PX4 home set; runway heading {heading_deg:.1f} deg")

    upload_mission(link, mission_items(home, heading_deg, mission))
    log("Mission uploaded")

    # AUTO.MISSION is PX4 custom main mode 4, sub mode 4.
    while link.command(M.MAV_CMD_DO_SET_MODE, M.MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, 4, 4) \
            != M.MAV_RESULT_ACCEPTED:
        if time.monotonic() > deadline:
            raise TimeoutError("PX4 did not switch to mission mode")
        time.sleep(1.0)
    # Arming can be refused until PX4's preflight checks pass.
    while link.command(M.MAV_CMD_COMPONENT_ARM_DISARM, 1.0) != M.MAV_RESULT_ACCEPTED:
        if time.monotonic() > deadline:
            raise TimeoutError("PX4 did not accept arming")
        time.sleep(1.0)
    log("Armed: taking off")

    names = ["takeoff", "waypoint", "land start", "approach", "landing"]
    reached, landed = set(), False
    disarm_attempts, last_disarm = 0, 0.0
    while time.monotonic() < deadline:
        msg = link.recv(["MISSION_ITEM_REACHED", "STATUSTEXT", "HEARTBEAT"], 1.0)
        if msg is not None:
            kind = msg.get_type()
            if kind == "MISSION_ITEM_REACHED" and msg.seq not in reached:
                reached.add(msg.seq)  # PX4 repeats this message
                log(f"Reached {names[msg.seq] if msg.seq < len(names) else msg.seq}")
            elif kind == "STATUSTEXT":
                text = msg.text.lower()
                # PX4 v1.12.3 reports "Mission finished, landed." after the roll.
                if "mission finished" in text and "landed" in text:
                    landed = True
            elif kind == "HEARTBEAT" and landed and not (
                msg.base_mode & M.MAV_MODE_FLAG_SAFETY_ARMED
            ):
                log("Landed and disarmed")
                return
        now = time.monotonic()
        if landed and now - last_disarm >= 1.0:
            # The fixed-wing land detector can keep toggling after the roll,
            # so PX4 may never auto-disarm: disarm, and force it after 3 tries.
            force = 21196.0 if disarm_attempts >= 3 else 0.0
            link.conn.mav.command_long_send(
                link.sysid, link.comp, M.MAV_CMD_COMPONENT_ARM_DISARM, 0,
                0.0, force, 0, 0, 0, 0, 0,
            )
            disarm_attempts += 1
            last_disarm = now
    raise TimeoutError("the mission did not finish in time")


def main(args) -> None:
    client = ProjectAirSimClient()
    image_display = ImageDisplay()
    link = None
    try:
        client.connect()
        sim_config_path = str(Path(__file__).resolve().parent / "sim_config")
        world = World(
            client,
            "scene_rascal110_px4_sitl.jsonc",
            delay_after_load_sec=2,
            sim_config_path=f"{sim_config_path}/",
        )
        drone = Drone(client, world, "rascal110_px4")

        chase_cam_window = "ChaseCam"
        image_display.add_chase_cam(chase_cam_window)
        client.subscribe(
            drone.sensors["Chase"]["scene_camera"],
            lambda _, chase: image_display.receive(chase, chase_cam_window),
        )
        image_display.start()

        link = Px4Link(args.mavlink, args.sysid)
        fly_mission(link, args.timeout, log=projectairsim_log().info)
    except Exception as err:
        projectairsim_log().error(f"Exception occurred: {err}", exc_info=True)
    finally:
        if link is not None:
            link.close()
        client.disconnect()
        image_display.stop()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[1])
    parser.add_argument(
        "--mavlink",
        default="udpout:127.0.0.1:18570",
        help="PX4's ground-station MAVLink link (default: PX4 instance 0 on "
        "this machine; for PX4 in WSL2, use udpout:<WSL IP>:18570)",
    )
    parser.add_argument("--sysid", type=int, default=1, help="PX4 system ID")
    parser.add_argument(
        "--timeout", type=float, default=900.0, help="wall seconds for the flight"
    )
    main(parser.parse_args())
