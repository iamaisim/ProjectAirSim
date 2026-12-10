// MIT License. All rights reserved.

#include <cmath>

#include "core_sim/earth_utils.hpp"
#include "gtest/gtest.h"

namespace projectairsim = microsoft::projectairsim;

using projectairsim::EarthUtils;
using projectairsim::GeoPoint;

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
