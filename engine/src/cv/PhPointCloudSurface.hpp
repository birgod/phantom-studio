#pragma once

#include "core/PhMesh3d.hpp"
#include "core/PhPointCloud.hpp"
#include "core/PhProvider.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <map>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// A surface through a cloud of points: a closed, smooth one (Poisson) or one
// that passes through the points themselves (ball pivoting). A provider
// (Open3D with PhantomOpen3D) makes it; the points and the mesh are in the
// same axes, whatever they are.
//
// A surface needs to know which side of it is out. The points carry no
// normals, so the provider estimates them and turns each towards a viewpoint
// that saw it (a scan's camera, the photos of a reconstruction) when there are
// any, and makes them agree with their neighbours when there are not, which
// can turn a whole surface inside out.

struct PhSurfaceSettings {
  // One of a provider's ways (PhSurfaceMethod::name); empty is the first.
  std::string method;
  // How finely: Poisson's octree depth, 2^depth cells across the cloud.
  // 8 is coarse and quick, 10 fine, 12 very slow.
  int depth = 9;
  // Poisson invents surface where there were no points; the part made from
  // the fewest points is cut away: this fraction of its vertices, 0..1.
  float trim = 0.05f;
  // Points farther from their 20 nearest than the rest are, by this many
  // standard deviations, are dropped first: strays a scan or a reconstruction
  // leaves, which a surface would reach out to. 0 keeps every point.
  float outlierDeviations = 2.0f;
  // Metres around each point whose neighbours give its normal (and ball
  // pivoting's ball). 0: from how far apart the points are.
  float radius = 0.0f;
  // Where the points were seen from, in their axes: each normal is turned
  // towards the nearest.
  std::vector<PhVector3f> viewpoints;
  // The provider's own settings, by its names.
  std::map<std::string, std::string> options;
};

struct PhSurfaceMethod {
  // Unique among every provider's ("Open3D Poisson").
  std::string name;
  std::string description;
};

// Called from any thread, several at once.
class PhSurfaceProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "surface";

  virtual std::vector<PhSurfaceMethod> methods() const = 0;
  std::vector<std::string> offeredNames() const override {
    std::vector<std::string> names;
    for (const auto &method : methods())
      names.push_back(method.name);
    return names;
  }
  // The surface as triangles, coloured from the points when they have
  // colours. Returns early -- false, `error` empty -- once `stop` asks.
  virtual bool build(const PhPointCloud &points,
                     const PhSurfaceSettings &settings, std::stop_token stop,
                     PhMesh3d &out, std::string &error) = 0;
};

PH_API std::vector<PhSurfaceMethod> phSurfaceMethods();
PH_API std::vector<std::string> phSurfaceMethodNames();

// Builds it with the way `settings` names (empty: the first there is). Stops
// early, as `stop` does, when the provider goes (its plugin unloading).
PH_API bool phBuildSurface(const PhPointCloud &points,
                           const PhSurfaceSettings &settings,
                           std::stop_token stop, PhMesh3d &out,
                           std::string &error);
