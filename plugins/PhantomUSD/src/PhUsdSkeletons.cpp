#include "PhUsdSkeletons.hpp"

#include "codec/3d/Ph3dClip.hpp"
#include "core/PhLog.hpp"
#include "PhUsdMaterials.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include <Eigen/LU>
#include <pxr/usd/usd/primFlags.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdSkel/animQuery.h>
#include <pxr/usd/usdSkel/binding.h>
#include <pxr/usd/usdSkel/bindingAPI.h>
#include <pxr/usd/usdSkel/blendShape.h>
#include <pxr/usd/usdSkel/inbetweenShape.h>
#include <pxr/usd/usdSkel/root.h>
#include <pxr/usd/usdSkel/skeleton.h>
#include <pxr/usd/usdSkel/tokens.h>
#include <pxr/usd/usdSkel/topology.h>

using namespace pxr;

void PhUsdBending::bend(Ph3dDecodeMesh &mesh,
                        const std::vector<uint32_t> &points) const {
  const size_t count = mesh.vertices.size();
  if (bends()) {
    mesh.joints.reserve(count);
    mesh.weights.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      const size_t point = joints.size() == 1 ? 0 : points[i];
      mesh.joints.push_back(joints[point]);
      mesh.weights.push_back(weights[point]);
    }
  }
  for (const Shape &shape : shapes) {
    Ph3dDecodeMesh::MorphTarget target;
    target.name = shape.name.GetString();
    target.weight = shape.weight;
    target.positions.reserve(count);
    for (size_t i = 0; i < count; ++i)
      target.positions.push_back(shape.positions[points[i]]);
    if (!shape.normals.empty()) {
      target.normals.reserve(count);
      for (size_t i = 0; i < count; ++i)
        target.normals.push_back(shape.normals[points[i]]);
    }
    mesh.morphTargets.push_back(std::move(target));
  }
}

void PhUsdSkeletons::enter(const UsdPrim &prim) {
  const UsdSkelRoot root(prim);
  const auto within = UsdTraverseInstanceProxies();
  if (!_cache.Populate(root, within))
    return;
  std::vector<UsdSkelBinding> bindings;
  _cache.ComputeSkelBindings(root, &bindings, within);
  for (const UsdSkelBinding &binding : bindings)
    for (const UsdSkelSkinningQuery &skinning : binding.GetSkinningTargets())
      _bound[skinning.GetPrim().GetPath()] = {
          binding.GetSkeleton().GetPrim().GetPath(), skinning};
}

bool PhUsdSkeletons::mayBend(const UsdPrim &prim) const {
  return _bound.contains(prim.GetPath()) || prim.HasAPI<UsdSkelBindingAPI>();
}

std::optional<PhUsdBending> PhUsdSkeletons::bendingOf(const UsdPrim &prim,
                                                      size_t points) {
  PhUsdBending bending;
  if (const auto found = _bound.find(prim.GetPath()); found != _bound.end()) {
    bending.skeleton = found->second.skeleton;
    bending.skinning = found->second.skinning;
    if (found->second.skinning.HasJointInfluences())
      readJoints(prim, found->second, points, bending);
  }
  if (points > 0 && prim.HasAPI<UsdSkelBindingAPI>())
    readShapes(prim, points, bending);
  if (!bending.bends() && bending.shapes.empty())
    return std::nullopt;
  return bending;
}

void PhUsdSkeletons::readJoints(const UsdPrim &prim, const Bound &bound,
                                size_t points, PhUsdBending &out) const {
  const UsdSkelSkinningQuery &skinning = bound.skinning;
  VtIntArray indices;
  VtFloatArray weights;
  const bool whole = skinning.IsRigidlyDeformed();
  const bool read =
      whole ? skinning.ComputeJointInfluences(&indices, &weights, _time)
            : points > 0 && skinning.ComputeVaryingJointInfluences(
                                points, &indices, &weights, _time);
  const auto each =
      static_cast<size_t>(std::max(skinning.GetNumInfluencesPerComponent(), 1));
  const size_t count = whole ? 1 : points;
  if (!read || indices.size() < count * each || weights.size() < count * each) {
    PH_LOG_WARN("PhUsdSkeletons: '{}' in '{}' does not say which joints its "
                "points follow; it is drawn unbent",
                prim.GetPath().GetString(), _filepath);
    return;
  }

  // A mesh may list the joints it follows in an order of its own.
  if (!skinning.GetJointOrder(&out.jointNames)) {
    const UsdSkelSkeleton skeleton(
        prim.GetStage()->GetPrimAtPath(bound.skeleton));
    out.jointNames = _cache.GetSkelQuery(skeleton).GetJointOrder();
  }
  const size_t known =
      std::min<size_t>(out.jointNames.size(), size_t{UINT16_MAX} + 1);
  if (known == 0)
    return;

  out.joints.resize(count, {0, 0, 0, 0});
  out.weights.resize(count, PhVector4f(1.0f, 0.0f, 0.0f, 0.0f));
  std::vector<std::pair<float, uint16_t>> follows;
  for (size_t point = 0; point < count; ++point) {
    follows.clear();
    for (size_t i = point * each; i < (point + 1) * each; ++i)
      if (weights[i] > 0.0f && indices[i] >= 0 &&
          static_cast<size_t>(indices[i]) < known)
        follows.emplace_back(weights[i], static_cast<uint16_t>(indices[i]));
    std::ranges::stable_sort(follows, std::ranges::greater{},
                             &std::pair<float, uint16_t>::first);
    if (follows.size() > 4)
      follows.resize(4);
    float sum = 0.0f;
    for (const auto &[weight, joint] : follows)
      sum += weight;
    // Following nothing, it stays with the first joint.
    if (sum <= 0.0f)
      continue;
    out.weights[point] = PhVector4f(0.0f, 0.0f, 0.0f, 0.0f);
    for (size_t i = 0; i < follows.size(); ++i) {
      out.weights[point][static_cast<int>(i)] = follows[i].first / sum;
      out.joints[point][i] = follows[i].second;
    }
  }
}

void PhUsdSkeletons::readShapes(const UsdPrim &prim, size_t points,
                                PhUsdBending &out) {
  const UsdSkelBindingAPI binding(prim);
  VtTokenArray names;
  binding.GetBlendShapesAttr().Get(&names, _time);
  SdfPathVector targets;
  binding.GetBlendShapeTargetsRel().GetTargets(&targets);
  const std::vector<float> standing = weights(out, _time);
  for (size_t i = 0; i < std::min<size_t>(names.size(), targets.size()); ++i) {
    PhUsdBending::Shape shape;
    shape.name = names[i];
    // Kept even when it cannot be read: the animation counts it.
    shape.positions.assign(points, PhVector3f(0.0f, 0.0f, 0.0f));
    if (i < standing.size())
      shape.weight = standing[i];
    const UsdSkelBlendShape schema(prim.GetStage()->GetPrimAtPath(targets[i]));
    VtVec3fArray offsets;
    VtVec3fArray normalOffsets;
    VtIntArray at;
    if (schema) {
      schema.GetOffsetsAttr().Get(&offsets);
      schema.GetNormalOffsetsAttr().Get(&normalOffsets);
      schema.GetPointIndicesAttr().Get(&at);
      _inbetweens += static_cast<int>(schema.GetInbetweens().size());
    }
    // Without indices the offsets are of every point in turn.
    const auto pointOf = [&](size_t offset) {
      return at.empty() ? offset
             : offset < at.size() && at[offset] >= 0
                 ? static_cast<size_t>(at[offset])
                 : points;
    };
    if (!schema || (at.empty() && !offsets.empty() && offsets.size() != points))
      PH_LOG_WARN("PhUsdSkeletons: the blend shape '{}' of '{}' in '{}' does "
                  "not fit it and does nothing",
                  shape.name.GetString(), prim.GetPath().GetString(),
                  _filepath);
    else {
      for (size_t o = 0; o < offsets.size(); ++o)
        if (const size_t point = pointOf(o); point < points)
          shape.positions[point] = _frame.place(offsets[o]);
      if (!normalOffsets.empty()) {
        shape.normals.assign(points, PhVector3f(0.0f, 0.0f, 0.0f));
        for (size_t o = 0; o < normalOffsets.size(); ++o)
          if (const size_t point = pointOf(o); point < points)
            shape.normals[point] = _frame.way(normalOffsets[o]);
      }
    }
    out.shapes.push_back(std::move(shape));
  }
}

void PhUsdSkeletons::addSkeleton(const UsdPrim &prim, int node) {
  PhUsdSkeleton skeleton;
  skeleton.query = _cache.GetSkelQuery(UsdSkelSkeleton(prim));
  skeleton.node = node;
  if (!skeleton.query) {
    PH_LOG_WARN("PhUsdSkeletons: the joints of '{}' in '{}' do not make a "
                "skeleton",
                prim.GetPath().GetString(), _filepath);
    _skeletons[prim.GetPath()] = skeleton;
    return;
  }
  const VtTokenArray names = skeleton.query.GetJointOrder();
  const UsdSkelTopology &topology = skeleton.query.GetTopology();
  skeleton.first = static_cast<int>(_out.nodes.size());
  skeleton.count = static_cast<int>(names.size());
  const std::vector<Eigen::Matrix4d> local = pose(skeleton, _time);
  for (int i = 0; i < skeleton.count; ++i) {
    Ph3dDecodeNode joint;
    // Joints are named by the way to them from the root.
    joint.name = SdfPath(names[i].GetString()).GetName();
    if (joint.name.empty())
      joint.name = names[i].GetString();
    const int parent = topology.GetParent(static_cast<size_t>(i));
    joint.parent = parent >= 0 ? skeleton.first + parent : node;
    Ph3dPose at;
    ph3dPose(local[i], at);
    joint.position = at.position;
    joint.rotation = at.rotation;
    joint.scale = at.scale;
    _out.nodes.push_back(std::move(joint));
  }
  _skeletons[prim.GetPath()] = skeleton;
}

const PhUsdSkeleton *PhUsdSkeletons::find(const SdfPath &path) const {
  const auto found = _skeletons.find(path);
  return found == _skeletons.end() ? nullptr : &found->second;
}

std::vector<Eigen::Matrix4d> PhUsdSkeletons::pose(const PhUsdSkeleton &skeleton,
                                                  UsdTimeCode time) const {
  const auto count = static_cast<size_t>(skeleton.count);
  VtMatrix4dArray local;
  const UsdSkelSkeletonQuery &query = skeleton.query;
  if ((!query.GetAnimQuery() && !query.HasRestPose()) ||
      !query.ComputeJointLocalTransforms(&local, time) ||
      local.size() != count) {
    // As it was bound, when it says no other way to stand.
    VtMatrix4dArray bound;
    local.assign(count, GfMatrix4d(1.0));
    if (query.GetJointWorldBindTransforms(&bound) && bound.size() == count)
      for (size_t i = 0; i < count; ++i) {
        const int parent = query.GetTopology().GetParent(i);
        local[i] =
            parent >= 0 ? bound[i] * bound[parent].GetInverse() : bound[i];
      }
  }
  std::vector<Eigen::Matrix4d> out;
  out.reserve(count);
  for (const GfMatrix4d &matrix : std::as_const(local))
    out.push_back(_frame.transform(matrix));
  return out;
}

int PhUsdSkeletons::addSkin(const UsdPrim &prim, const PhUsdBending &bending) {
  const PhUsdSkeleton *skeleton = find(bending.skeleton);
  if (!skeleton || !skeleton->query)
    return -1;
  const VtTokenArray order = skeleton->query.GetJointOrder();
  VtMatrix4dArray bound;
  if (!skeleton->query.GetJointWorldBindTransforms(&bound) ||
      bound.size() != order.size()) {
    PH_LOG_WARN("PhUsdSkeletons: '{}' in '{}' does not say how its joints "
                "stood when it was bound; '{}' is drawn unbent",
                bending.skeleton.GetString(), _filepath,
                prim.GetPath().GetString());
    return -1;
  }
  if (bending.skinning->GetSkinningMethod() == UsdSkelTokens->dualQuaternion)
    PH_LOG_INFO("PhUsdSkeletons: '{}' in '{}' is made to bend by dual "
                "quaternions, which its Skin component can be set to",
                prim.GetPath().GetString(), _filepath);

  std::map<TfToken, int> places;
  for (size_t i = 0; i < order.size(); ++i)
    places.emplace(order[i], static_cast<int>(i));
  const GfMatrix4d mesh = bending.skinning->GetGeomBindTransform(_time);
  Ph3dDecodeSkin skin;
  skin.name = prim.GetName().GetString();
  skin.key = phUsdKey(prim.GetPath());
  for (const TfToken &name : bending.jointNames) {
    // A joint the skeleton does not have stays where the skeleton is.
    const auto found = places.find(name);
    const bool has = found != places.end();
    skin.joints.push_back(has ? skeleton->first + found->second
                              : skeleton->node);
    skin.inverseBindMatrices.push_back(PhMatrix4f(Eigen::Matrix4f(
        _frame.transform(has ? mesh * bound[found->second].GetInverse() : mesh)
            .cast<float>())));
  }
  _out.skins.push_back(std::move(skin));
  return static_cast<int>(_out.skins.size()) - 1;
}

UsdSkelAnimQuery
PhUsdSkeletons::animationOf(const PhUsdBending &bending) const {
  if (bending.skeleton.IsEmpty() || !bending.skinning)
    return {};
  const UsdSkelSkeleton skeleton(
      bending.skinning->GetPrim().GetStage()->GetPrimAtPath(bending.skeleton));
  const UsdSkelSkeletonQuery query = _cache.GetSkelQuery(skeleton);
  return query ? query.GetAnimQuery() : UsdSkelAnimQuery();
}

std::vector<float> PhUsdSkeletons::weights(const PhUsdBending &bending,
                                           UsdTimeCode time) const {
  const UsdSkelAnimQuery animation = animationOf(bending);
  VtFloatArray said;
  if (!animation || !bending.skinning->GetBlendShapeMapper() ||
      !animation.ComputeBlendShapeWeights(&said, time))
    return {};
  VtFloatArray weights;
  const float none = 0.0f;
  if (!bending.skinning->GetBlendShapeMapper()->Remap(said, &weights, 1, &none))
    return {};
  return {weights.cbegin(), weights.cend()};
}
