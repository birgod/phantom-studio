#pragma once

#include <cv/PhSlam.hpp>

// RTAB-Map as a SLAM provider: its frame-to-map visual odometry (with the
// IMU's orientation when there is one) feeding its graph SLAM (loop closure
// by appearance, TORO for the graph). A session keeps its map in a database
// of its own in the temporary folder: a copy of the map file when there is
// one, written back to a path when asked.
class PhRtabmapSlamProvider final : public PhSlamProvider {
public:
  static constexpr const char *kName = "RTAB-Map";
  static constexpr const char *kRgbd = "RTAB-Map RGB-D";

  std::string name() const override { return kName; }
  std::vector<PhSlamMethod> methods() const override;
  std::unique_ptr<PhSlamSession> createSession(const PhSlamSettings &settings,
                                               std::string &error) override;
};
