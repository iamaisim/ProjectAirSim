// Copyright (C) 2025 IAMAI CONSULTING CORP

// MIT License. All rights reserved.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "core_sim/earth_utils.hpp"

namespace microsoft {
namespace projectairsim {

namespace {
namespace px4_tables {
#include "px4_geo_magnetic_tables.hpp"
}  // namespace px4_tables

using px4_tables::LAT_DIM;
using px4_tables::LON_DIM;
using px4_tables::SAMPLING_MAX_LAT;
using px4_tables::SAMPLING_MAX_LON;
using px4_tables::SAMPLING_MIN_LAT;
using px4_tables::SAMPLING_MIN_LON;
using px4_tables::SAMPLING_RES;

// Same lookup and bilinear interpolation as PX4 v1.12.3
// (src/lib/ecl/geo_lookup/geo_mag_declination.cpp), so both sides return the
// same value for the same position.
unsigned GetTableIndex(float* val, float min, float max) {
  *val = std::clamp(*val, min, max - SAMPLING_RES);
  return static_cast<unsigned>((-(min) + *val) / SAMPLING_RES);
}

float GetTableData(float lat, float lon,
                   const int16_t table[LAT_DIM][LON_DIM]) {
  lat = std::clamp(lat, SAMPLING_MIN_LAT, SAMPLING_MAX_LAT);
  if (lon > SAMPLING_MAX_LON) lon -= 360;
  if (lon < SAMPLING_MIN_LON) lon += 360;

  float min_lat = std::floor(lat / SAMPLING_RES) * SAMPLING_RES;
  float min_lon = std::floor(lon / SAMPLING_RES) * SAMPLING_RES;
  const unsigned lat_index =
      GetTableIndex(&min_lat, SAMPLING_MIN_LAT, SAMPLING_MAX_LAT);
  const unsigned lon_index =
      GetTableIndex(&min_lon, SAMPLING_MIN_LON, SAMPLING_MAX_LON);

  const float data_sw = table[lat_index][lon_index];
  const float data_se = table[lat_index][lon_index + 1];
  const float data_ne = table[lat_index + 1][lon_index + 1];
  const float data_nw = table[lat_index + 1][lon_index];

  const float lat_scale =
      std::clamp((lat - min_lat) / SAMPLING_RES, 0.0f, 1.0f);
  const float lon_scale =
      std::clamp((lon - min_lon) / SAMPLING_RES, 0.0f, 1.0f);
  const float data_min = lon_scale * (data_se - data_sw) + data_sw;
  const float data_max = lon_scale * (data_ne - data_nw) + data_nw;
  return lat_scale * (data_max - data_min) + data_min;
}
}  // namespace

Vector3 EarthUtils::GetMagneticFieldFromTable(const GeoPoint& geo_point,
                                              double& declination,
                                              double& inclination) {
  const float lat = static_cast<float>(geo_point.latitude);
  const float lon = static_cast<float>(geo_point.longitude);
  // Tables: radians * 1e4 and milli-gauss * 10 (gauss * 1e4).
  declination = GetTableData(lat, lon, px4_tables::declination_table) * 1e-4;
  inclination = GetTableData(lat, lon, px4_tables::inclination_table) * 1e-4;
  const double strength_tesla =
      GetTableData(lat, lon, px4_tables::strength_table) * 1e-4 * 1e-4;

  const double horizontal = strength_tesla * std::cos(inclination);
  return Vector3(static_cast<float>(horizontal * std::cos(declination)),
                 static_cast<float>(horizontal * std::sin(declination)),
                 static_cast<float>(strength_tesla * std::sin(inclination)));
}

}  // namespace projectairsim
}  // namespace microsoft
