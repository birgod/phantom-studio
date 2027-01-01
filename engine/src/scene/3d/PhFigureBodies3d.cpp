#include "scene/3d/PhFigureBodies3d.hpp"

#include "core/PhMesh3d.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhSkin3dResource.hpp"
#include "scene/3d/PhHumanoid3d.hpp"
#include "scene/3d/PhKinematics3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <optional>
#include <unordered_map>
#include <utility>

#include <Eigen/Eigenvalues>

namespace {

using Bone = PhHumanoidBone;
using Vec3 = Eigen::Vector3f;
using Mat4 = Eigen::Matrix4f;

constexpr float kPi = std::numbers::pi_v<float>;
// Solvers take a time for each, and small ones shake.
constexpr size_t kMostBodies = 40;
// A bone with less of the figure than this, across, goes with the one above.
constexpr float kSmallest = 0.07f;
constexpr float kThinnest = 0.004f; // metres

// A place on the skin, and how much of the skin it stands for.
struct Point {
  Vec3 at;
  float area = 0.0f;
  int node = -1;
};

struct Node {
  PhNode3d *node = nullptr;
  int parent = -1;
  Mat4 rest = Mat4::Identity();
  bool isJoint = false;
  bool isKnown = false; // a bone of a human figure
  bool isBound = false; // a skin says where it was
};

struct Figure {
  std::vector<Node> nodes; // each after the one above it
  std::unordered_map<const PhNode3d *, int> numbers;
  std::vector<Point> points;
  float scale = 1.0f; // to metres

  int numberOf(const PhNode3d *node) const {
    const auto found = numbers.find(node);
    return found == numbers.end() ? -1 : found->second;
  }
  Vec3 place(int node) const {
    return nodes[node].rest.topRightCorner<3, 1>() * scale;
  }
  Eigen::Quaternionf turn(int node) const {
    return PhTransformf(PhMatrix4f(nodes[node].rest))
        .rotation()
        .toEigen()
        .normalized();
  }
  void collect(PhNode3d &node, int parent) {
    const int at = static_cast<int>(nodes.size());
    numbers.emplace(&node, at);
    Node &one = nodes.emplace_back();
    one.node = &node;
    one.parent = parent;
    if (parent >= 0)
      one.rest =
          nodes[parent].rest * phZeroTransformOf(node).toMatrix().toEigen();
    for (PhNode3d *child : node.children())
      if (child->isActive())
        collect(*child, at);
  }
  void
  takeRest(std::vector<std::pair<const PhSkin3dResource *, std::vector<int>>>
               &skins);
  void addMesh(int node, const PhMesh3d &mesh,
               const std::vector<std::pair<int, Mat4>> &palette);
};

// Where the joints were when the meshes were bound to them says how the figure
// rests, whatever it is doing now.
void Figure::takeRest(
    std::vector<std::pair<const PhSkin3dResource *, std::vector<int>>> &skins) {
  std::ranges::stable_sort(skins, [](const auto &a, const auto &b) {
    return a.second.size() > b.second.size();
  });
  for (const auto &[skin, joints] : skins) {
    const auto &bound = skin->joints();
    // The binds of a skin are of one frame, its own: one joint places it.
    std::optional<Mat4> frame;
    for (const bool needsBound : {true, false})
      for (size_t i = 0; i < joints.size() && !frame; ++i)
        if (joints[i] >= 0 && (!needsBound || nodes[joints[i]].isBound))
          frame = nodes[joints[i]].rest * bound[i].inverseBind.toEigen();
    if (!frame || !frame->allFinite())
      continue;
    for (size_t i = 0; i < joints.size(); ++i) {
      if (joints[i] < 0)
        continue;
      Node &node = nodes[joints[i]];
      node.isJoint = true;
      const Mat4 rest = *frame * bound[i].inverseBind.toEigen().inverse();
      if (std::exchange(node.isBound, true) || !rest.allFinite())
        continue;
      node.rest = rest;
    }
  }
  // What hangs on them comes along.
  std::vector<char> hangs(nodes.size());
  for (size_t i = 0; i < nodes.size(); ++i) {
    Node &node = nodes[i];
    if (node.parent >= 0 && hangs[node.parent] && !node.isBound)
      node.rest = nodes[node.parent].rest *
                  phZeroTransformOf(*node.node).toMatrix().toEigen();
    hangs[i] = node.isBound || (node.parent >= 0 && hangs[node.parent]);
  }
}

template <typename Visit>
void eachTriangle(const PhMesh3d &mesh, const Visit &visit) {
  const auto *indices =
      reinterpret_cast<const uint32_t *>(mesh.indexData().data());
  const auto go = [&](uint32_t first, uint32_t count, int32_t offset) {
    for (uint32_t i = first; i + 2 < first + count; i += 3) {
      uint32_t at[3];
      for (uint32_t k = 0; k < 3; ++k)
        at[k] = mesh.indexCount() ? indices[i + k] + offset : i + k;
      if (std::max({at[0], at[1], at[2]}) < mesh.vertexCount())
        visit(at[0], at[1], at[2]);
    }
  };
  if (mesh.indexCount() == 0)
    return go(0, mesh.vertexCount(), 0);
  if (mesh.subMeshes().empty())
    return go(0, mesh.indexCount(), 0);
  for (const auto &part : mesh.subMeshes())
    go(part.firstIndex,
       std::min(part.indexCount, mesh.indexCount() - part.firstIndex),
       part.vertexOffset);
}

// `palette` is, of each joint, which node it is and what takes the mesh there;
// none for a mesh that hangs on its node.
void Figure::addMesh(int node, const PhMesh3d &mesh,
                     const std::vector<std::pair<int, Mat4>> &palette) {
  if (mesh.topology() != PhMesh3d::Topology::Triangles)
    return;
  const auto vertices = mesh.vertices();
  const size_t first = points.size();
  const bool isSkinned = mesh.isSkinned() && !palette.empty();
  points.reserve(first + vertices.size());
  for (size_t i = 0; i < vertices.size(); ++i) {
    const Eigen::Vector4f local = vertices[i].position.toEigen().homogeneous();
    Point point{Vec3::Zero(), 0.0f, node};
    if (isSkinned) {
      const PhMesh3d::Influence &influence = mesh.influences()[i];
      float total = 0.0f, most = 0.0f;
      for (int k = 0; k < 4; ++k) {
        const float weight = influence.weights[k];
        if (!(weight > 0.0f) || influence.joints[k] >= palette.size())
          continue;
        const auto &[joint, matrix] = palette[influence.joints[k]];
        if (joint < 0)
          continue;
        point.at += weight * (matrix * local).head<3>();
        total += weight;
        if (weight > most) {
          most = weight;
          point.node = joint;
        }
      }
      if (total > 0.0f)
        point.at *= scale / total;
    } else {
      point.at = (nodes[node].rest * local).head<3>() * scale;
    }
    points.push_back(point);
  }
  eachTriangle(mesh, [&](uint32_t a, uint32_t b, uint32_t c) {
    Point *const all[] = {&points[first + a], &points[first + b],
                          &points[first + c]};
    const float area =
        (all[1]->at - all[0]->at).cross(all[2]->at - all[0]->at).norm() / 6.0f;
    for (Point *point : all)
      point->area += area;
  });
}

// How far along `axis` the middle of them lies: without the outermost at
// either end, which are a few hairs, or the weld to the next bone.
std::pair<float, float> reach(const std::vector<Point> &points,
                              const Vec3 &axis) {
  std::vector<std::pair<float, float>> along;
  along.reserve(points.size());
  float whole = 0.0f;
  for (const Point &point : points) {
    along.emplace_back(axis.dot(point.at), point.area);
    whole += point.area;
  }
  std::ranges::sort(along);
  const float cut = whole * 0.025f;
  std::pair<float, float> out{along.front().first, along.back().first};
  float passed = 0.0f;
  for (const auto &[at, area] : along)
    if ((passed += area) >= cut) {
      out.first = at;
      break;
    }
  passed = 0.0f;
  for (size_t i = along.size(); i-- > 0;)
    if ((passed += along[i].second) >= cut) {
      out.second = along[i].first;
      break;
    }
  out.second = std::max(out.first, out.second);
  return out;
}

struct Capsule {
  Vec3 center = Vec3::Zero();
  Vec3 along = Vec3::UnitY();
  float half = 0.0f;
  float radius = 0.0f;
};

// Round the points, along `likely` unless they are clearly longer another way.
Capsule fit(const std::vector<Point> &points, const Vec3 &likely) {
  Vec3 middle = Vec3::Zero();
  float whole = 0.0f;
  for (const Point &point : points) {
    middle += point.area * point.at;
    whole += point.area;
  }
  middle /= whole;
  Eigen::Matrix3f spread = Eigen::Matrix3f::Zero();
  for (const Point &point : points)
    spread += point.area * (point.at - middle) *
              (point.at - middle).transpose() / whole;
  const auto lengthOf = [&](const Vec3 &axis) {
    const auto [from, to] = reach(points, axis);
    return to - from;
  };
  Capsule out;
  out.along = likely;
  float longest = lengthOf(likely) * 1.2f;
  const Eigen::SelfAdjointEigenSolver<Eigen::Matrix3f> axes(spread);
  for (int i = 0; i < 3; ++i) {
    const Vec3 axis = axes.eigenvectors().col(i);
    if (const float length = lengthOf(axis); length > longest) {
      longest = length;
      out.along = axis;
    }
  }
  const auto [from, to] = reach(points, out.along);
  // In the middle of it across, too.
  const Vec3 side = out.along.unitOrthogonal();
  const Vec3 other = out.along.cross(side);
  const auto [s0, s1] = reach(points, side);
  const auto [o0, o1] = reach(points, other);
  out.center = out.along * (from + to) * 0.5f + side * (s0 + s1) * 0.5f +
               other * (o0 + o1) * 0.5f;
  float away = 0.0f;
  for (const Point &point : points)
    away += point.area * (point.at - out.center).cross(out.along).norm();
  out.radius = std::min(away / whole, (to - from) * 0.5f);
  out.half = (to - from) * 0.5f - out.radius;
  return out;
}

// Of a human figure: which bones are a part each.
std::vector<Bone> partsOf(const PhHumanoidNodes3d &nodes) {
  const auto has = [&](Bone bone) {
    return nodes[static_cast<size_t>(bone)] != nullptr;
  };
  std::vector<Bone> out{Bone::Hips};
  std::vector<Bone> trunk;
  for (const Bone bone : {Bone::Spine, Bone::Chest, Bone::UpperChest})
    if (has(bone))
      trunk.push_back(bone);
  if (trunk.size() > 2)
    trunk.erase(trunk.begin() + 1);
  out.insert(out.end(), trunk.begin(), trunk.end());
  out.push_back(has(Bone::Neck) ? Bone::Neck : Bone::Head);
  for (const Bone bone :
       {Bone::LeftUpperArm, Bone::LeftLowerArm, Bone::LeftHand,
        Bone::RightUpperArm, Bone::RightLowerArm, Bone::RightHand,
        Bone::LeftUpperLeg, Bone::LeftLowerLeg, Bone::LeftFoot,
        Bone::RightUpperLeg, Bone::RightLowerLeg, Bone::RightFoot})
    out.push_back(bone);
  std::erase_if(out, [&](Bone bone) { return !has(bone); });
  return out;
}

bool isTrunk(Bone bone) {
  return bone == Bone::Hips || bone == Bone::Spine || bone == Bone::Chest ||
         bone == Bone::UpperChest || bone == Bone::Neck || bone == Bone::Head;
}

bool isHumanFigure(const PhHumanoidNodes3d &nodes) {
  const auto has = [&](Bone bone) {
    return nodes[static_cast<size_t>(bone)] != nullptr;
  };
  return has(Bone::Hips) &&
         ((has(Bone::LeftUpperLeg) && has(Bone::RightUpperLeg)) ||
          (has(Bone::LeftUpperArm) && has(Bone::RightUpperArm)));
}

} // namespace

float PhFigureBody3d::volume() const {
  return kPi * radius * radius * (2.0f * half + radius * 4.0f / 3.0f);
}

std::array<PhVector3f, 2> PhFigureBody3d::restEnds() const {
  const PhVector3f middle = restPosition + restRotation * center;
  const PhVector3f to = restRotation * along * half;
  return {PhVector3f(middle - to), PhVector3f(middle + to)};
}

float PhFigureBodies3d::volume() const {
  return std::accumulate(bodies.begin(), bodies.end(), 0.0f,
                         [](float sum, const PhFigureBody3d &body) {
                           return sum + body.volume();
                         });
}

float phCapsuleGap(const PhVector3f &a0, const PhVector3f &a1, float aRadius,
                   const PhVector3f &b0, const PhVector3f &b1, float bRadius) {
  const Vec3 a = a1.toEigen() - a0.toEigen();
  const Vec3 b = b1.toEigen() - b0.toEigen();
  const Vec3 from = a0.toEigen() - b0.toEigen();
  const float aa = a.squaredNorm(), bb = b.squaredNorm(), ab = a.dot(b);
  const float af = a.dot(from), bf = b.dot(from);
  const float across = aa * bb - ab * ab;
  float s = across > 1e-12f
                ? std::clamp((ab * bf - af * bb) / across, 0.0f, 1.0f)
                : 0.0f;
  float t = bb > 1e-12f ? (ab * s + bf) / bb : 0.0f;
  if (t < 0.0f || t > 1.0f || !(bb > 1e-12f)) {
    t = std::clamp(t, 0.0f, 1.0f);
    s = aa > 1e-12f ? std::clamp((t * ab - af) / aa, 0.0f, 1.0f) : 0.0f;
  }
  return (from + a * s - b * t).norm() - aRadius - bRadius;
}

uint64_t phFigureKeyOf(const PhNode3d &root) {
  uint64_t key = 1;
  const auto add = [&](uint64_t value) {
    key ^= value + 0x9e3779b97f4a7c15ULL + (key << 6) + (key >> 2);
  };
  const auto walk = [&](const auto &self, const PhNode3d &node) -> void {
    add(node.serial());
    if (const auto *mesh = node.getEnabledComponent<PhMeshComponent3d>())
      if (const auto resource = mesh->mesh(); resource.get()) {
        add(resource->serial());
        add(resource->version());
      }
    if (const auto *skin = node.getEnabledComponent<PhSkinComponent3d>())
      if (const auto resource = skin->usedSkin(); resource.get()) {
        add(resource->serial());
        // What a mesh bound here follows is known a moment later.
        add(!skin->isBound() || skin->restMesh());
      }
    for (const PhNode3d *child : node.children())
      if (child->isActive())
        self(self, *child);
  };
  walk(walk, root);
  return key;
}

PhFigureBodies3d phFigureBodiesOf(PhNode3d &root, PhHumanoidMap3d &human) {
  PhFigureBodies3d out;
  Figure figure;
  figure.collect(root, -1);
  figure.scale = std::cbrt(std::abs(
      root.worldMatrix().toEigen().topLeftCorner<3, 3>().determinant()));
  if (!(figure.scale > 1e-9f))
    return out;

  // ── Where it rests ─────────────────────────────────────────────────────
  std::unordered_map<const PhSkin3dResource *, std::vector<int>> jointsOf;
  const auto skinOn = [](const PhNode3d &node) -> const PhSkin3dResource * {
    const auto *skin = node.getEnabledComponent<PhSkinComponent3d>();
    return skin && skin->skeleton().get() ? skin->usedSkin().get() : nullptr;
  };
  std::vector<std::pair<const PhSkin3dResource *, std::vector<int>>> skins;
  for (const Node &node : figure.nodes)
    if (const PhSkin3dResource *skin = skinOn(*node.node);
        skin && !jointsOf.contains(skin)) {
      const PhNode3d *skeleton =
          node.node->getEnabledComponent<PhSkinComponent3d>()->skeleton().get();
      std::vector<int> joints;
      for (const auto &joint : skin->joints())
        joints.push_back(figure.numberOf(skeleton->findByPath(joint.path)));
      jointsOf.emplace(skin, joints);
      skins.emplace_back(skin, std::move(joints));
    }
  figure.takeRest(skins);

  const PhHumanoidFigure3d &person = phHumanoidFigureOf(root, human);
  // ⚠️ The bones of an animal are often called as a person's are. One goes on
  // two legs: what is above the hips is not out in front of them.
  const auto standsUp = [&] {
    const auto place = [&](Bone bone) -> std::optional<Vec3> {
      const PhNode3d *node = person.nodes[static_cast<size_t>(bone)];
      const int at = node ? figure.numberOf(node) : -1;
      return at >= 0 ? std::optional<Vec3>(figure.place(at)) : std::nullopt;
    };
    const auto first = [&](std::initializer_list<Bone> bones) {
      for (const Bone bone : bones)
        if (const auto at = place(bone))
          return at;
      return std::optional<Vec3>();
    };
    const auto hips = place(Bone::Hips);
    const auto leg = place(Bone::LeftUpperLeg);
    const auto foot = first({Bone::LeftFoot, Bone::LeftLowerLeg});
    const auto top = first(
        {Bone::Neck, Bone::Head, Bone::UpperChest, Bone::Chest, Bone::Spine});
    if (!hips || !top)
      return true; // no more to go by than the names
    const Vec3 up = *top - *hips;
    // A model stands on its feet as it is made, if nothing tells of its legs.
    const Vec3 down = leg && foot ? Vec3(*foot - *leg) : Vec3(-Vec3::UnitY());
    return down.dot(up) < -0.6f * down.norm() * up.norm();
  };
  const bool isHuman = isHumanFigure(person.nodes) && standsUp();
  if (isHuman)
    for (const PhNode3d *bone : person.nodes)
      if (const int at = figure.numberOf(bone); at >= 0)
        figure.nodes[at].isKnown = figure.nodes[at].isJoint = true;

  for (size_t i = 0; i < figure.nodes.size(); ++i) {
    const PhNode3d &node = *figure.nodes[i].node;
    const auto *mesh = node.getEnabledComponent<PhMeshComponent3d>();
    const auto resource = mesh ? mesh->mesh() : PhRef<PhMesh3dResource>();
    std::shared_ptr<const PhMesh3d> shape =
        resource.get() ? resource->mesh() : nullptr;
    if (const auto *bound = node.getEnabledComponent<PhSkinComponent3d>();
        bound && bound->isBound())
      if (auto weighted = bound->restMesh())
        shape = std::move(weighted);
    if (!shape || !shape->isValid())
      continue;
    std::vector<std::pair<int, Mat4>> palette;
    if (const PhSkin3dResource *skin = skinOn(node)) {
      const std::vector<int> &joints = jointsOf.at(skin);
      for (size_t j = 0; j < joints.size(); ++j)
        palette.emplace_back(
            joints[j], joints[j] < 0
                           ? Mat4(Mat4::Identity())
                           : Mat4(figure.nodes[joints[j]].rest *
                                  skin->joints()[j].inverseBind.toEigen()));
    }
    figure.addMesh(static_cast<int>(i), *shape, palette);
  }
  std::erase_if(figure.points, [](const Point &point) {
    return !(point.area > 0.0f) || !point.at.allFinite();
  });
  // Without bones, what is drawn are the parts.
  if (std::ranges::none_of(figure.nodes, &Node::isJoint))
    for (const Point &point : figure.points)
      figure.nodes[point.node].isJoint = true;

  if (!figure.points.empty()) {
    Vec3 low = figure.points.front().at, high = low;
    for (const Point &point : figure.points) {
      low = low.cwiseMin(point.at);
      high = high.cwiseMax(point.at);
    }
    out.size = (high - low).norm();
  } else {
    Vec3 low = Vec3::Constant(1e9f), high = -low;
    for (size_t i = 0; i < figure.nodes.size(); ++i)
      if (figure.nodes[i].isJoint) {
        low = low.cwiseMin(figure.place(static_cast<int>(i)));
        high = high.cwiseMax(figure.place(static_cast<int>(i)));
      }
    out.size = std::max((high - low).norm(), 0.0f);
  }
  if (!(out.size > 1e-4f) || !std::isfinite(out.size))
    return out;

  // ── Which of its bones are a part each ─────────────────────────────────
  const size_t count = figure.nodes.size();
  std::vector<std::vector<Point>> held(count);
  std::vector<Bone> boneAt(count, Bone::Count);
  std::vector<char> isPart(count);
  if (isHuman) {
    for (const Bone bone : partsOf(person.nodes))
      if (const int at =
              figure.numberOf(person.nodes[static_cast<size_t>(bone)]);
          at >= 0) {
        isPart[at] = true;
        boneAt[at] = bone;
      }
    // Whose each node is, and whether it is only hung on: hair, a skirt.
    std::vector<int> whose(count, -1);
    std::vector<char> isHung(count);
    for (size_t i = 0; i < count; ++i) {
      const Node &node = figure.nodes[i];
      if (isPart[i])
        whose[i] = static_cast<int>(i);
      else if (node.parent >= 0)
        whose[i] = whose[node.parent];
      if (node.parent >= 0 && !isPart[i] && !node.isKnown)
        isHung[i] = node.isJoint || isHung[node.parent];
    }
    std::vector<std::vector<Point>> hung(count);
    for (const Point &point : figure.points)
      if (const int at = whose[point.node]; at >= 0)
        (isHung[point.node] && isTrunk(boneAt[at]) ? hung : held)[at].push_back(
            point);
    for (size_t i = 0; i < count; ++i)
      if (isPart[i] && held[i].size() < 8)
        held[i].insert(held[i].end(), hung[i].begin(), hung[i].end());
  } else {
    std::vector<std::vector<Point>> own(count);
    std::vector<int> above(count, -1); // the joint it is, or that it hangs on
    for (size_t i = 0; i < count; ++i)
      above[i] = figure.nodes[i].isJoint       ? static_cast<int>(i)
                 : figure.nodes[i].parent >= 0 ? above[figure.nodes[i].parent]
                                               : -1;
    for (const Point &point : figure.points)
      if (const int at = above[point.node]; at >= 0)
        own[at].push_back(point);
    for (float smallest = kSmallest;; smallest *= 1.25f) {
      held = own;
      std::ranges::fill(isPart, 0);
      size_t parts = 0;
      for (size_t i = count; i-- > 0;) {
        if (held[i].empty())
          continue;
        Vec3 low = held[i].front().at, high = low;
        for (const Point &point : held[i]) {
          low = low.cwiseMin(point.at);
          high = high.cwiseMax(point.at);
        }
        const int parent = figure.nodes[i].parent;
        const int up = parent >= 0 ? above[parent] : -1;
        if (up >= 0 &&
            (held[i].size() < 8 || (high - low).norm() < smallest * out.size)) {
          held[up].insert(held[up].end(), held[i].begin(), held[i].end());
          held[i].clear();
          continue;
        }
        isPart[i] = true;
        ++parts;
      }
      if (parts <= kMostBodies)
        break;
    }
  }

  // ── What they are ──────────────────────────────────────────────────────
  std::vector<int> numberOf(count, -1);
  std::vector<int> order;
  for (size_t i = 0; i < count; ++i)
    if (isPart[i])
      order.push_back(static_cast<int>(i));
  if (order.empty())
    return out;
  const auto partAbove = [&](int at) {
    for (at = figure.nodes[at].parent; at >= 0 && !isPart[at];
         at = figure.nodes[at].parent)
      ;
    return at;
  };
  // Where more than one hang on nothing, they hang on the largest of them.
  int top = -1;
  float most = -1.0f;
  for (const int at : order)
    if (partAbove(at) < 0) {
      float area = 0.0f;
      for (const Point &point : held[at])
        area += point.area;
      if (area > most) {
        most = area;
        top = at;
      }
    }
  std::ranges::stable_partition(order, [&](int at) { return at == top; });
  for (const int at : order) {
    PhFigureBody3d body;
    body.node = figure.nodes[at].node;
    body.bone = boneAt[at];
    body.restPosition = PhVector3f(figure.place(at));
    body.restRotation = PhQuaternionf(Eigen::Quaternionf(figure.turn(at)));
    const int parent = partAbove(at);
    body.parent = at == top ? -1 : numberOf[parent >= 0 ? parent : top];
    numberOf[at] = static_cast<int>(out.bodies.size());
    out.bodies.push_back(body);
  }
  for (size_t i = 0; i < out.bodies.size(); ++i) {
    PhFigureBody3d &body = out.bodies[i];
    const Vec3 origin = body.restPosition.toEigen();
    const std::vector<Point> &points = held[order[i]];
    Vec3 next = Vec3::Zero();
    int children = 0;
    for (const PhFigureBody3d &other : out.bodies)
      if (other.parent == static_cast<int>(i)) {
        next += other.restPosition.toEigen() - origin;
        ++children;
      }
    const float least = 1e-3f * out.size;
    if (children)
      next /= static_cast<float>(children);
    if (next.norm() < least && !points.empty()) {
      next = Vec3::Zero();
      float whole = 0.0f;
      for (const Point &point : points) {
        next += point.area * (point.at - origin);
        whole += point.area;
      }
      next /= whole;
    }
    const float length = next.norm();
    Vec3 way = next;
    if (!(length > least) && body.parent >= 0)
      way = origin - out.bodies[body.parent].restPosition.toEigen();
    way = way.norm() > 1e-6f * out.size ? Vec3(way.normalized())
                                        : Vec3(Vec3::UnitY());
    Capsule capsule;
    if (!points.empty()) {
      capsule = fit(points, way);
    } else {
      // Nothing is drawn of it: as thick as a limb is.
      capsule.along = way;
      const float reach = length > least ? length : 0.06f * out.size;
      capsule.radius = 0.2f * reach;
      capsule.half = 0.3f * reach;
      capsule.center = origin + way * reach * 0.5f;
    }
    const Eigen::Quaternionf back = body.restRotation.toEigen().conjugate();
    body.center = PhVector3f(Vec3(back * (capsule.center - origin)));
    body.along = PhVector3f(Vec3(back * capsule.along));
    body.points = PhVector3f(Vec3(back * way));
    body.radius = std::max(capsule.radius, kThinnest);
    body.half = std::max(capsule.half, 0.0f);
  }

  for (size_t i = 0; i < count; ++i)
    if (figure.nodes[i].isJoint || isPart[i])
      out.joints.push_back({figure.nodes[i].node, numberOf[i]});

  if (isHuman) {
    const auto at = [&](Bone bone) -> std::optional<Vec3> {
      const int node = figure.numberOf(person.nodes[static_cast<size_t>(bone)]);
      return node < 0 ? std::nullopt : std::optional(figure.place(node));
    };
    Vec3 up = Vec3::UnitY();
    for (const Bone bone :
         {Bone::Head, Bone::Neck, Bone::UpperChest, Bone::Chest, Bone::Spine})
      if (const auto place = at(bone);
          place && (*place - *at(Bone::Hips)).norm() > 1e-4f * out.size) {
        up = (*place - *at(Bone::Hips)).normalized();
        break;
      }
    for (const auto &[left, right] :
         {std::pair{Bone::LeftUpperLeg, Bone::RightUpperLeg},
          std::pair{Bone::LeftUpperArm, Bone::RightUpperArm}})
      if (at(left) && at(right)) {
        // As phRetargetHumanoid has it: an imported figure is mirrored.
        const Vec3 forward = (*at(right) - *at(left)).cross(up);
        if (forward.norm() < 1e-6f)
          continue;
        out.up = PhVector3f(up);
        out.forward = PhVector3f(Vec3(forward.normalized()));
        break;
      }
  }
  return out;
}
