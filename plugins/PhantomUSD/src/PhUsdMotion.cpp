#include "PhUsdMotion.hpp"

#include "os/PhFilePath.hpp"

#include <algorithm>
#include <set>

#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usdGeom/subset.h>
#include <pxr/usd/usdShade/materialBindingAPI.h>

using namespace pxr;

namespace {

// Times at which corners that face alike at the first are looked at again.
constexpr size_t kLooks = 4;

std::vector<UsdAttribute> subsetsOf(const UsdPrim &prim, const UsdPrim &part) {
  if (part != prim)
    return {UsdGeomSubset(part).GetIndicesAttr()};
  std::vector<UsdAttribute> all;
  for (const UsdGeomSubset &subset :
       UsdShadeMaterialBindingAPI(prim).GetMaterialBindSubsets())
    all.push_back(subset.GetIndicesAttr());
  return all;
}

bool changes(const UsdAttribute &attribute) {
  return attribute && attribute.ValueMightBeTimeVarying();
}

} // namespace

PhUsdMovingPart::PhUsdMovingPart(const UsdPrim &prim, const UsdPrim &part,
                                 PhUsdLayout layout)
    : _prim(prim), _layout(std::move(layout)), _subsets(subsetsOf(prim, part)),
      _isRest(part == prim),
      _attributes(PhUsdGeometry::attributesOf(prim, _layout)) {
  const auto keep = [](std::vector<UsdAttribute> &attributes) {
    std::erase_if(attributes,
                  [](const UsdAttribute &a) { return !changes(a); });
  };
  _attributes.others.insert(_attributes.others.end(), _subsets.begin(),
                            _subsets.end());
  keep(_attributes.places);
  keep(_attributes.others);
}

bool PhUsdMovingPart::comesAndGoes(const UsdPrim &prim, const UsdPrim &part) {
  return changes(UsdGeomMesh(prim).GetFaceVertexCountsAttr()) ||
         std::ranges::any_of(subsetsOf(prim, part), changes);
}

std::vector<double> PhUsdMovingPart::samples() const {
  std::set<double> all;
  for (const auto *attributes : {&_attributes.places, &_attributes.others})
    for (const UsdAttribute &attribute : *attributes) {
      std::vector<double> times;
      attribute.GetTimeSamples(&times);
      all.insert(times.begin(), times.end());
    }
  return {all.begin(), all.end()};
}

// None: all there are.
std::optional<VtIntArray>
PhUsdMovingPart::facesAt(const PhUsdGeometry &geometry, double time) const {
  if (_subsets.empty())
    return std::nullopt;
  VtIntArray faces;
  if (!_isRest) {
    _subsets[0].Get(&faces, time);
    return faces;
  }
  std::vector<bool> taken(geometry.faceCount(), false);
  for (const UsdAttribute &subset : _subsets) {
    subset.Get(&faces, time);
    for (const int face : faces)
      if (face >= 0 && static_cast<size_t>(face) < taken.size())
        taken[face] = true;
  }
  VtIntArray rest;
  for (size_t face = 0; face < taken.size(); ++face)
    if (!taken[face])
      rest.push_back(static_cast<int>(face));
  return rest;
}

bool PhUsdMovingPart::begin(std::vector<double> times, Ph3dDecodeMesh &out,
                            std::string &error) {
  _times = std::move(times);
  const double start = _times.front();
  PhUsdGeometry geometry(_prim, start);
  if (!geometry.read(error))
    return error.empty();
  // Of some programs every frame has all of it, the faces that never change
  // too.
  for (const UsdAttribute &attribute : _attributes.others) {
    VtValue value;
    attribute.Get(&value, start);
    _first.emplace_back(attribute, value.GetHash());
  }
  const auto faces = facesAt(geometry, start);
  if (!_prim.IsA<UsdGeomMesh>()) {
    out = geometry.part(_layout);
  } else {
    std::vector<PhUsdGeometry> looks;
    for (size_t i = 1; geometry.isCreased() && i <= kLooks; ++i) {
      const double time = _times[(_times.size() - 1) * i / kLooks];
      PhUsdGeometry look(_prim, time);
      if (std::string ignored; time != start && isAsAtFirst(time) &&
                               look.read(ignored) &&
                               look.pointCount() == geometry.pointCount())
        looks.push_back(std::move(look));
    }
    out = geometry.movingPart(_layout, faces ? &*faces : nullptr, looks,
                              _corners);
  }
  _count = out.vertices.size();
  return true;
}

bool PhUsdMovingPart::isAsAtFirst(double time) const {
  return std::ranges::all_of(_first, [&](const auto &first) {
    VtValue value;
    first.first.Get(&value, time);
    return value.GetHash() == first.second;
  });
}

bool PhUsdMovingPart::moment(size_t index, const PhUsdFrame &frame,
                             Ph3dDecodeMoment &out, std::string &error) const {
  if (index >= _times.size()) {
    error = "the file has no such moment";
    return false;
  }
  const double time = _times[index];
  PhUsdGeometry geometry(_prim, time);
  // With nothing there then, without a word.
  if (!geometry.read(error))
    return error.empty();

  if (_count > 0 && isAsAtFirst(time)) {
    if (!_corners.empty()) {
      if (!geometry.placesOf(_corners, out.positions, out.normals)) {
        error = "it has too few points";
        return false;
      }
    } else if (const Ph3dDecodeMesh shape = geometry.part(_layout);
               shape.vertices.size() == _count) {
      for (const Ph3dDecodeVertex &vertex : shape.vertices) {
        out.positions.push_back(vertex.position);
        out.normals.push_back(vertex.normal);
      }
    }
  }
  const auto place = [&](PhVector3f &v) {
    v = frame.place(GfVec3f(v.x(), v.y(), v.z()));
    v.z() = -v.z();
  };
  const auto turn = [&](PhVector3f &v) {
    v = frame.way(GfVec3f(v.x(), v.y(), v.z()));
    v.z() = -v.z();
  };
  if (!out.positions.empty()) {
    std::ranges::for_each(out.positions, place);
    std::ranges::for_each(out.normals, turn);
    return true;
  }
  const auto faces = facesAt(geometry, time);
  out.mesh = geometry.part(_layout, faces ? &*faces : nullptr);
  for (Ph3dDecodeVertex &vertex : out.mesh.vertices) {
    place(vertex.position);
    turn(vertex.normal);
  }
  ph3dRewind(out.mesh);
  return true;
}

PhUsdMotion::PhUsdMotion(UsdStageRefPtr stage, PhUsdFrame frame,
                         std::map<std::string, PhUsdMovingPart> parts,
                         File root, std::filesystem::file_time_type opened)
    : _stage(std::move(stage)), _frame(frame), _parts(std::move(parts)) {
  std::set<std::filesystem::path> paths;
  for (const SdfLayerHandle &layer : _stage->GetUsedLayers()) {
    const std::string path =
        ArSplitPackageRelativePathOuter(layer->GetRealPath()).first;
    if (!path.empty())
      paths.insert(PhFilePath::fromUtf8(path));
  }
  paths.erase(root.path);
  for (const std::filesystem::path &path : paths) {
    _files.push_back(fileAt(path));
    _isTorn |= _files.back().written > opened;
  }
  _files.push_back(std::move(root));
}

PhUsdMotion::File PhUsdMotion::fileAt(std::filesystem::path path) {
  std::error_code ec;
  File file;
  file.written = std::filesystem::last_write_time(path, ec);
  file.size = std::filesystem::file_size(path, ec);
  file.path = std::move(path);
  return file;
}

bool PhUsdMotion::isStale() const {
  return _isTorn || std::ranges::any_of(_files, [](const File &file) {
           return fileAt(file.path) != file;
         });
}

bool PhUsdMotion::moment(const std::string &key, size_t index,
                         Ph3dDecodeMoment &out, std::string &error) const {
  const auto part = _parts.find(key);
  if (part == _parts.end()) {
    error = "it no longer moves in the file";
    return false;
  }
  return part->second.moment(index, _frame, out, error);
}
