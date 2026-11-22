#pragma once

#include "core/PhPointCloud.hpp"
#include "core/PhProvider.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// Where one cloud of points lies in another, from nothing to start from: two
// scans of a room taken on different days, a part in a scan of a table, a map
// made today against one made last week. Each point's neighbourhood is
// described (FPFH), the descriptions matched, and the turn and shift most of
// the matches agree on kept; ICP (PhantomPCL's Align Point Clouds) then needs
// only to finish what this starts, and does it here too when asked.
//
// A provider (Open3D with PhantomOpen3D) does it. Both clouds are in metres,
// in any axes of the same handedness.

struct PhRegistrationSettings {
  // One of a provider's ways (PhRegistrationMethod::name); empty is the first.
  std::string method;
  // Metres the clouds are thinned to before they are described. Both are
  // seen at it, so it says how small a thing tells one place from another:
  // 5 cm for a room, 5 mm for a part on a table. Clouds already thinned (a
  // map at 5 cm) need about three times their spacing: at it, a room is
  // found a quarter turn off.
  float voxel = 0.05f;
  // Finishes with ICP (point to plane) on the clouds as they are.
  bool refine = true;
  // Where the source is believed to be already (the last answer): it is
  // only drawn in from there (ICP), not searched for -- quick, and it keeps
  // up with a map that bends slowly, but it does not find a place a voxel or
  // two from where it starts.
  std::optional<PhMatrix4f> start;
  // Both clouds have y up (each made with gravity: a SLAM with an IMU). The
  // turn is kept about y only, and one that would tilt y by more than
  // `maxTilt` degrees is not found: in a room, a wrong match often lays a
  // wall on the floor.
  bool upright = false;
  float maxTilt = 10.0f;
  // The provider's own settings, by its names.
  std::map<std::string, std::string> options;
};

struct PhRegistration {
  // Whether enough of the source landed on the target, and closely enough,
  // to believe it.
  bool found = false;
  // Takes the source's points to where they are in the target.
  PhMatrix4f transform = PhMatrix4f::Identity();
  // The share of the source with a target point within a voxel, 0..1.
  float fitness = 0.0f;
  // Metres, root mean square, between those pairs.
  float rmse = 0.0f;
};

struct PhRegistrationMethod {
  // Unique among every provider's ("Open3D RANSAC").
  std::string name;
  std::string description;
};

// Called from any thread, several at once.
class PhRegistrationProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "registration";

  virtual std::vector<PhRegistrationMethod> methods() const = 0;
  std::vector<std::string> offeredNames() const override {
    std::vector<std::string> names;
    for (const auto &method : methods())
      names.push_back(method.name);
    return names;
  }
  // Returns early -- false, `error` empty -- once `stop` asks. Not finding
  // it is not an error: true, with `found` false.
  virtual bool align(const PhPointCloud &source, const PhPointCloud &target,
                     const PhRegistrationSettings &settings,
                     std::stop_token stop, PhRegistration &out,
                     std::string &error) = 0;
};

PH_API std::vector<PhRegistrationMethod> phRegistrationMethods();
PH_API std::vector<std::string> phRegistrationMethodNames();

// Aligns with the way `settings` names (empty: the first there is). Stops
// early, as `stop` does, when the provider goes (its plugin unloading).
PH_API bool phAlignPointClouds(const PhPointCloud &source,
                               const PhPointCloud &target,
                               const PhRegistrationSettings &settings,
                               std::stop_token stop, PhRegistration &out,
                               std::string &error);
