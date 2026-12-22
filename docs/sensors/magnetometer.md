# Magnetometer sensor settings

The magnetometer reports the Earth's magnetic field in the sensor frame, in
gauss. The field comes from a reference model evaluated at the vehicle's
geodetic position, which is computed from the scene's `home-geo-point` and the
vehicle's position. Noise, bias and scale are then applied.

## Sample config

```json
{
  "id": "Magnetometer",
  "type": "magnetometer",
  "enabled": true,
  "parent-link": "Frame",
  "ref-source": "wmm-table",
  "noise-sigma": [0.005, 0.005, 0.005],
  "scale-factor": 1.0,
  "noise-bias": [0.0, 0.0, 0.0]
}
```

## Settings

| Parameter | Value | Description |
| --------- | ----- | ----------- |
| `ref-source` | `wmm-table` (default), `dipole`, `constant` | Reference model for the magnetic field. See below. |
| `noise-sigma` | [float, float, float] | Standard deviation of the noise on each axis, in gauss. |
| `scale-factor` | float | Scale applied to the field. |
| `noise-bias` | [float, float, float] | Range of the random constant bias on each axis, in gauss. |

### Reference models

- `wmm-table`: World Magnetic Model declination, inclination and strength,
  read from the same 10° table that PX4 v1.12.3 uses for its declination
  lookup, with the same bilinear interpolation. PX4 sets its declination from
  that table at the GPS position, so the simulated heading and PX4's heading
  agree. Altitude is ignored.
- `dipole`: centered dipole model. It ignores the non-dipole part of the
  Earth's field, so its declination can differ from the WMM by several
  degrees. For example, at 29.43° N, 95.16° W it gives +4.72° against +1.89°
  in the table, and PX4 then estimates a heading about 2.8° off.
  This was the only model before `ref-source` was added.
- `constant`: a fixed field, measured near Seattle, at any position.

---

Copyright (C) 2025 IAMAI CONSULTING CORP

MIT License. All rights reserved.
