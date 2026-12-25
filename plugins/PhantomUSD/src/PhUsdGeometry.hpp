#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "PhUsdShading.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/timeCode.h>

// What the vertices of a part take from their prim's primvars.
struct PhUsdLayout {
  PhUsdCoordinates uv; // of no name: the prim's usual ones
  // Ph3dDecodeMesh::secondTexCoords; none unless a material asks for them, for
  // vertices are parted where they differ.
  std::optional<PhUsdCoordinates> secondUv;
  pxr::TfToken colorSet; // empty: white
  pxr::TfToken opacitySet;
};

// The faces of a prim, a UsdGeomMesh or one of the shapes USD knows by their
// measures. Reads what every part of it shares once.
class PhUsdGeometry {
public:
  // Whether prims of this type are read here.
  static bool reads(const pxr::UsdPrim &prim);

  PhUsdGeometry(pxr::UsdPrim prim, pxr::UsdTimeCode time);

  // False with nothing to draw; the reason, when that is a fault, in `error`.
  bool read(std::string &error);

  size_t faceCount() const { return _counts.size(); }
  size_t pointCount() const { return _points.size(); } // none of a shape
  // Its triangles in the prim's space, wound to face out in a right-handed one:
  // of these faces only when they are given. With `points`, which point each
  // vertex is at, and no vertex at two.
  Ph3dDecodeMesh part(const PhUsdLayout &layout,
                      const pxr::VtIntArray *faces = nullptr,
                      std::vector<uint32_t> *points = nullptr) const;

private:
  bool readMesh(std::string &error);
  bool readShape();
  void smoothNormals();
  pxr::GfVec3f faceNormal(size_t face) const;
  Ph3dDecodeMesh shapePart(const PhUsdLayout &layout) const;

  pxr::UsdPrim _prim;
  pxr::UsdTimeCode _time;

  pxr::VtVec3fArray _points;
  pxr::VtIntArray _counts;
  pxr::VtIntArray _indices;
  std::vector<size_t> _begins; // of each face, in _indices
  std::vector<bool> _holes;
  bool _leftHanded = false;

  // Empty: each face's own.
  pxr::VtVec3fArray _normals;
  pxr::TfToken _normalsLie;

  std::optional<Ph3dDecodeMesh> _shape;
};
