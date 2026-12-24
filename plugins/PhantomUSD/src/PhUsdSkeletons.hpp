#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "PhUsdFrame.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/timeCode.h>
#include <pxr/usd/usdSkel/cache.h>
#include <pxr/usd/usdSkel/skeletonQuery.h>
#include <pxr/usd/usdSkel/skinningQuery.h>

// A skeleton as nodes: its own, and one for each of its joints from `first`.
struct PhUsdSkeleton {
  pxr::UsdSkelSkeletonQuery query;
  int node = -1;
  int first = -1;
  int count = 0;
};

// What bends the mesh of one prim: joints, blend shapes or both, point by
// point.
struct PhUsdBending {
  pxr::SdfPath skeleton; // empty: none
  std::optional<pxr::UsdSkelSkinningQuery> skinning;

  // The joints each point follows, heaviest first, by their places in
  // `jointNames`; one entry for all when the mesh follows as a whole.
  pxr::VtTokenArray jointNames;
  std::vector<std::array<uint16_t, 4>> joints;
  std::vector<PhVector4f> weights;

  struct Shape {
    pxr::TfToken name;
    float weight = 0.0f;
    std::vector<PhVector3f> positions; // in the frame
    std::vector<PhVector3f> normals;   // empty: not said
  };
  std::vector<Shape> shapes;

  bool bends() const { return !joints.empty(); }
  // Gives the mesh its influences and morph targets: `points` is the point each
  // of its vertices is at.
  void bend(Ph3dDecodeMesh &mesh, const std::vector<uint32_t> &points) const;
};

class PhUsdSkeletons {
public:
  PhUsdSkeletons(std::string filepath, pxr::UsdTimeCode time,
                 const PhUsdFrame &frame, Ph3dDecodeResult &out)
      : _filepath(std::move(filepath)), _time(time), _frame(frame), _out(out) {}

  // Finds what is bound to what under a SkelRoot: before the prims under it.
  void enter(const pxr::UsdPrim &root);

  // Whether anything may be said to bend a prim.
  bool mayBend(const pxr::UsdPrim &prim) const;
  // What bends a prim of so many points, 0 for a shape without any; none when
  // nothing does.
  std::optional<PhUsdBending> bendingOf(const pxr::UsdPrim &prim,
                                        size_t points);

  // Puts a skeleton's joints under its node.
  void addSkeleton(const pxr::UsdPrim &prim, int node);
  const PhUsdSkeleton *find(const pxr::SdfPath &path) const;
  const std::map<pxr::SdfPath, PhUsdSkeleton> &all() const {
    return _skeletons;
  }

  // The skin that has a prim follow its skeleton; -1 when it cannot.
  int addSkin(const pxr::UsdPrim &prim, const PhUsdBending &bending);

  // Shapes with others between them and rest, which are passed over.
  int inbetweens() const { return _inbetweens; }

  // The joints' transforms under their parents.
  std::vector<Eigen::Matrix4d> pose(const PhUsdSkeleton &skeleton,
                                    pxr::UsdTimeCode time) const;
  // The weights of a prim's shapes; empty when nothing says.
  std::vector<float> weights(const PhUsdBending &bending,
                             pxr::UsdTimeCode time) const;
  // Whose animation moves the shapes.
  pxr::UsdSkelAnimQuery animationOf(const PhUsdBending &bending) const;

private:
  struct Bound {
    pxr::SdfPath skeleton;
    pxr::UsdSkelSkinningQuery skinning;
  };

  void readJoints(const pxr::UsdPrim &prim, const Bound &bound, size_t points,
                  PhUsdBending &out) const;
  void readShapes(const pxr::UsdPrim &prim, size_t points, PhUsdBending &out);

  std::string _filepath;
  pxr::UsdTimeCode _time;
  const PhUsdFrame &_frame;
  Ph3dDecodeResult &_out;
  pxr::UsdSkelCache _cache;
  std::map<pxr::SdfPath, Bound> _bound; // by the prim that is bent
  std::map<pxr::SdfPath, PhUsdSkeleton> _skeletons;
  int _inbetweens = 0;
};
