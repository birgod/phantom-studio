#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "PhUsdShading.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/usd/attribute.h>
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

// Where on its mesh a vertex is.
struct PhUsdCorner {
  uint32_t face = 0;
  uint32_t corner = 0; // among all the corners of all the faces
  uint32_t point = 0;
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

  // What a part is made of: where its points are and which way they face, and
  // all the rest. Only what the file has something for.
  struct Attributes {
    std::vector<pxr::UsdAttribute> places;
    std::vector<pxr::UsdAttribute> others;
  };
  static Attributes attributesOf(const pxr::UsdPrim &prim,
                                 const PhUsdLayout &layout);
  // As part(), of a UsdGeomMesh that moves, with the corner each vertex is
  // taken from. `looks` are of the same faces at other times: corners that face
  // alike now and apart in one of those have a vertex each.
  Ph3dDecodeMesh movingPart(const PhUsdLayout &layout,
                            const pxr::VtIntArray *faces,
                            std::span<const PhUsdGeometry> looks,
                            std::vector<PhUsdCorner> &corners) const;
  // Whether corners at one point may face apart.
  bool isCreased() const;
  // Where those corners are and the way they face; false when it has other
  // faces than they are of.
  bool placesOf(const std::vector<PhUsdCorner> &corners,
                std::vector<PhVector3f> &positions,
                std::vector<PhVector3f> &normals) const;

private:
  Ph3dDecodeMesh make(const PhUsdLayout &layout, const pxr::VtIntArray *faces,
                      std::span<const PhUsdGeometry> looks,
                      std::vector<PhUsdCorner> *corners) const;
  pxr::GfVec3f normalAt(const PhUsdCorner &at) const;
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
