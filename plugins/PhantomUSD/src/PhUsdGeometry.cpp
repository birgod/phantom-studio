#include "PhUsdGeometry.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhPrimitiveMesh3d.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>

#include <pxr/base/gf/vec2f.h>
#include <pxr/usd/usdGeom/capsule.h>
#include <pxr/usd/usdGeom/cone.h>
#include <pxr/usd/usdGeom/cube.h>
#include <pxr/usd/usdGeom/cylinder.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/plane.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/sphere.h>

using namespace pxr;

namespace {

// How many values a mesh of these measures wants, for each way they can lie.
size_t countFor(const TfToken &lie, size_t faces, size_t corners,
                size_t points) {
  if (lie == UsdGeomTokens->uniform)
    return faces;
  if (lie == UsdGeomTokens->faceVarying)
    return corners;
  if (lie == UsdGeomTokens->vertex || lie == UsdGeomTokens->varying)
    return points;
  return 1;
}

size_t indexOf(const TfToken &lie, const PhUsdCorner &at) {
  if (lie == UsdGeomTokens->uniform)
    return at.face;
  if (lie == UsdGeomTokens->faceVarying)
    return at.corner;
  if (lie == UsdGeomTokens->vertex || lie == UsdGeomTokens->varying)
    return at.point;
  return 0;
}

// A primvar's values where they are on the mesh; empty when it has none that
// fit it.
template <typename Value> struct Laid {
  VtArray<Value> values;
  TfToken lie;

  const Value *at(const PhUsdCorner &corner) const {
    const size_t index = indexOf(lie, corner);
    return index < values.size() ? &values[index] : nullptr;
  }
};

template <typename Value>
Laid<Value> valuesOf(const UsdGeomPrimvar &primvar, UsdTimeCode time) {
  Laid<Value> laid;
  VtValue flat;
  if (!primvar || !primvar.ComputeFlattened(&flat, time))
    return laid;
  if (flat.CanCast<VtArray<Value>>())
    laid.values =
        flat.Cast<VtArray<Value>>().template UncheckedGet<VtArray<Value>>();
  laid.lie = primvar.GetInterpolation();
  return laid;
}

GfVec3f normalized(GfVec3f v, const GfVec3f &fallback) {
  const float length = v.GetLength();
  return length > 1e-20f ? v / length : fallback;
}

// Cuts a face into triangles, as places among its corners. Any simple polygon,
// convex or not; one that crosses itself comes out as a fan.
void triangulate(const std::vector<GfVec3f> &corners, const GfVec3f &normal,
                 std::vector<std::array<int, 3>> &out) {
  out.clear();
  const int count = static_cast<int>(corners.size());
  const auto fan = [&] {
    out.clear();
    for (int i = 1; i + 1 < count; ++i)
      out.push_back({0, i, i + 1});
  };
  // How far c is to the left of a to b, seen from the front.
  const auto side = [&](int a, int b, int c) {
    return GfDot(GfCross(corners[b] - corners[a], corners[c] - corners[a]),
                 normal);
  };
  bool convex = true;
  for (int i = 0; count > 3 && i < count; ++i)
    convex = convex && side(i, (i + 1) % count, (i + 2) % count) >= 0.0f;
  if (convex)
    return fan();

  std::vector<int> left(count);
  for (int i = 0; i < count; ++i)
    left[i] = i;
  while (left.size() > 3) {
    const size_t size = left.size();
    bool cut = false;
    for (size_t i = 0; i < size && !cut; ++i) {
      const int a = left[(i + size - 1) % size];
      const int b = left[i];
      const int c = left[(i + 1) % size];
      if (side(a, b, c) <= 0.0f)
        continue;
      const bool ear = std::ranges::none_of(left, [&](int p) {
        return corners[p] != corners[a] && corners[p] != corners[b] &&
               corners[p] != corners[c] && side(a, b, p) >= 0.0f &&
               side(b, c, p) >= 0.0f && side(c, a, p) >= 0.0f;
      });
      if (!ear)
        continue;
      out.push_back({a, b, c});
      left.erase(left.begin() + static_cast<std::ptrdiff_t>(i));
      cut = true;
    }
    if (!cut)
      return fan();
  }
  out.push_back({left[0], left[1], left[2]});
}

// Vertices, each kept once: an open table of places in the list, never more
// than half full. With `who`, once for each it is said to be of.
class Welder {
public:
  Welder(Ph3dDecodeMesh &mesh, bool hasSecond, std::vector<uint64_t> *who,
         size_t most)
      : _vertices(mesh.vertices),
        _second(hasSecond ? &mesh.secondTexCoords : nullptr), _who(who),
        _table(std::bit_ceil(most * 2 + 1), kFree) {}

  // `second` is left out where the mesh has none.
  uint32_t add(const Ph3dDecodeVertex &vertex, const PhVector2f &second,
               uint64_t who) {
    const Words words = wordsOf(vertex, second);
    uint64_t hash = 0xcbf29ce484222325ull ^ (_who ? who : 0u);
    for (const uint32_t word : words)
      hash = (std::rotl(hash, 23) ^ word) * 0x9e3779b97f4a7c15ull;
    const size_t mask = _table.size() - 1;
    for (size_t at = (hash ^ (hash >> 32)) & mask;; at = (at + 1) & mask) {
      if (_table[at] == kFree) {
        _table[at] = static_cast<uint32_t>(_vertices.size());
        _vertices.push_back(vertex);
        if (_second)
          _second->push_back(second);
        if (_who)
          _who->push_back(who);
        return _table[at];
      }
      if ((!_who || (*_who)[_table[at]] == who) &&
          wordsOf(_vertices[_table[at]],
                  _second ? (*_second)[_table[at]] : second) == words)
        return _table[at];
    }
  }

private:
  using Words = std::array<uint32_t, 14>;
  static constexpr uint32_t kFree = UINT32_MAX;

  static Words wordsOf(const Ph3dDecodeVertex &v, const PhVector2f &second) {
    const std::array<float, 14> numbers{
        v.position.x(), v.position.y(), v.position.z(), v.normal.x(),
        v.normal.y(),   v.normal.z(),   v.color.r,      v.color.g,
        v.color.b,      v.color.a,      v.texCoord.x(), v.texCoord.y(),
        second.x(),     second.y()};
    return std::bit_cast<Words>(numbers);
  }

  std::vector<Ph3dDecodeVertex> &_vertices;
  std::vector<PhVector2f> *_second;
  std::vector<uint64_t> *_who;
  std::vector<uint32_t> _table;
};

// The set a material asks for. A name nothing answers to is common -- "st" of
// a mesh that has only a "UVMap" -- and its one set is then what was meant.
// Without a name, for a material that has no picture yet, it is the mesh's
// usual one.
UsdGeomPrimvar uvOf(const UsdPrim &prim, const TfToken &name) {
  const UsdGeomPrimvarsAPI api(prim);
  if (!name.IsEmpty())
    if (UsdGeomPrimvar primvar = api.FindPrimvarWithInheritance(name);
        primvar && primvar.HasValue())
      return primvar;
  UsdGeomPrimvar best;
  int most = 0;
  for (const UsdGeomPrimvar &primvar : api.GetPrimvarsWithValues()) {
    const SdfValueTypeName type = primvar.GetTypeName().GetScalarType();
    const bool isMeant = type.GetRole() == SdfValueRoleNames->TextureCoordinate;
    // One value for all of it lays nothing out.
    if ((!isMeant && type != SdfValueTypeNames->Float2) ||
        primvar.GetInterpolation() == UsdGeomTokens->constant)
      continue;
    const int fits = primvar.GetPrimvarName() == "st" ? 3 : isMeant ? 2 : 1;
    if (fits > most) {
      most = fits;
      best = primvar;
    }
  }
  return best;
}

// USD counts V up from the bottom; the engine down from the top.
PhVector2f movedBy(const Eigen::Affine2f &transform, float u, float v) {
  const Eigen::Vector2f moved = transform * Eigen::Vector2f(u, v);
  return PhVector2f(moved.x(), 1.0f - moved.y());
}

} // namespace

bool PhUsdGeometry::reads(const UsdPrim &prim) {
  return prim.IsA<UsdGeomMesh>() || prim.IsA<UsdGeomCube>() ||
         prim.IsA<UsdGeomSphere>() || prim.IsA<UsdGeomCylinder>() ||
         prim.IsA<UsdGeomCone>() || prim.IsA<UsdGeomCapsule>() ||
         prim.IsA<UsdGeomPlane>();
}

PhUsdGeometry::PhUsdGeometry(UsdPrim prim, UsdTimeCode time)
    : _prim(std::move(prim)), _time(time) {}

bool PhUsdGeometry::read(std::string &error) {
  return _prim.IsA<UsdGeomMesh>() ? readMesh(error) : readShape();
}

bool PhUsdGeometry::readMesh(std::string &error) {
  const UsdGeomMesh mesh(_prim);
  mesh.GetPointsAttr().Get(&_points, _time);
  mesh.GetFaceVertexCountsAttr().Get(&_counts, _time);
  mesh.GetFaceVertexIndicesAttr().Get(&_indices, _time);
  if (_points.empty() || _counts.empty())
    return false;
  if (!UsdGeomMesh::ValidateTopology(_indices, _counts, _points.size(), &error))
    return false;

  _begins.reserve(_counts.size());
  size_t begin = 0;
  for (const int count : _counts) {
    _begins.push_back(begin);
    begin += static_cast<size_t>(count);
  }
  _holes.assign(_counts.size(), false);
  VtIntArray holes;
  mesh.GetHoleIndicesAttr().Get(&holes, _time);
  for (const int hole : holes)
    if (hole >= 0 && static_cast<size_t>(hole) < _holes.size())
      _holes[hole] = true;
  TfToken orientation;
  mesh.GetOrientationAttr().Get(&orientation, _time);
  _leftHanded = orientation == UsdGeomTokens->leftHanded;

  // The primvar goes before the attribute, says UsdGeomMesh.
  if (const UsdGeomPrimvar primvar =
          UsdGeomPrimvarsAPI(_prim).GetPrimvar(UsdGeomTokens->normals);
      primvar && primvar.HasValue()) {
    const auto laid = valuesOf<GfVec3f>(primvar, _time);
    _normals = laid.values;
    _normalsLie = laid.lie;
  }
  if (_normals.empty()) {
    mesh.GetNormalsAttr().Get(&_normals, _time);
    _normalsLie = mesh.GetNormalsInterpolation();
  }
  if (_normals.size() <
      countFor(_normalsLie, _counts.size(), _indices.size(), _points.size()))
    _normals = {};
  if (_normals.empty()) {
    // A cage of a smooth surface is shaded as the surface; the others are
    // faceted.
    TfToken scheme;
    mesh.GetSubdivisionSchemeAttr().Get(&scheme, _time);
    if (scheme == UsdGeomTokens->catmullClark || scheme == UsdGeomTokens->loop)
      smoothNormals();
  }
  return true;
}

// Newell's, of any polygon, as long as twice its area, out of the front.
GfVec3f PhUsdGeometry::faceNormal(size_t face) const {
  GfVec3f sum(0.0f);
  const size_t begin = _begins[face];
  const size_t count = static_cast<size_t>(_counts[face]);
  if (count < 3)
    return sum;
  const GfVec3f &first = _points[_indices[begin]];
  for (size_t i = 1; i + 1 < count; ++i)
    sum += GfCross(_points[_indices[begin + i]] - first,
                   _points[_indices[begin + i + 1]] - first);
  return _leftHanded ? -sum : sum;
}

void PhUsdGeometry::smoothNormals() {
  std::vector<GfVec3f> sums(_points.size(), GfVec3f(0.0f));
  for (size_t face = 0; face < _counts.size(); ++face) {
    const GfVec3f normal = faceNormal(face);
    for (int i = 0; i < _counts[face]; ++i)
      sums[_indices[_begins[face] + i]] += normal;
  }
  _normals.assign(sums.begin(), sums.end());
  _normalsLie = UsdGeomTokens->vertex;
}

Ph3dDecodeMesh PhUsdGeometry::part(const PhUsdLayout &layout,
                                   const VtIntArray *faces,
                                   std::vector<uint32_t> *points) const {
  if (_shape) {
    Ph3dDecodeMesh made = shapePart(layout);
    if (points)
      points->assign(made.vertices.size(), 0);
    return made;
  }
  std::vector<PhUsdCorner> corners;
  Ph3dDecodeMesh made = make(layout, faces, {}, points ? &corners : nullptr);
  if (points) {
    points->clear();
    points->reserve(corners.size());
    for (const PhUsdCorner &corner : corners)
      points->push_back(corner.point);
  }
  return made;
}

Ph3dDecodeMesh
PhUsdGeometry::movingPart(const PhUsdLayout &layout, const VtIntArray *faces,
                          std::span<const PhUsdGeometry> looks,
                          std::vector<PhUsdCorner> &corners) const {
  return make(layout, faces, looks, &corners);
}

Ph3dDecodeMesh PhUsdGeometry::make(const PhUsdLayout &layout,
                                   const VtIntArray *faces,
                                   std::span<const PhUsdGeometry> looks,
                                   std::vector<PhUsdCorner> *taken) const {
  const UsdGeomPrimvarsAPI primvars(_prim);
  const auto uvs = valuesOf<GfVec2f>(uvOf(_prim, layout.uv.set), _time);
  Laid<GfVec2f> secondUvs;
  if (layout.secondUv)
    secondUvs = valuesOf<GfVec2f>(uvOf(_prim, layout.secondUv->set), _time);
  Laid<GfVec3f> colors;
  if (!layout.colorSet.IsEmpty())
    colors = valuesOf<GfVec3f>(
        primvars.FindPrimvarWithInheritance(layout.colorSet), _time);
  Laid<float> opacities;
  if (!layout.opacitySet.IsEmpty())
    opacities = valuesOf<float>(
        primvars.FindPrimvarWithInheritance(layout.opacitySet), _time);

  Ph3dDecodeMesh made;
  size_t most = 0;
  if (faces)
    for (const int face : *faces)
      most += face >= 0 && static_cast<size_t>(face) < _counts.size()
                  ? static_cast<size_t>(_counts[face])
                  : 0;
  else
    most = _indices.size();
  std::vector<uint64_t> who;
  Welder welder(made, layout.secondUv.has_value(), taken ? &who : nullptr,
                most);
  std::vector<GfVec3f> corners;
  std::vector<std::array<int, 3>> triangles;
  const auto addFace = [&](size_t face) {
    const int count = _counts[face];
    if (_holes[face] || count < 3)
      return;
    const GfVec3f flat = normalized(faceNormal(face), GfVec3f(0, 1, 0));
    // From the front, whichever way round the file has them.
    const auto cornerAt = [&](int i) {
      return _begins[face] +
             static_cast<size_t>(_leftHanded ? count - 1 - i : i);
    };
    corners.clear();
    for (int i = 0; i < count; ++i)
      corners.push_back(_points[_indices[cornerAt(i)]]);
    triangulate(corners, flat, triangles);
    for (const auto &triangle : triangles)
      for (const int i : triangle) {
        PhUsdCorner at;
        at.face = static_cast<uint32_t>(face);
        at.corner = static_cast<uint32_t>(cornerAt(i));
        at.point = static_cast<uint32_t>(_indices[at.corner]);
        Ph3dDecodeVertex v;
        const GfVec3f &p = _points[at.point];
        v.position = PhVector3f(p[0], p[1], p[2]);
        GfVec3f n = flat;
        if (const size_t index = indexOf(_normalsLie, at);
            index < _normals.size())
          n = normalized(_normals[index], flat);
        v.normal = PhVector3f(n[0], n[1], n[2]);
        v.color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
        if (const GfVec3f *color = colors.at(at))
          v.color = PhColor((*color)[0], (*color)[1], (*color)[2], 1.0f);
        if (const float *opacity = opacities.at(at))
          v.color.a = *opacity;
        v.texCoord = PhVector2f(0.0f, 0.0f);
        if (const GfVec2f *uv = uvs.at(at))
          v.texCoord = movedBy(layout.uv.transform, (*uv)[0], (*uv)[1]);
        PhVector2f second(0.0f, 0.0f);
        if (const GfVec2f *uv = secondUvs.at(at))
          second = movedBy(layout.secondUv->transform, (*uv)[0], (*uv)[1]);
        uint64_t whose = at.point;
        for (const PhUsdGeometry &look : looks) {
          const GfVec3f way = look.normalAt(at);
          for (int axis = 0; axis < 3; ++axis)
            whose = (std::rotl(whose, 23) ^
                     std::bit_cast<uint32_t>(way[axis] + 0.0f)) *
                    0x9e3779b97f4a7c15ull;
        }
        made.indices.push_back(welder.add(v, second, whose));
        if (taken && taken->size() < made.vertices.size())
          taken->push_back(at);
      }
  };
  if (!faces) {
    for (size_t face = 0; face < _counts.size(); ++face)
      addFace(face);
  } else {
    for (const int face : *faces)
      if (face >= 0 && static_cast<size_t>(face) < _counts.size())
        addFace(static_cast<size_t>(face));
  }
  return made;
}

bool PhUsdGeometry::isCreased() const {
  return !_shape &&
         (_normals.empty() || _normalsLie == UsdGeomTokens->uniform ||
          _normalsLie == UsdGeomTokens->faceVarying);
}

GfVec3f PhUsdGeometry::normalAt(const PhUsdCorner &at) const {
  const size_t index = indexOf(_normalsLie, at);
  if (index < _normals.size() && _normals[index].GetLength() > 1e-20f)
    return _normals[index].GetNormalized();
  return normalized(faceNormal(at.face), GfVec3f(0, 1, 0));
}

bool PhUsdGeometry::placesOf(const std::vector<PhUsdCorner> &corners,
                             std::vector<PhVector3f> &positions,
                             std::vector<PhVector3f> &normals) const {
  positions.reserve(corners.size());
  normals.reserve(corners.size());
  for (const PhUsdCorner &at : corners) {
    if (at.face >= _counts.size() || at.point >= _points.size())
      return false;
    const GfVec3f &p = _points[at.point];
    positions.emplace_back(p[0], p[1], p[2]);
    const GfVec3f n = normalAt(at);
    normals.emplace_back(n[0], n[1], n[2]);
  }
  return true;
}

PhUsdGeometry::Attributes
PhUsdGeometry::attributesOf(const UsdPrim &prim, const PhUsdLayout &layout) {
  Attributes all;
  const auto add = [](std::vector<UsdAttribute> &to,
                      const UsdAttribute &attribute) {
    if (attribute && attribute.HasAuthoredValue())
      to.push_back(attribute);
  };
  const auto addPrimvar = [&](std::vector<UsdAttribute> &to,
                              const UsdGeomPrimvar &primvar) {
    if (!primvar)
      return;
    add(to, primvar.GetAttr());
    add(to, primvar.GetIndicesAttr());
  };
  const UsdGeomPrimvarsAPI primvars(prim);
  if (const UsdGeomMesh mesh(prim); mesh) {
    add(all.places, mesh.GetPointsAttr());
    add(all.places, mesh.GetNormalsAttr());
    addPrimvar(all.places, primvars.GetPrimvar(UsdGeomTokens->normals));
    add(all.others, mesh.GetFaceVertexCountsAttr());
    add(all.others, mesh.GetFaceVertexIndicesAttr());
    add(all.others, mesh.GetHoleIndicesAttr());
    add(all.others, mesh.GetOrientationAttr());
    addPrimvar(all.others, uvOf(prim, layout.uv.set));
    if (layout.secondUv)
      addPrimvar(all.others, uvOf(prim, layout.secondUv->set));
  } else {
    for (const TfToken &measure :
         {UsdGeomTokens->size, UsdGeomTokens->radius, UsdGeomTokens->height,
          UsdGeomTokens->width, UsdGeomTokens->length, UsdGeomTokens->axis})
      add(all.places, prim.GetAttribute(measure));
  }
  for (const TfToken &set : {layout.colorSet, layout.opacitySet})
    if (!set.IsEmpty())
      addPrimvar(all.others, primvars.FindPrimvarWithInheritance(set));
  return all;
}

bool PhUsdGeometry::readShape() {
  const auto number = [&](const UsdAttribute &attribute) {
    double value = 0.0;
    attribute.Get(&value, _time);
    return static_cast<float>(value);
  };
  TfToken axis = UsdGeomTokens->y;
  std::shared_ptr<PhMesh3d> shape;
  if (const UsdGeomCube cube(_prim); cube) {
    const float size = number(cube.GetSizeAttr());
    shape = PhPrimitiveMesh3d::makeBoxGeometry(size, size, size);
  } else if (const UsdGeomSphere sphere(_prim); sphere) {
    shape =
        PhPrimitiveMesh3d::makeSphereGeometry(number(sphere.GetRadiusAttr()));
  } else if (const UsdGeomCylinder cylinder(_prim); cylinder) {
    cylinder.GetAxisAttr().Get(&axis, _time);
    shape = PhPrimitiveMesh3d::makeCylinderGeometry(
        number(cylinder.GetRadiusAttr()), number(cylinder.GetHeightAttr()));
  } else if (const UsdGeomCone cone(_prim); cone) {
    cone.GetAxisAttr().Get(&axis, _time);
    shape = PhPrimitiveMesh3d::makeConeGeometry(number(cone.GetRadiusAttr()),
                                                number(cone.GetHeightAttr()));
  } else if (const UsdGeomCapsule capsule(_prim); capsule) {
    capsule.GetAxisAttr().Get(&axis, _time);
    shape = PhPrimitiveMesh3d::makeCapsuleGeometry(
        number(capsule.GetRadiusAttr()), number(capsule.GetHeightAttr()));
  } else if (const UsdGeomPlane plane(_prim); plane) {
    plane.GetAxisAttr().Get(&axis, _time);
    float width = number(plane.GetWidthAttr());
    float length = number(plane.GetLengthAttr());
    // Facing along X its width is along Z, and what is turned there is the
    // engine's depth.
    if (axis == UsdGeomTokens->x)
      std::swap(width, length);
    shape = PhPrimitiveMesh3d::makePlaneGeometry(width, length);
  }
  if (!shape || shape->vertices().empty())
    return false;

  // From the engine's frame to a right-handed one, and from up along Y to up
  // along the shape's axis.
  const auto turned = [&](const PhVector3f &v) {
    const float x = v.x(), y = v.y(), z = -v.z();
    if (axis == UsdGeomTokens->x)
      return PhVector3f(y, -x, z);
    if (axis == UsdGeomTokens->z)
      return PhVector3f(x, -z, y);
    return PhVector3f(x, y, z);
  };
  Ph3dDecodeMesh mesh;
  for (const PhMesh3d::Vertex &vertex : shape->vertices())
    mesh.vertices.push_back({turned(vertex.position), turned(vertex.normal),
                             PhColor(1.0f, 1.0f, 1.0f, 1.0f), vertex.texCoord});
  mesh.indices.resize(shape->indexData().size() / sizeof(uint32_t));
  std::memcpy(mesh.indices.data(), shape->indexData().data(),
              mesh.indices.size() * sizeof(uint32_t));
  ph3dRewind(mesh);
  _shape = std::move(mesh);
  return true;
}

Ph3dDecodeMesh PhUsdGeometry::shapePart(const PhUsdLayout &layout) const {
  Ph3dDecodeMesh made = *_shape;
  const UsdGeomPrimvarsAPI primvars(_prim);
  // One value for the whole shape: it has no faces of its own to lie on.
  const auto color = valuesOf<GfVec3f>(
      primvars.FindPrimvarWithInheritance(layout.colorSet), _time);
  const auto opacity = valuesOf<float>(
      primvars.FindPrimvarWithInheritance(layout.opacitySet), _time);
  for (Ph3dDecodeVertex &vertex : made.vertices) {
    if (!layout.colorSet.IsEmpty() && !color.values.empty())
      vertex.color = PhColor(color.values[0][0], color.values[0][1],
                             color.values[0][2], 1.0f);
    if (!layout.opacitySet.IsEmpty() && !opacity.values.empty())
      vertex.color.a = opacity.values[0];
    const float u = vertex.texCoord.x();
    const float v = 1.0f - vertex.texCoord.y();
    vertex.texCoord = movedBy(layout.uv.transform, u, v);
    if (layout.secondUv)
      made.secondTexCoords.push_back(movedBy(layout.secondUv->transform, u, v));
  }
  return made;
}
