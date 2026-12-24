#include "PhUsdReader.hpp"

#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"
#include "PhUsdGeometry.hpp"
#include "PhUsdMaterials.hpp"

#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <Eigen/Dense>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/gprim.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/pointInstancer.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/subset.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformable.h>
#include <pxr/usd/usdLux/lightAPI.h>
#include <pxr/usd/usdShade/materialBindingAPI.h>
#include <pxr/usd/usdShade/nodeGraph.h>
#include <pxr/usd/usdShade/shader.h>

using namespace pxr;

namespace {

class Reader {
public:
  Reader(UsdStageRefPtr stage, std::string filepath,
         const PhUsdReadOptions &options, Ph3dDecodeResult &out)
      : _stage(std::move(stage)), _filepath(std::move(filepath)), _out(out),
        // The pose the file opens in: its first frame when it has any.
        _time(_stage->HasAuthoredTimeCodeRange()
                  ? UsdTimeCode(_stage->GetStartTimeCode())
                  : UsdTimeCode::EarliestTime()),
        _materials(_filepath, _time, out) {
    _zUp = _stage->HasAuthoredMetadata(UsdGeomTokens->upAxis)
               ? UsdGeomGetStageUpAxis(_stage) == UsdGeomTokens->z
               : options.zUp;
    _scale = UsdGeomStageHasAuthoredMetersPerUnit(_stage)
                 ? UsdGeomGetStageMetersPerUnit(_stage)
                 : options.metersPerUnit;
  }

  void read() {
    for (const UsdPrim &prim : _stage->GetPseudoRoot().GetFilteredChildren(
             UsdTraverseInstanceProxies()))
      visit(prim, -1);
    for (Ph3dDecodePrimitive &primitive : _out.primitives)
      for (Ph3dDecodeVertex &vertex : primitive.mesh.vertices) {
        vertex.position = turned(vertex.position) * static_cast<float>(_scale);
        vertex.normal = turned(vertex.normal);
      }
    ph3dMirrorDepth(_out);
    std::string unread;
    for (const auto &[type, count] : _unread)
      unread +=
          (unread.empty() ? "" : ", ") + std::to_string(count) + " " + type;
    if (!unread.empty())
      PH_LOG_WARN("PhUsdReader: '{}' has what is not read: {}", _filepath,
                  unread);
  }

private:
  // Z up onto Y.
  PhVector3f turned(const PhVector3f &v) const {
    return _zUp ? PhVector3f(v.x(), v.z(), -v.y()) : v;
  }

  // Adds the prim and what is under it; false when none of it is a part of the
  // model.
  bool visit(const UsdPrim &prim, int parent) {
    if (prim.IsA<UsdShadeNodeGraph>() || prim.IsA<UsdShadeShader>() ||
        prim.IsA<UsdGeomSubset>())
      return false;
    if (const UsdGeomImageable imageable(prim); imageable) {
      TfToken visibility;
      imageable.GetVisibilityAttr().Get(&visibility, _time);
      const TfToken purpose = imageable.ComputePurpose();
      if (visibility == UsdGeomTokens->invisible ||
          purpose == UsdGeomTokens->guide || purpose == UsdGeomTokens->proxy)
        return false;
    }
    // Its children are what it would place, not placed themselves.
    if (prim.IsA<UsdGeomPointInstancer>()) {
      ++_unread["PointInstancer"];
      return false;
    }

    const int index = static_cast<int>(_out.nodes.size());
    Ph3dDecodeNode node;
    node.name = prim.GetName().GetString();
    node.parent = parent;
    const UsdGeomXformable xformable(prim);
    if (xformable)
      place(xformable, node);
    _out.nodes.push_back(std::move(node));

    if (PhUsdGeometry::reads(prim))
      _out.nodes[index].primitives = draw(prim);
    else if (prim.IsA<UsdGeomGprim>() || prim.IsA<UsdGeomCamera>() ||
             prim.HasAPI<UsdLuxLightAPI>() ||
             prim.GetTypeName() == TfToken("Skeleton"))
      ++_unread[prim.GetTypeName().GetString()];

    // A scope is there for what it holds.
    bool kept = static_cast<bool>(xformable);
    for (const UsdPrim &child :
         prim.GetFilteredChildren(UsdTraverseInstanceProxies()))
      kept |= visit(child, index);
    if (!kept)
      _out.nodes.pop_back();
    return kept;
  }

  void place(const UsdGeomXformable &xformable, Ph3dDecodeNode &node) const {
    GfMatrix4d matrix(1.0);
    bool resets = false;
    xformable.GetLocalTransformation(&matrix, &resets, _time);
    if (resets)
      node.parent = -1;
    // The stage's frame changed on both sides, C M C^-1: the unit is left in
    // the translation only. USD's vectors are rows.
    const auto axis = [&](int row) {
      return turned(PhVector3f(static_cast<float>(matrix[row][0]),
                               static_cast<float>(matrix[row][1]),
                               static_cast<float>(matrix[row][2])));
    };
    Eigen::Matrix3f linear;
    linear.col(0) = axis(0).toEigen();
    linear.col(1) = _zUp ? Eigen::Vector3f(axis(2).toEigen())
                         : Eigen::Vector3f(axis(1).toEigen());
    linear.col(2) = _zUp ? Eigen::Vector3f(-axis(1).toEigen())
                         : Eigen::Vector3f(axis(2).toEigen());
    node.position = axis(3) * static_cast<float>(_scale);

    Eigen::Vector3f scale = linear.colwise().norm();
    Eigen::Matrix3f axes = linear;
    for (int i = 0; i < 3; ++i)
      if (scale[i] > 0.0f)
        axes.col(i) /= scale[i];
    if (axes.determinant() < 0.0f) {
      scale.x() = -scale.x();
      axes.col(0) = -axes.col(0);
    }
    const Eigen::JacobiSVD<Eigen::Matrix3f> svd(axes, Eigen::ComputeFullU |
                                                          Eigen::ComputeFullV);
    Eigen::Matrix3f rotation = svd.matrixU() * svd.matrixV().transpose();
    if (rotation.determinant() < 0.0f) {
      // Only of a transform that flattens, whose lost axis is free.
      Eigen::Matrix3f u = svd.matrixU();
      u.col(2) = -u.col(2);
      rotation = u * svd.matrixV().transpose();
    }
    if (scale.cwiseAbs().minCoeff() > 0.0f && !axes.isApprox(rotation, 1e-3f))
      PH_LOG_WARN("PhUsdReader: '{}' in '{}' is sheared, which a node cannot "
                  "be; it is drawn unsheared",
                  xformable.GetPath().GetString(), _filepath);
    node.rotation = PhQuaternionf(Eigen::Quaternionf(rotation).normalized());
    node.scale = PhVector3f(scale);
  }

  // The primitives that draw a prim, one for each of its materials.
  std::vector<int> draw(const UsdPrim &prim) {
    std::vector<int> primitives;
    std::shared_ptr<PhUsdGeometry> geometry;
    const auto read = [&]() -> const PhUsdGeometry * {
      if (!geometry) {
        geometry = std::make_shared<PhUsdGeometry>(prim, _time);
        if (std::string error; !geometry->read(error)) {
          if (!error.empty())
            PH_LOG_WARN("PhUsdReader: '{}' in '{}' cannot be drawn: {}",
                        prim.GetPath().GetString(), _filepath, error);
          return nullptr;
        }
      }
      return geometry.get();
    };

    const std::vector<UsdGeomSubset> subsets =
        UsdShadeMaterialBindingAPI(prim).GetMaterialBindSubsets();
    std::vector<bool> taken;
    for (const UsdGeomSubset &subset : subsets) {
      VtIntArray faces;
      subset.GetIndicesAttr().Get(&faces, _time);
      if (faces.empty())
        continue;
      for (const int face : faces)
        if (face >= 0) {
          if (static_cast<size_t>(face) >= taken.size())
            taken.resize(static_cast<size_t>(face) + 1, false);
          taken[face] = true;
        }
      add(prim, subset.GetPrim(), &faces, read, primitives);
    }
    if (taken.empty()) {
      add(prim, prim, nullptr, read, primitives);
      return primitives;
    }
    // Whatever no subset took is the mesh's own.
    if (const PhUsdGeometry *whole = read()) {
      VtIntArray rest;
      for (size_t face = 0; face < whole->faceCount(); ++face)
        if (face >= taken.size() || !taken[face])
          rest.push_back(static_cast<int>(face));
      if (!rest.empty())
        add(prim, prim, &rest, read, primitives);
    }
    return primitives;
  }

  // One primitive: `part` is the prim itself or one of its subsets.
  template <typename Read>
  void add(const UsdPrim &prim, const UsdPrim &part, const VtIntArray *faces,
           const Read &read, std::vector<int> &primitives) {
    const UsdShadeMaterial material =
        UsdShadeMaterialBindingAPI(part).ComputeBoundMaterial(&_bindings,
                                                              &_collections);
    PhUsdSurface surface;
    if (material)
      surface = _materials.surfaceOf(material);
    else
      surface.colorSet = UsdGeomTokens->primvarsDisplayColor;

    // Drawn already by another instance, unless it differs in what an instance
    // may be given from outside: its material, its colour.
    const auto inPrototype = [](const UsdPrim &p) {
      return (p.IsInstanceProxy() ? p.GetPrimInPrototype() : p).GetPath();
    };
    std::string color;
    if (!surface.colorSet.IsEmpty())
      if (const auto primvar =
              UsdGeomPrimvarsAPI(prim).FindPrimvarWithInheritance(
                  surface.colorSet))
        color = inPrototype(primvar.GetAttr().GetPrim()).GetString();
    const auto same =
        std::tuple(inPrototype(part), surface.material, std::move(color));
    if (const auto found = _drawn.find(same); found != _drawn.end()) {
      if (found->second >= 0)
        primitives.push_back(found->second);
      return;
    }
    int &index = _drawn[same];
    index = -1;
    const PhUsdGeometry *geometry = read();
    if (!geometry)
      return;

    PhUsdLayout layout;
    layout.uvSet = surface.uvSet;
    layout.uv = surface.uv;
    layout.colorSet = surface.colorSet;
    if (!material)
      layout.opacitySet = UsdGeomTokens->primvarsDisplayOpacity;
    Ph3dDecodePrimitive primitive;
    primitive.mesh = geometry->part(layout, faces);
    if (primitive.mesh.vertices.empty())
      return;
    primitive.key = phUsdKey(part.GetPath());
    primitive.mesh.name = prim.GetName().GetString();
    if (part != prim)
      primitive.mesh.name += " " + part.GetName().GetString();

    bool doubleSided = false;
    UsdGeomGprim(prim).GetDoubleSidedAttr().Get(&doubleSided, _time);
    if (material) {
      primitive.material = surface.material;
      // The mesh says it in USD, the material in the engine.
      _out.materials[surface.material].doubleSided |= doubleSided;
    } else {
      Ph3dDecodeMaterial own;
      own.name = primitive.mesh.name;
      own.key = "default/" + primitive.key;
      own.doubleSided = doubleSided;
      for (const Ph3dDecodeVertex &vertex : primitive.mesh.vertices)
        own.transparent |= vertex.color.a < 1.0f;
      primitive.material = static_cast<int>(_out.materials.size());
      _out.materials.push_back(std::move(own));
    }
    index = static_cast<int>(_out.primitives.size());
    _out.primitives.push_back(std::move(primitive));
    primitives.push_back(index);
  }

  UsdStageRefPtr _stage;
  std::string _filepath;
  Ph3dDecodeResult &_out;
  UsdTimeCode _time;
  PhUsdMaterials _materials;
  bool _zUp = false;
  double _scale = 1.0;
  UsdShadeMaterialBindingAPI::BindingsCache _bindings;
  UsdShadeMaterialBindingAPI::CollectionQueryCache _collections;
  std::map<std::tuple<SdfPath, int, std::string>, int> _drawn;
  std::map<std::string, int> _unread; // by type
};

} // namespace

bool phUsdRead(const std::string &filepath, const PhUsdReadOptions &options,
               Ph3dDecodeResult &out) {
  const std::string path = PhFilePath::resolveString(filepath);
  const UsdStageRefPtr stage = UsdStage::Open(path);
  if (!stage) {
    PH_LOG_ERROR("PhUsdReader: cannot open '{}'", filepath);
    return false;
  }
  Reader(stage, path, options, out).read();
  return true;
}
