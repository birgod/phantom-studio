#include "PhUsdReader.hpp"

#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"
#include "PhUsdAnimation.hpp"
#include "PhUsdFrame.hpp"
#include "PhUsdGeometry.hpp"
#include "PhUsdMaterials.hpp"
#include "PhUsdMotion.hpp"
#include "PhUsdOptics.hpp"
#include "PhUsdPhysics.hpp"
#include "PhUsdScatter.hpp"
#include "PhUsdSkeletons.hpp"
#include "PhUsdVariants.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <Eigen/Core>
#include <Eigen/LU>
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
#include <pxr/usd/usdSkel/bindingAPI.h>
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
        _materials(_filepath, _time, metresOf(_stage, options), out),
        _frame(_stage->HasAuthoredMetadata(UsdGeomTokens->upAxis)
                   ? UsdGeomGetStageUpAxis(_stage) == UsdGeomTokens->z
                   : options.zUp,
               metresOf(_stage, options)),
        _skeletons(_filepath, _time, _frame, out), _animation(_stage) {}

  void read() {
    for (const UsdPrim &prim : _stage->GetPseudoRoot().GetFilteredChildren(
             UsdTraverseInstanceProxies()))
      visit(prim, -1);
    phUsdReadPhysics({_stage, _filepath, _time, _frame,
                      [this](const UsdPrim &prim) { return nodeOf(prim); },
                      [this](const UsdPrim &prim) { return meshOf(prim); }},
                     _out, _unread);
    _looks.resize(_out.nodes.size(), false);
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

  // What moves by itself, once all is read; null when nothing does.
  std::shared_ptr<const PhUsdMotion>
  motion(PhUsdMotion::File root, std::filesystem::file_time_type opened) {
    if (_moving.empty())
      return nullptr;
    std::map<std::string, PhUsdMovingPart> parts;
    for (Moving &moving : _moving)
      parts.emplace(_out.primitives[moving.primitive].key,
                    std::move(moving.part));
    return std::make_shared<const PhUsdMotion>(_stage, _frame, std::move(parts),
                                               std::move(root), opened);
  }

private:
  static double metresOf(const UsdStageRefPtr &stage,
                         const PhUsdReadOptions &options) {
    return UsdGeomStageHasAuthoredMetersPerUnit(stage)
               ? UsdGeomGetStageMetersPerUnit(stage)
               : options.metersPerUnit;
  }
  static bool isPart(const UsdPrim &prim) {
    return !prim.IsA<UsdShadeNodeGraph>() && !prim.IsA<UsdShadeShader>() &&
           !prim.IsA<UsdGeomSubset>();
  }

  bool isShown(const UsdPrim &prim) {
    const UsdGeomImageable imageable(prim);
    if (!imageable)
      return true;
    TfToken visibility;
    imageable.GetVisibilityAttr().Get(&visibility, _time);
    if (imageable.GetVisibilityAttr().ValueMightBeTimeVarying())
      ++_unread["visibility that changes"];
    const TfToken purpose = imageable.ComputePurpose();
    return visibility != UsdGeomTokens->invisible &&
           purpose != UsdGeomTokens->guide && purpose != UsdGeomTokens->proxy;
  }

  // Adds what an instancer puts about under the node `index`: `at` is where the
  // instancer is in each of `outer`, which are in the node's space.
  void scatter(const UsdPrim &prim, int index, const GfMatrix4d &at,
               const PhUsdSpread &outer) {
    // Deeper than this, one of them is inside itself.
    constexpr int kDeepest = 8;
    if (_nested == kDeepest) {
      ++_unread["PointInstancer in too many others"];
      return;
    }
    ++_nested;
    if (phUsdScatterMoves(prim))
      ++_unread["PointInstancer that moves"];
    for (const PhUsdScattered &each : phUsdScatter(prim, _time)) {
      PhUsdSpread spread;
      if (!phUsdNest(each.spread, at, outer, spread))
        PH_LOG_WARN("PhUsdReader: '{}' in '{}' puts {} times {} copies about, "
                    "of which the first {} are read",
                    prim.GetPath().GetString(), _filepath, outer.places.size(),
                    each.spread.places.size(), spread.places.size());
      Copied copied{std::move(spread), {}};
      copy(each.prototype, index, localOf(each.prototype), copied);
    }
    --_nested;
  }

  struct Copied {
    PhUsdSpread spread;
    // The lists made of it, by where in a copy what stands there is.
    struct Made {
      GfMatrix4d at;
      bool colored = false;
      size_t sheared = 0;
      Ph3dDecodeCopies upright;
      Ph3dDecodeCopies mirrored;
      int uprightIndex = -1; // in the result, once a node has it
      int mirroredIndex = -1;
    };
    std::vector<Made> made;
  };

  GfMatrix4d localOf(const UsdPrim &prim) {
    GfMatrix4d local(1.0);
    if (const UsdGeomXformable xformable(prim); xformable) {
      const UsdGeomXformable::XformQuery query(xformable);
      query.GetLocalTransformation(&local, _time);
      if (query.TransformMightBeTimeVarying())
        ++_unread["moving part of a PointInstancer"];
    }
    return local;
  }

  // Adds the prim, which stands at `at` in each copy, and what is under it, as
  // a node under `index` for each that is drawn.
  void copy(const UsdPrim &prim, int index, const GfMatrix4d &at,
            Copied &copied) {
    if (!isPart(prim) || !isShown(prim))
      return;
    if (prim.IsA<UsdGeomPointInstancer>()) {
      scatter(prim, index, at, copied.spread);
      return;
    }
    if (PhUsdGeometry::reads(prim)) {
      const int node = static_cast<int>(_out.nodes.size());
      Ph3dDecodeNode drawn;
      drawn.name = prim.GetName().GetString();
      drawn.parent = index;
      _out.nodes.push_back(std::move(drawn));
      draw(prim, node, false);
      if (UsdSkelBindingAPI(prim).GetJointIndicesPrimvar())
        ++_unread["bent mesh of a PointInstancer"];
      if (_out.nodes[node].primitives.empty())
        _out.nodes.pop_back();
      else
        spread(prim, node, at, copied);
    } else if (prim.IsA<UsdGeomGprim>() || prim.IsA<UsdGeomCamera>() ||
               prim.HasAPI<UsdLuxLightAPI>()) {
      ++_unread[prim.GetTypeName().GetString() + " of a PointInstancer"];
    }
    for (const UsdPrim &child :
         prim.GetFilteredChildren(UsdTraverseInstanceProxies()))
      copy(child, index, localOf(child) * at, copied);
  }

  // Where what stands at `at` in each copy is; the list stays where it is.
  size_t placesOf(const GfMatrix4d &at, bool colored, Copied &copied) {
    for (size_t i = 0; i < copied.made.size(); ++i)
      if (copied.made[i].at == at && copied.made[i].colored == colored)
        return i;
    Copied::Made made;
    made.at = at;
    made.colored = colored;
    for (size_t i = 0; i < copied.spread.places.size(); ++i) {
      Eigen::Matrix4d place = _frame.transform(at * copied.spread.places[i]);
      const bool turned = place.topLeftCorner<3, 3>().determinant() < 0.0;
      if (turned)
        place.col(0) = -place.col(0);
      Ph3dPose pose;
      if (!ph3dPose(place, pose))
        ++made.sheared;
      Ph3dDecodeCopies &to = turned ? made.mirrored : made.upright;
      to.positions.push_back(pose.position);
      to.rotations.push_back(pose.rotation);
      to.scales.push_back(pose.scale);
      if (colored) {
        const GfVec3f &color = copied.spread.colors[i];
        const auto seen = [](float light) {
          return std::pow(std::max(light, 0.0f), 1.0f / 2.2f);
        };
        to.colors.emplace_back(seen(color[0]), seen(color[1]), seen(color[2]),
                               1.0f);
      }
    }
    copied.made.push_back(std::move(made));
    return copied.made.size() - 1;
  }

  // Has the node draw its primitives wherever a copy stands.
  void spread(const UsdPrim &prim, int node, const GfMatrix4d &at,
              Copied &copied) {
    // The colour of each is that of what has none, or asks for it.
    const std::vector<int> primitives = _out.nodes[node].primitives;
    const bool plain = std::ranges::all_of(primitives, [&](int primitive) {
      return _takesColor.contains(_out.primitives[primitive].material);
    });
    const UsdGeomPrimvar own =
        UsdGeomPrimvarsAPI(prim).FindPrimvarWithInheritance(
            UsdGeomTokens->primvarsDisplayColor);
    const bool colored = !copied.spread.colors.empty() && plain &&
                         !(own && own.HasAuthoredValue());

    // A copy is moved, turned and sized, and no more. Where a part that is
    // turned in it would be sheared by that, its mesh is made as it stands
    // there, and copied with the whole.
    const GfMatrix4d none(1.0);
    size_t which = placesOf(at, colored, copied);
    bool stands = false;
    if (copied.made[which].sheared > 0 && at != none)
      if (const size_t whole = placesOf(none, colored, copied);
          copied.made[whole].sheared < copied.made[which].sheared) {
        which = whole;
        stands = true;
      }
    Copied::Made &made = copied.made[which];
    if (made.sheared > 0)
      PH_LOG_WARN("PhUsdReader: {} copies of '{}' in '{}' are sheared, which "
                  "a copy cannot be; they are drawn unsheared",
                  made.sheared, prim.GetPath().GetString(), _filepath);

    const auto draws = [&](int to, Ph3dDecodeCopies &copies, int &index,
                           const std::string &suffix, const GfMatrix4d &by) {
      if (index < 0) {
        copies.name = prim.GetName().GetString() + suffix;
        copies.key = phUsdKey(prim.GetPath()) + suffix;
        index = static_cast<int>(_out.copies.size());
        _out.copies.push_back(std::move(copies));
      }
      _out.nodes[to].copies = index;
      _out.nodes[to].primitives.clear();
      for (const int primitive : primitives)
        _out.nodes[to].primitives.push_back(
            by == none ? primitive : bakedOf(primitive, by, suffix));
    };
    const GfMatrix4d inside = stands ? at : none;
    const bool upright =
        made.uprightIndex >= 0 || !made.upright.positions.empty();
    const bool mirrored =
        made.mirroredIndex >= 0 || !made.mirrored.positions.empty();
    if (upright)
      draws(node, made.upright, made.uprightIndex, "", inside);
    if (!mirrored)
      return;
    int turned = node;
    if (upright) {
      Ph3dDecodeNode beside = _out.nodes[node];
      beside.name += " mirrored";
      turned = static_cast<int>(_out.nodes.size());
      _out.nodes.push_back(std::move(beside));
    }
    // The engine's copies are not mirrored; their mesh is.
    draws(turned, made.mirrored, made.mirroredIndex, ".mirrored",
          inside * GfMatrix4d().SetScale(GfVec3d(-1.0, 1.0, 1.0)));
  }

  // The primitive as this moves it, which is still in the stage's space.
  int bakedOf(int primitive, const GfMatrix4d &by, const std::string &suffix) {
    for (const Baked &baked : _baked[primitive])
      if (baked.by == by)
        return baked.primitive;
    Ph3dDecodePrimitive other = _out.primitives[primitive];
    other.key += suffix.empty() ? ".placed" : suffix;
    const GfMatrix4d normals = by.GetInverse().GetTranspose();
    for (Ph3dDecodeVertex &vertex : other.mesh.vertices) {
      const GfVec3d point = by.Transform(GfVec3d(
          vertex.position.x(), vertex.position.y(), vertex.position.z()));
      vertex.position =
          PhVector3f(static_cast<float>(point[0]), static_cast<float>(point[1]),
                     static_cast<float>(point[2]));
      const GfVec3d normal =
          normals
              .TransformDir(GfVec3d(vertex.normal.x(), vertex.normal.y(),
                                    vertex.normal.z()))
              .GetNormalized();
      vertex.normal = PhVector3f(static_cast<float>(normal[0]),
                                 static_cast<float>(normal[1]),
                                 static_cast<float>(normal[2]));
    }
    // Copies bend no more than they mirror.
    other.mesh.morphTargets.clear();
    if (by.GetDeterminant3() < 0.0)
      ph3dRewind(other.mesh);
    const int index = static_cast<int>(_out.primitives.size());
    _out.primitives.push_back(std::move(other));
    _baked[primitive].push_back({by, index});
    return index;
  }

  // Adds the prim and what is under it; false when none of it is a part of the
  // model.
  bool visit(const UsdPrim &prim, int parent) {
    const bool skeleton = prim.IsA<UsdSkelSkeleton>();
    if (!isPart(prim) || (!skeleton && !isShown(prim)))
      return false;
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
    _nodes[prim.GetPath()] = index;

    // What is under it is what it puts about, and is not there itself.
    if (prim.IsA<UsdGeomPointInstancer>()) {
      scatter(prim, index, GfMatrix4d(1.0), {{GfMatrix4d(1.0)}, {}});
      _looks.resize(_out.nodes.size(), false);
      return true;
    }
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
    if (!kept) {
      _out.nodes.pop_back();
      _nodes.erase(prim.GetPath());
    }
    return kept;
  }

  // The node a prim is; of one that is not drawn, one made for it, which is
  // where it is.
  int nodeOf(const UsdPrim &prim) {
    if (!prim || prim.IsPseudoRoot())
      return -1;
    if (const auto found = _nodes.find(prim.GetPath()); found != _nodes.end())
      return found->second;
    Ph3dDecodeNode node;
    node.name = prim.GetName().GetString();
    node.parent = nodeOf(prim.GetParent());
    _looks.resize(_out.nodes.size(), false);
    if (const UsdGeomXformable xformable(prim); xformable)
      place(xformable, node, false);
    const int index = static_cast<int>(_out.nodes.size());
    _out.nodes.push_back(std::move(node));
    _looks.resize(_out.nodes.size(), false);
    _nodes[prim.GetPath()] = index;
    return index;
  }

  // The primitive that has all the prim's faces: the one that is drawn, or one
  // that nothing draws.
  int meshOf(const UsdPrim &prim) {
    if (const auto node = _nodes.find(prim.GetPath()); node != _nodes.end())
      if (const std::vector<int> &drawn = _out.nodes[node->second].primitives;
          drawn.size() == 1 && _out.nodes[node->second].copies < 0 &&
          !_out.primitives[drawn[0]].mesh.vertices.empty() &&
          UsdShadeMaterialBindingAPI(prim).GetMaterialBindSubsets().empty())
        return drawn[0];
    const auto [at, fresh] = _whole.emplace(
        prim.IsInstanceProxy() ? prim.GetPrimInPrototype().GetPath()
                               : prim.GetPath(),
        -1);
    if (!fresh)
      return at->second;
    if (!PhUsdGeometry::reads(prim))
      return -1;
    PhUsdGeometry geometry(prim, _time);
    if (std::string error; !geometry.read(error)) {
      if (!error.empty())
        PH_LOG_WARN("PhUsdReader: '{}' in '{}' has no faces to collide: {}",
                    prim.GetPath().GetString(), _filepath, error);
      return -1;
    }
    Ph3dDecodePrimitive whole;
    whole.mesh = geometry.part({});
    if (whole.mesh.vertices.empty())
      return -1;
    whole.mesh.name = prim.GetName().GetString() + " collision";
    whole.key = phUsdKey(prim.GetPath()) + ".collision";
    at->second = static_cast<int>(_out.primitives.size());
    _out.primitives.push_back(std::move(whole));
    return at->second;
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
    Ph3dPose pose;
    const bool square = ph3dPose(local, pose);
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
    if (prim.IsA<UsdGeomCamera>()) {
      if (!add(_out.cameras, phUsdCamera(prim, _time, _frame),
               &Ph3dDecodeNode::camera))
        return false;
      zoom(prim, index);
      return true;
    }
    return add(_out.lights, phUsdLight(prim, _time, _frame),
               &Ph3dDecodeNode::light);
  }

  void zoom(const UsdPrim &prim, int node) {
    const std::vector<double> times =
        _animation.timesFor(phUsdLensSamples(prim), true);
    std::vector<float> views;
    for (const double time : times) {
      const auto camera = phUsdCamera(prim, time, _frame);
      if (!camera)
        return;
      views.push_back(camera->fieldOfView);
    }
    if (!views.empty())
      _animation.clip.add(node, Ph3dDecodeChannel::Property::FieldOfView, times,
                          std::move(views));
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
    for (const Placed &placed : _placed) {
      std::vector<double> samples;
      placed.query.GetTimeSamples(&samples);
      // A turn said as angles does not go straight between its keys.
      const std::vector<double> times =
          _animation.timesFor(std::move(samples), true);
      std::vector<Ph3dPose> poses;
      Ph3dPose pose;
      for (const double time : times) {
        GfMatrix4d matrix(1.0);
        placed.query.GetLocalTransformation(&matrix, time);
        ph3dPose(localOf(matrix, placed.looks, placed.parentLooks), pose);
        poses.push_back(pose);
      }
      _animation.clip.addPoses(placed.node, times, poses);
    }
    for (const auto &[path, skeleton] : _skeletons.all()) {
      if (!skeleton.query || !skeleton.query.GetAnimQuery())
        continue;
      std::vector<double> samples;
      skeleton.query.GetAnimQuery().GetJointTransformTimeSamples(&samples);
      const std::vector<double> times =
          _animation.timesFor(std::move(samples), false);
      std::vector<std::vector<Ph3dPose>> joints(
          static_cast<size_t>(skeleton.count));
      for (const double time : times) {
        const std::vector<Eigen::Matrix4d> local =
            _skeletons.pose(skeleton, time);
        for (size_t i = 0; i < joints.size(); ++i) {
          Ph3dPose pose = joints[i].empty() ? Ph3dPose() : joints[i].back();
          ph3dPose(local[i], pose);
          joints[i].push_back(pose);
        }
      }
      for (size_t i = 0; i < joints.size(); ++i)
        _animation.clip.addPoses(skeleton.first + static_cast<int>(i), times,
                                 joints[i]);
    }
    for (const Bent &bent : _bent) {
      const UsdSkelAnimQuery moves = _skeletons.animationOf(bent.bending);
      if (bent.bending.shapes.empty() || !moves)
        continue;
      std::vector<double> samples;
      moves.GetBlendShapeWeightTimeSamples(&samples);
      const std::vector<double> times =
          _animation.timesFor(std::move(samples), false);
      std::vector<float> weights;
      for (const double time : times) {
        std::vector<float> at = _skeletons.weights(bent.bending, time);
        at.resize(bent.bending.shapes.size(), 0.0f);
        weights.insert(weights.end(), at.begin(), at.end());
      }
      _animation.clip.add(bent.node, Ph3dDecodeChannel::Property::Weights,
                          times, std::move(weights));
    }
    for (const Moving &moving : _moving)
      _animation.startBy(moving.part.times().front());
    for (const Moving &moving : _moving)
      for (const double time : moving.part.times())
        _out.primitives[moving.primitive].moves.push_back(
            _animation.secondsAt(time));
    _animation.finish(
        PhFilePath::toUtf8(PhFilePath::fromUtf8(_filepath).stem()), _out);
  }

  // The primitives that draw a prim, one for each of its materials. Not one
  // that `bends` stays as it was made.
  void draw(const UsdPrim &prim, int index, bool bends = true) {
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
            bends && _skeletons.mayBend(prim) ? read() : nullptr)
      bending = _skeletons.bendingOf(prim, whole->pointCount());

    const bool moves = bends && !bending;
    if (bending && UsdGeomMesh(prim).GetPointsAttr().ValueMightBeTimeVarying())
      ++_unread["bent Mesh whose points move by themselves"];

    const std::vector<UsdGeomSubset> subsets =
        UsdShadeMaterialBindingAPI(prim).GetMaterialBindSubsets();
    std::vector<bool> taken;
    for (const UsdGeomSubset &subset : subsets) {
      VtIntArray faces;
      subset.GetIndicesAttr().Get(&faces, _time);
      if (faces.empty() &&
          !(moves && PhUsdMovingPart::comesAndGoes(prim, subset.GetPrim())))
        continue;
      for (const int face : faces)
        if (face >= 0) {
          if (static_cast<size_t>(face) >= taken.size())
            taken.resize(static_cast<size_t>(face) + 1, false);
          taken[face] = true;
        }
      add(prim, subset.GetPrim(), &faces, read, bending, moves, primitives);
    }
    // Whatever no subset took is the mesh's own.
    if (taken.empty()) {
      add(prim, prim, nullptr, read, bending, moves, primitives);
    } else {
      VtIntArray rest;
      if (const PhUsdGeometry *whole = read())
        for (size_t face = 0; face < whole->faceCount(); ++face)
          if (face >= taken.size() || !taken[face])
            rest.push_back(static_cast<int>(face));
      if (!rest.empty() || (moves && PhUsdMovingPart::comesAndGoes(prim, prim)))
        add(prim, prim, &rest, read, bending, moves, primitives);
    }
    if (bending && !primitives.empty())
      _bent.push_back({index, prim, std::move(*bending)});
    _out.nodes[index].primitives = std::move(primitives);
  }

  // One primitive: `part` is the prim itself or one of its subsets, and
  // `faces` what it has of them in the first frame. Not one that `moves` stays
  // as it is there.
  template <typename Read>
  void add(const UsdPrim &prim, const UsdPrim &part, const VtIntArray *faces,
           const Read &read, const std::optional<PhUsdBending> &bending,
           bool moves, std::vector<int> &primitives) {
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
    if (const auto found = _drawn.find(same);
        found != _drawn.end() && !(moves && _stopped.contains(found->second))) {
      if (found->second >= 0)
        primitives.push_back(moves ? found->second : stillOf(found->second));
      return;
    }
    int &index = _drawn[same];
    index = -1;
    PhUsdLayout layout;
    layout.uv = surface.uv;
    layout.secondUv = surface.secondUv;
    layout.colorSet = surface.colorSet;
    if (!material)
      layout.opacitySet = UsdGeomTokens->primvarsDisplayOpacity;
    Ph3dDecodePrimitive primitive;
    primitive.key = phUsdKey(part.GetPath());
    bool isStopped = false;
    std::optional<PhUsdMovingPart> moving;
    if (!bending) {
      moving.emplace(prim, part, layout);
      std::vector<double> times = _animation.timesFor(moving->samples(), false);
      isStopped = !moves && times.size() > 1;
      if (!moves || times.size() < 2) {
        moving.reset();
      } else if (std::string error;
                 !moving->begin(std::move(times), primitive.mesh, error)) {
        PH_LOG_WARN("PhUsdReader: '{}' in '{}' cannot be drawn: {}",
                    prim.GetPath().GetString(), _filepath, error);
        return;
      }
    }
    if (!moving) {
      const PhUsdGeometry *geometry = read();
      if (!geometry)
        return;
      std::vector<uint32_t> points;
      primitive.mesh =
          geometry->part(layout, faces, bending ? &points : nullptr);
      if (primitive.mesh.vertices.empty())
        return;
      if (bending)
        bending->bend(primitive.mesh, points);
    }
    if (isStopped) {
      ++_unread["Mesh of a PointInstancer whose points move"];
      primitive.key += kStill;
    }
    primitive.mesh.name = prim.GetName().GetString();
    if (part != prim)
      primitive.mesh.name += " " + part.GetName().GetString();

    bool doubleSided = false;
    UsdGeomGprim(prim).GetDoubleSidedAttr().Get(&doubleSided, _time);
    if (material) {
      primitive.material = surface.material;
      // A shader's name for it has no namespace.
      if (surface.colorSet == "displayColor")
        _takesColor.insert(surface.material);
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
      _takesColor.insert(primitive.material);
      _out.materials.push_back(std::move(own));
    }
    index = static_cast<int>(_out.primitives.size());
    _out.primitives.push_back(std::move(primitive));
    primitives.push_back(index);
    if (moving) {
      _moving.push_back({index, std::move(*moving)});
      _goes.insert(index);
    }
    if (isStopped)
      _stopped.insert(index);
  }

  // The primitive for where nothing moves by itself: another, as it is in the
  // first frame, of one that does.
  int stillOf(int primitive) {
    if (!_goes.contains(primitive))
      return primitive;
    const auto [at, fresh] =
        _still.emplace(primitive, static_cast<int>(_out.primitives.size()));
    if (fresh) {
      ++_unread["Mesh of a PointInstancer whose points move"];
      Ph3dDecodePrimitive still = _out.primitives[primitive];
      still.key += kStill;
      _out.primitives.push_back(std::move(still));
    }
    return at->second;
  }

  UsdStageRefPtr _stage;
  std::string _filepath;
  Ph3dDecodeResult &_out;
  UsdTimeCode _time;
  PhUsdMaterials _materials;
  PhUsdFrame _frame;
  PhUsdSkeletons _skeletons;
  std::set<int> _takesColor; // the materials whose colour is displayColor
  std::map<SdfPath, int> _nodes;
  std::map<SdfPath, int> _whole; // the primitives nothing draws
  std::vector<bool> _looks;      // of each node: it is a camera or a light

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

  static constexpr const char *kStill = ".still";
  struct Moving {
    int primitive = -1;
    PhUsdMovingPart part;
  };
  std::vector<Moving> _moving;
  std::set<int> _goes; // their primitives
  // Those that would move, were they not put about.
  std::set<int> _stopped;
  std::map<int, int> _still; // by the one that moves
  PhUsdAnimation _animation;
  UsdShadeMaterialBindingAPI::BindingsCache _bindings;
  UsdShadeMaterialBindingAPI::CollectionQueryCache _collections;
  std::map<std::tuple<SdfPath, int, std::string, std::string>, int> _drawn;
  int _nested = 0; // how many instancers what is read now is in
  struct Baked {
    GfMatrix4d by;
    int primitive = -1;
  };
  std::map<int, std::vector<Baked>> _baked; // by the primitive it is of
  std::map<std::string, int> _unread;       // by type
};

} // namespace

bool phUsdRead(const std::string &filepath, const PhUsdReadOptions &options,
               Ph3dDecodeResult &out,
               std::shared_ptr<const PhUsdMotion> *motion) {
  const std::string path = PhFilePath::resolveString(filepath);
  const auto opened = std::filesystem::file_time_type::clock::now();
  PhUsdMotion::File root = PhUsdMotion::fileAt(PhFilePath::fromUtf8(path));
  const UsdStageRefPtr stage = UsdStage::Open(path);
  if (!stage) {
    PH_LOG_ERROR("PhUsdReader: cannot open '{}'", filepath);
    return false;
  }
  out.variantSets = phUsdTakeVariants(stage, options.variants);
  Reader reader(stage, path, options, out);
  reader.read();
  if (motion)
    *motion = reader.motion(std::move(root), opened);
  return true;
}
