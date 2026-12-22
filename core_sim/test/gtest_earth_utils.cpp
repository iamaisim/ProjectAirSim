// MIT License. All rights reserved.

#include <cmath>

#include "core_sim/earth_utils.hpp"
#include "gtest/gtest.h"

namespace projectairsim = microsoft::projectairsim;

using projectairsim::EarthUtils;
using projectairsim::GeoPoint;
using projectairsim::TransformUtils;

TEST(EarthUtils, MagneticFieldAtNorthernGeomagneticPole) {
  const auto field =
      EarthUtils::GetMagneticField(GeoPoint(80.31, -72.62, 0.0f));

  EXPECT_NEAR(field.x(), 0.0, 1e-10);
  EXPECT_NEAR(field.y(), 0.0, 1e-10);
  EXPECT_NEAR(field.z(), 2.0 * EarthUtils::MeanMagField, 1e-10);
}

TEST(EarthUtils, MagneticFieldAtSouthernGeomagneticPole) {
  const auto field =
      EarthUtils::GetMagneticField(GeoPoint(-80.31, 107.38, 0.0f));

  EXPECT_NEAR(field.x(), 0.0, 1e-10);
  EXPECT_NEAR(field.y(), 0.0, 1e-10);
  EXPECT_NEAR(field.z(), -2.0 * EarthUtils::MeanMagField, 1e-10);
}

TEST(EarthUtils, MagneticFieldAtGeomagneticEquator) {
  const auto field =
      EarthUtils::GetMagneticField(GeoPoint(-9.69, -72.62, 0.0f));

  EXPECT_NEAR(field.x(), EarthUtils::MeanMagField, 1e-10);
  EXPECT_NEAR(field.y(), 0.0, 1e-10);
  EXPECT_NEAR(field.z(), 0.0, 1e-10);
}

TEST(EarthUtils, MagneticFieldAtMidLatitude) {
  double declination;
  double inclination;

  const auto field = EarthUtils::GetMagneticField(
      GeoPoint(54.5186, 18.54, 200.0f), declination, inclination);

  EXPECT_NEAR(field.x(), 17.9362e-6, 1e-9);
  EXPECT_NEAR(field.y(), -5.2499e-6, 1e-9);
  EXPECT_NEAR(field.z(), 49.9595e-6, 1e-9);

  EXPECT_NEAR(field.norm(), 53.3406e-6, 1e-9);

  EXPECT_NEAR(declination, -0.284746, 1e-5);
  EXPECT_NEAR(inclination, 1.212835, 1e-5);
}

TEST(EarthUtils, MagneticFieldDecreasesWithAltitude) {
  constexpr float altitude = 10000.0f;

  const auto surface_field =
      EarthUtils::GetMagneticField(GeoPoint(54.5186, 18.54, 0.0f));

  const auto elevated_field =
      EarthUtils::GetMagneticField(GeoPoint(54.5186, 18.54, altitude));

  const double radius = EarthUtils::kEarthRadius;
  const double expected_ratio = std::pow(radius / (radius + altitude), 3);

  EXPECT_LT(elevated_field.norm(), surface_field.norm());
  EXPECT_NEAR(elevated_field.norm() / surface_field.norm(), expected_ratio,
              1e-6);
}

// Expected values are PX4 v1.12.3's own lookup of the same table
// (get_mag_declination_degrees and friends).
TEST(EarthUtils, MagneticFieldFromTableAtGridNode) {
  double declination, inclination;
  const auto field = EarthUtils::GetMagneticFieldFromTable(
      GeoPoint(30.0, -100.0, 0.0f), declination, inclination);

  EXPECT_NEAR(declination, 824 * 1e-4, 1e-6);
  EXPECT_NEAR(TransformUtils::ToDegrees(inclination), 58.3386, 1e-3);
  EXPECT_NEAR(field.norm(), 0.46530e-4, 1e-9);
}

TEST(EarthUtils, MagneticFieldFromTableInterpolatesLikePx4) {
  double declination, inclination;
  const auto field = EarthUtils::GetMagneticFieldFromTable(
      GeoPoint(29.4296743, -95.1638485, 8.6f), declination, inclination);

  EXPECT_NEAR(TransformUtils::ToDegrees(declination), 1.8901, 1e-3);
  EXPECT_NEAR(TransformUtils::ToDegrees(inclination), 58.0718, 1e-3);
  EXPECT_NEAR(field.norm(), 0.46305e-4, 1e-9);
  EXPECT_NEAR(std::atan2(field.y(), field.x()), declination, 1e-6);
  EXPECT_NEAR(std::atan2(field.z(), std::hypot(field.x(), field.y())),
              inclination, 1e-6);
}

TEST(EarthUtils, MagneticFieldFromTableAtTableEdges) {
  double declination, inclination;
  const auto east = EarthUtils::GetMagneticFieldFromTable(
      GeoPoint(10.0, 180.0, 0.0f), declination, inclination);
  const auto west =
      EarthUtils::GetMagneticFieldFromTable(GeoPoint(10.0, -180.0, 0.0f));
  EXPECT_NEAR(east.x(), west.x(), 1e-12);
  EXPECT_NEAR(east.y(), west.y(), 1e-12);
  EXPECT_NEAR(east.z(), west.z(), 1e-12);

  EarthUtils::GetMagneticFieldFromTable(GeoPoint(90.0, 180.0, 0.0f),
                                        declination, inclination);
  EXPECT_NEAR(declination, -30329 * 1e-4, 1e-6);
  EarthUtils::GetMagneticFieldFromTable(GeoPoint(-90.0, -180.0, 0.0f),
                                        declination, inclination);
  EXPECT_NEAR(declination, 26020 * 1e-4, 1e-6);
}
