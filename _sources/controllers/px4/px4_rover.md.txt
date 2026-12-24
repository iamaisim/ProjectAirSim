# PX4 Ackermann Rover

Project AirSim can drive its Fast Physics Ackermann rover with PX4 v1.18 SITL.
Start from `robot_rover_fastphysics.jsonc` and replace its controller with
the `px4-api` controller below. With the addresses set as described under
[Start PX4](#start-px4), this was validated with Project AirSim Runtime on
Windows and PX4 SITL in WSL 2.

```jsonc
"controller": {
  "id": "PX4_Controller",
  "type": "px4-api",
  "px4-settings": {
    "lock-step": true,
    "use-serial": false,
    "use-tcp": true,
    "tcp-port": 4560,
    "control-ip-address": "127.0.0.1",
    "control-port": 14540,
    "lock-step-actuator-period-ms": 10.0,
    "parameters": {
      "NAV_RCL_ACT": 0, "NAV_DLL_ACT": 0, "COM_OBL_RC_ACT": 1,
      "RA_WHEEL_BASE": 2.45, "RA_MAX_STR_ANG": 0.7854,
      "RO_MAX_THR_SPEED": 22.8, "RO_SPEED_LIM": 5.0,
      "RO_ACCEL_LIM": 10.0, "RO_DECEL_LIM": 10.0
    },
    "actuator-order": [
      { "id": "Wheel_FL_actuator", "channels": { "engine": 1, "steering": 0 } },
      { "id": "Wheel_FR_actuator", "channels": { "engine": 1, "steering": 0 } },
      { "id": "Wheel_RL_actuator", "channels": { "engine": 1 } },
      { "id": "Wheel_RR_actuator", "channels": { "engine": 1 } }
    ]
  }
}
```

PX4 also needs the IMU, GPS, barometer, and magnetometer sensors.

## Start PX4

Build PX4 v1.18.0 as described in [Building PX4](px4_build.md). The stock
airframe `10045_sihsim_rover_ackermann` runs with the external MAVLink
simulator when `PX4_SIMULATOR` is `mavlink`, so PX4 needs no changes:

```bash
cd <PX4>/build/px4_sitl_default && mkdir -p rootfs && cd rootfs
PX4_SIMULATOR=mavlink PX4_SYS_AUTOSTART=10045 \
  <PX4>/build/px4_sitl_default/bin/px4 -d <PX4>/build/px4_sitl_default/etc
```

Load the scene in the simulator before starting PX4, because PX4 connects to
Project AirSim.

For PX4 in WSL 2 with the simulator on Windows, start PX4 with
`PX4_SIM_HOST_ADDR=<windows-host>`. In the robot configuration, set
`local-host-ip` to that Windows address and `control-ip-address` to `remote`.
See [PX4 SITL with WSL 2](px4_sitl_wsl2.md) for the network setup.

## Actuator mapping

Airframe 10045 drives two PX4 outputs:

| PX4 output | Function | Range |
| --- | --- | --- |
| 0 | Steering | -1 (full left) to +1 (full right) |
| 1 | Throttle | -1 (full reverse) to +1 (full forward) |

The `actuator-order` maps these outputs to the `steering` and `engine`
channels of each wheel. See
[PX4 outputs for multi-channel actuators](../../config_robot.md#px4-outputs-for-multi-channel-actuators).
PX4 has no brake output. It stops the rover by commanding zero throttle.

The `parameters` section adapts the stock airframe to the Fast Physics rover:
`RA_WHEEL_BASE` (2.45 m), `RA_MAX_STR_ANG` (45 degrees, the wheel actuator
limit), `RO_MAX_THR_SPEED` (the speed at full throttle), `RO_SPEED_LIM`,
`RO_ACCEL_LIM`, and `RO_DECEL_LIM`. Retune them for other vehicles.

## Lockstep

PX4's `rover_ackermann` module runs at 100 Hz, which is slower than the
simulation step. PX4 answers only the sensor updates after which its outputs
change. Set `lock-step-actuator-period-ms` to `10` so that Project AirSim waits
for PX4 once per controller period instead of on every step. With the default
`0`, Project AirSim waits on every step. On the
3 ms step, the steps without a reply each wait for the
`timeout-lock-step-hil-actuator-control-ms` timeout (100 ms by default).

## Driving

PX4 starts in Hold mode. Switch to Manual mode, arm, and drive with
`MANUAL_CONTROL` from a ground station. The z axis is the throttle, where 500
is zero, 1000 is full forward, and 0 is full reverse. The y axis is the
steering, positive to the right. Manual mode passes both straight to PX4
outputs 0 and 1. Position, Offboard (velocity setpoints, forward only), Hold, and
Mission modes are also available.

## Unreal vehicle (Chaos SUV)

`robot_unreal_vehicle_px4_sitl.jsonc` and
`scene_unreal_vehicle_px4_sitl.jsonc` drive the Chaos SUV
(`SuvCarPawn`) in Unreal with the same PX4 airframe. Its two `unreal-vehicle`
actuators take PX4 outputs by their position in `actuator-order`:
`vehicle_steering` takes output 0 and `vehicle_throttle` takes output 1, and
both read that output as control signal 0. The addresses default to
localhost; set them for PX4 in WSL 2 as described in
[Start PX4](#start-px4). The scene uses the `engine-driven`
clock with `engine-substepping`, so Unreal's frame loop advances the
simulation.

PX4's rover controllers treat the throttle as a speed: they infer the current
speed from it, and with it the steering direction. The throttle of a Chaos
vehicle is a force, and braking with a negative one would make PX4 steer the
wrong way. `max-speed` on `vehicle_throttle` turns the throttle into a speed:
the SUV throttles or brakes to hold `throttle * max-speed`, and brakes to a stop
at zero. Keep it equal to PX4's `RO_MAX_THR_SPEED`.

Without `max-speed`, Project AirSim passes the signed throttle on to Chaos the
way a driver would:

- A throttle against the direction of travel brakes until the vehicle is below
  0.1 m/s. Below that, a negative throttle selects reverse gear.
- A zero throttle keeps the current gear. Below 0.5 m/s it also holds the
  vehicle with the brake; above that, Chaos coasts.

So to stop without `max-speed`, pull the throttle back until the vehicle is
slower than 0.5 m/s, then release it. SimpleDrive's negative throttle drives the vehicle in reverse
the same way.

`client/python/example_user_scripts/px4_unreal_vehicle.py` loads this scene
and logs the SUV's position, heading, and speed every second. Start PX4 once
the scene is loaded, and drive from QGroundControl's virtual joystick or with
pymavlink, as its comments describe.
