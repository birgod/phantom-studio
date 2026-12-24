#include "PhUsdReader.hpp"

#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"
#include "PhUsdAnimation.hpp"
#include "PhUsdFrame.hpp"
#include "PhUsdGeometry.hpp"
#include "PhUsdMaterials.hpp"
#include "PhUsdOptics.hpp"
#include "PhUsdSkeletons.hpp"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <Eigen/Core>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/gprim.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdGeom/mesh.h>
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
#include <pxr/usd/usdSkel/root.h>
#include <pxr/usd/usdSkel/skeleton.h>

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
        _materials(_filepath, _time, out),
        _frame(_stage->HasAuthoredMetadata(UsdGeomTokens->upAxis)
                   ? UsdGeomGetStageUpAxis(_stage) == UsdGeomTokens->z
                   : options.zUp,
               UsdGeomStageHasAuthoredMetersPerUnit(_stage)
                   ? UsdGeomGetStageMetersPerUnit(_stage)
                   : options.metersPerUnit),
        _skeletons(_filepath, _time, _frame, out) {}

  void read() {
    for (const UsdPrim &prim : _stage->GetPseudoRoot().GetFilteredChildren(
             UsdTraverseInstanceProxies()))
      visit(prim, -1);
    for (Ph3dDecodePrimitive &primitive : _out.primitives)
      for (Ph3dDecodeVertex &vertex : primitive.mesh.vertices) {
        vertex.position = _frame.place(GfVec3f(
            vertex.position.x(), vertex.position.y(), vertex.position.z()));
        vertex.normal = _frame.way(
            GfVec3f(vertex.normal.x(), vertex.normal.y(), vertex.normal.z()));
      }
    bindSkins();
    animate();
    ph3dMirrorDepth(_out);
    if (_skeletons.inbetweens() > 0)
      _unread["blend shape in between"] = _skeletons.inbetweens();
    std::string unread;
    for (const auto &[type, count] : _unread)
      unread +=
          (unread.empty() ? "" : ", ") + std::to_string(count) + " " + type;
    if (!unread.empty())
      PH_LOG_WARN("PhUsdReader: '{}' has what is not read: {}", _filepath,
                  unread);
  }

private:
  // Adds the prim and what is under it; false when none of it is a part of the
  // model.
  bool visit(const UsdPrim &prim, int parent) {
    if (prim.IsA<UsdShadeNodeGraph>() || prim.IsA<UsdShadeShader>() ||
        prim.IsA<UsdGeomSubset>())
      return false;
    const bool skeleton = prim.IsA<UsdSkelSkeleton>();
    if (const UsdGeomImageable imageable(prim); imageable && !skeleton) {
      TfToken visibility;
      imageable.GetVisibilityAttr().Get(&visibility, _time);
      if (imageable.GetVisibilityAttr().ValueMightBeTimeVarying())
        ++_unread["visibility that changes"];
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
    if (prim.IsA<UsdSkelRoot>() && !UsdSkelRoot::Find(prim.GetParent()))
      _skeletons.enter(prim);
    // A mesh that glows is a mesh.
    const bool drawn = PhUsdGeometry::reads(prim);
    const bool optics =
        prim.IsA<UsdGeomCamera>() || (prim.HasAPI<UsdLuxLightAPI>() && !drawn);

    const int index = static_cast<int>(_out.nodes.size());
    Ph3dDecodeNode node;
    node.name = prim.GetName().GetString();
    node.parent = parent;
    const UsdGeomXformable xformable(prim);
    if (xformable)
      place(xformable, node, optics);
    _out.nodes.push_back(std::move(node));
    _looks.resize(_out.nodes.size(), false);
    _looks[index] = optics;

    if (drawn)
      draw(prim, index);
    else if (skeleton)
      _skeletons.addSkeleton(prim, index);
    else if (optics ? !addOptics(prim, index) : prim.IsA<UsdGeomGprim>())
      ++_unread[prim.GetTypeName().GetString()];
    _looks.resize(_out.nodes.size(), false);

    // A scope is there for what it holds.
    bool kept = static_cast<bool>(xformable);
    for (const UsdPrim &child :
         prim.GetFilteredChildren(UsdTraverseInstanceProxies()))
      kept |= visit(child, index);
    if (!kept)
      _out.nodes.pop_back();
    return kept;
  }

  // A node's own transform out of its prim's.
  Eigen::Matrix4d localOf(const GfMatrix4d &matrix, bool looks,
                          bool parentLooks) const {
    Eigen::Matrix4d local = _frame.transform(matrix);
    if (looks)
      local = local * _frame.looking();
    if (parentLooks)
      local = _frame.looking().transpose() * local;
    return local;
  }

  // Puts the node where its prim is; `looks` of a camera or a light.
  void place(const UsdGeomXformable &xformable, Ph3dDecodeNode &node,
             bool looks) {
    Placed placed;
    placed.node = static_cast<int>(_out.nodes.size());
    placed.query = UsdGeomXformable::XformQuery(xformable);
    if (placed.query.GetResetXformStack())
      node.parent = -1;
    placed.looks = looks;
    placed.parentLooks = node.parent >= 0 && _looks[node.parent];
    GfMatrix4d matrix(1.0);
    placed.query.GetLocalTransformation(&matrix, _time);
    if (!put(localOf(matrix, looks, placed.parentLooks), node))
      PH_LOG_WARN("PhUsdReader: '{}' in '{}' is sheared, which a node cannot "
                  "be; it is drawn unsheared",
                  xformable.GetPath().GetString(), _filepath);
    if (placed.query.TransformMightBeTimeVarying())
      _placed.push_back(std::move(placed));
  }

  static bool put(const Eigen::Matrix4d &local, Ph3dDecodeNode &node) {
    PhUsdPose pose;
    const bool square = phUsdPose(local, pose);
    node.position = pose.position;
    node.rotation = pose.rotation;
    node.scale = pose.scale;
    return square;
  }

  // The camera or the light a prim is, on its node; false when it is neither or
  // nothing the engine has stands for it.
  bool addOptics(const UsdPrim &prim, int index) {
    const auto add = [&](auto &all, auto made, int Ph3dDecodeNode::*slot) {
      if (!made)
        return false;
      made->name = prim.GetName().GetString();
      made->key = phUsdKey(prim.GetPath());
      _out.nodes[index].*slot = static_cast<int>(all.size());
      all.push_back(std::move(*made));
      if (phUsdOpticsMove(prim))
        ++_unread[prim.GetTypeName().GetString() + " that changes"];
      return true;
    };
    if (prim.IsA<UsdGeomCamera>())
      return add(_out.cameras, phUsdCamera(prim, _time, _frame),
                 &Ph3dDecodeNode::camera);
    return add(_out.lights, phUsdLight(prim, _time, _frame),
               &Ph3dDecodeNode::light);
  }

  // Has every mesh that is bent follow its skeleton, once all are there.
  void bindSkins() {
    for (const Bent &bent : _bent) {
      if (!bent.bending.bends())
        continue;
      const SdfPath &path = bent.bending.skeleton;
      if (!_skeletons.find(path)) {
        // Under something that is not drawn: only its joints are wanted.
        const UsdPrim prim = _stage->GetPrimAtPath(path);
        Ph3dDecodeNode node;
        node.name = prim.GetName().GetString();
        put(_frame.transform(
                UsdGeomXformable(prim).ComputeLocalToWorldTransform(_time)),
            node);
        const int index = static_cast<int>(_out.nodes.size());
        _out.nodes.push_back(std::move(node));
        _skeletons.addSkeleton(prim, index);
      }
      _out.nodes[bent.node].skin = _skeletons.addSkin(bent.prim, bent.bending);
    }
  }

  void animate() {
    PhUsdAnimation animation(_stage);
    for (const Placed &placed : _placed) {
      std::vector<double> samples;
      placed.query.GetTimeSamples(&samples);
      // A turn said as angles does not go straight between its keys.
      const std::vector<double> times =
          animation.timesFor(std::move(samples), true);
      std::vector<PhUsdPose> poses;
      PhUsdPose pose;
      for (const double time : times) {
        GfMatrix4d matrix(1.0);
        placed.query.GetLocalTransformation(&matrix, time);
        phUsdPose(localOf(matrix, placed.looks, placed.parentLooks), pose);
        poses.push_back(pose);
      }
      animation.addPoses(placed.node, times, poses);
    }
    for (const auto &[path, skeleton] : _skeletons.all()) {
      if (!skeleton.query || !skeleton.query.GetAnimQuery())
        continue;
      std::vector<double> samples;
      skeleton.query.GetAnimQuery().GetJointTransformTimeSamples(&samples);
      const std::vector<double> times =
          animation.timesFor(std::move(samples), false);
      std::vector<std::vector<PhUsdPose>> joints(
          static_cast<size_t>(skeleton.count));
      for (const double time : times) {
        const std::vector<Eigen::Matrix4d> local =
            _skeletons.pose(skeleton, time);
        for (size_t i = 0; i < joints.size(); ++i) {
          PhUsdPose pose = joints[i].empty() ? PhUsdPose() : joints[i].back();
          phUsdPose(local[i], pose);
          joints[i].push_back(pose);
        }
      }
      for (size_t i = 0; i < joints.size(); ++i)
        animation.addPoses(skeleton.first + static_cast<int>(i), times,
                           joints[i]);
    }
    for (const Bent &bent : _bent) {
      const UsdSkelAnimQuery moves = _skeletons.animationOf(bent.bending);
      if (bent.bending.shapes.empty() || !moves)
        continue;
      std::vector<double> samples;
      moves.GetBlendShapeWeightTimeSamples(&samples);
      const std::vector<double> times =
          animation.timesFor(std::move(samples), false);
      std::vector<float> weights;
      for (const double time : times) {
        std::vector<float> at = _skeletons.weights(bent.bending, time);
        at.resize(bent.bending.shapes.size(), 0.0f);
        weights.insert(weights.end(), at.begin(), at.end());
      }
      animation.addWeights(bent.node, times, std::move(weights));
    }
    animation.finish(PhFilePath::toUtf8(PhFilePath::fromUtf8(_filepath).stem()),
                     _out);
  }

  // The primitives that draw a prim, one for each of its materials.
  void draw(const UsdPrim &prim, int index) {
    std::vector<int> primitives;
    std::unique_ptr<PhUsdGeometry> geometry;
    bool tried = false;
    const auto read = [&]() -> const PhUsdGeometry * {
      if (!tried) {
        tried = true;
        geometry = std::make_unique<PhUsdGeometry>(prim, _time);
        if (std::string error; !geometry->read(error)) {
          if (!error.empty())
            PH_LOG_WARN("PhUsdReader: '{}' in '{}' cannot be drawn: {}",
                        prim.GetPath().GetString(), _filepath, error);
          geometry.reset();
        }
      }
      return geometry.get();
    };
    std::optional<PhUsdBending> bending;
    if (const PhUsdGeometry *whole =
            _skeletons.mayBend(prim) ? read() : nullptr)
      bending = _skeletons.bendingOf(prim, whole->pointCount());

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
      add(prim, subset.GetPrim(), &faces, read, bending, primitives);
    }
    // Whatever no subset took is the mesh's own.
    if (taken.empty()) {
      add(prim, prim, nullptr, read, bending, primitives);
    } else if (const PhUsdGeometry *whole = read()) {
      VtIntArray rest;
      for (size_t face = 0; face < whole->faceCount(); ++face)
        if (face >= taken.size() || !taken[face])
          rest.push_back(static_cast<int>(face));
      if (!rest.empty())
        add(prim, prim, &rest, read, bending, primitives);
    }
    if (UsdGeomMesh(prim).GetPointsAttr().ValueMightBeTimeVarying())
      ++_unread["Mesh whose points move"];
    if (bending && !primitives.empty())
      _bent.push_back({index, prim, std::move(*bending)});
    _out.nodes[index].primitives = std::move(primitives);
  }

  // One primitive: `part` is the prim itself or one of its subsets.
  template <typename Read>
  void add(const UsdPrim &prim, const UsdPrim &part, const VtIntArray *faces,
           const Read &read, const std::optional<PhUsdBending> &bending,
           std::vector<int> &primitives) {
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
    std::string follows;
    if (bending && bending->bends())
      follows =
          inPrototype(
              bending->skinning->GetJointIndicesPrimvar().GetAttr().GetPrim())
              .GetString();
    const auto same = std::tuple(inPrototype(part), surface.material,
                                 std::move(color), std::move(follows));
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
    std::vector<uint32_t> points;
    primitive.mesh = geometry->part(layout, faces, bending ? &points : nullptr);
    if (primitive.mesh.vertices.empty())
      return;
    if (bending)
      bending->bend(primitive.mesh, points);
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
  PhUsdFrame _frame;
  PhUsdSkeletons _skeletons;
  std::vector<bool> _looks; // of each node: it is a camera or a light

  struct Placed {
    int node = -1;
    UsdGeomXformable::XformQuery query;
    bool looks = false;
    bool parentLooks = false;
  };
  std::vector<Placed> _placed; // those that move

  struct Bent {
    int node = -1;
    UsdPrim prim;
    PhUsdBending bending;
  };
  std::vector<Bent> _bent;
  UsdShadeMaterialBindingAPI::BindingsCache _bindings;
  UsdShadeMaterialBindingAPI::CollectionQueryCache _collections;
  std::map<std::tuple<SdfPath, int, std::string, std::string>, int> _drawn;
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
