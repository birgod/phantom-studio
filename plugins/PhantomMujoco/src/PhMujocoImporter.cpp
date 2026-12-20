#include "PhMujocoImporter.hpp"

#include <asset/PhAssetMeta.hpp>
#include <asset/PhAssetServer.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhLog.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhRef.hpp>
#include <math/PhTransform.hpp>
#include <os/PhEnvironment.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhPhysicsMaterialResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/physics/PhActuatorComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhDeformableComponent3d.hpp>
#include <scene/3d/components/physics/PhJointComponent3d.hpp>
#include <scene/3d/components/physics/PhJointCouplingComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>
#include <scene/3d/components/physics/PhTactileSensorComponent3d.hpp>
#include <scene/3d/components/physics/PhTendonComponent3d.hpp>
#include <scene/PhDropServer.hpp>
#include "PhMujocoContactSettingsResource.hpp"
#include "PhMujocoPluginSettingsResource.hpp"
#include "PhMujocoSettingsResource.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <Eigen/Eigenvalues>
#include <mujoco/mujoco.h>
#include <pugixml.hpp>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

// MuJoCo's PBR light intensity is stated in candela. Phantom's renderer uses a
// relative radiance multiplier and does not yet expose a physical camera
// exposure, so normalize around a bright indoor luminaire instead of feeding
// million-candela values directly into the shader.
constexpr float kCandelaPerRelativeLightUnit = 100000.0f;

float toRelativeLightIntensity(float candela) {
  return candela > 0.0f ? candela / kCandelaPerRelativeLightUnit : 1.0f;
}

std::mutex mujocoXmlLoadMutex;
std::atomic<mjfLogHandler> previousMujocoLogHandler = nullptr;
std::unordered_set<std::string> loadedMujocoPluginDirectories;
std::unordered_set<std::string> loadedMujocoPluginLibraries;

std::filesystem::path mujocoModuleDirectory() {
#if defined(_WIN32)
  HMODULE module = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&mujocoModuleDirectory),
                          &module))
    return {};
  std::wstring path(32768, L'\0');
  const DWORD size =
      GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
  if (size == 0 || size >= path.size())
    return {};
  path.resize(size);
  return std::filesystem::path(path).parent_path();
#else
  Dl_info info{};
  if (dladdr(reinterpret_cast<const void *>(&mujocoModuleDirectory), &info) ==
          0 ||
      !info.dli_fname)
    return {};
  return std::filesystem::path(info.dli_fname).parent_path();
#endif
}

void loadMujocoPluginsFrom(const std::filesystem::path &directory) {
  if (directory.empty())
    return;
  std::error_code error;
  if (!std::filesystem::is_directory(directory, error))
    return;
  const auto canonical = std::filesystem::weakly_canonical(directory, error);
  const std::string key = (error ? directory : canonical).string();
  if (!loadedMujocoPluginDirectories.insert(key).second)
    return;

  std::vector<std::filesystem::path> libraries;
  for (std::filesystem::directory_iterator it(directory, error), end;
       !error && it != end; it.increment(error)) {
    if (!it->is_regular_file(error) || error)
      continue;
    std::string filename = it->path().filename().string();
    std::string lowercase = filename;
    std::ranges::transform(lowercase, lowercase.begin(), [](unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
#if defined(_WIN32)
    const bool dynamicLibrary = lowercase.ends_with(".dll");
#elif defined(__APPLE__)
    const bool dynamicLibrary =
        lowercase.ends_with(".dylib") || lowercase.ends_with(".so");
#else
    const bool dynamicLibrary = lowercase.ends_with(".so");
#endif
    if (dynamicLibrary)
      libraries.push_back(it->path());
  }
  std::ranges::sort(libraries);
  for (const auto &library : libraries) {
    // Official MuJoCo trees and Phantom's packaged runtime both contain the
    // same standard plugin libraries. Loading both copies registers the same
    // plugin names from different modules and MuJoCo aborts. A later directory
    // may still contribute custom libraries with distinct filenames.
    std::string filename = library.filename().string();
    std::ranges::transform(filename, filename.begin(), [](unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    if (!loadedMujocoPluginLibraries.insert(filename).second)
      continue;
    mj_loadPluginLibrary(library.string().c_str());
  }
}

void loadBundledMujocoPlugins() {
  if (const auto directory = PhEnvironment::get("MUJOCO_PLUGIN_DIR"))
    loadMujocoPluginsFrom(PhFilePath::fromUtf8(*directory));
  loadMujocoPluginsFrom(mujocoModuleDirectory() / "mujoco_plugin");
}

void loadMujocoPluginsFor(const std::string &modelPath) {
  loadBundledMujocoPlugins();

  // An official MuJoCo tree keeps models under <root>/model and plugins under
  // <root>/bin/mujoco_plugin. Walking ancestors also covers nested samples.
  std::filesystem::path ancestor =
      std::filesystem::absolute(modelPath).parent_path();
  for (int depth = 0; depth < 5 && !ancestor.empty(); ++depth) {
    loadMujocoPluginsFrom(ancestor / "bin" / "mujoco_plugin");
    const auto parent = ancestor.parent_path();
    if (parent == ancestor)
      break;
    ancestor = parent;
  }
}

bool isParentValueAttachConflict(const mjLogMessage *message) {
  if (!message || message->level != mjLOG_WARNING || !message->body)
    return false;
  const std::string_view subject(message->subject);
  if (!subject.starts_with("Attach conflict") ||
      !subject.ends_with("policy is 'warning'"))
    return false;

  bool foundDetail = false;
  std::string_view body(message->body);
  while (!body.empty()) {
    const size_t end = body.find('\n');
    const std::string_view line = body.substr(0, end);
    if (!line.empty()) {
      foundDetail = true;
      if (!line.ends_with("keeping parent value"))
        return false;
    }
    if (end == std::string_view::npos)
      break;
    body.remove_prefix(end + 1);
  }
  return foundDetail;
}

void importMujocoLogHandler(const mjLogMessage *message) {
  if (isParentValueAttachConflict(message))
    return;
  if (const auto handler =
          previousMujocoLogHandler.load(std::memory_order_acquire))
    handler(message);
}

// Runs `read` with the importer's log handler in place, one file at a time.
template <class Read> auto readingMujocoXml(const Read &read) {
  std::lock_guard lock(mujocoXmlLoadMutex);
  const mjfLogHandler previous = mju_setLogHandler(importMujocoLogHandler);
  previousMujocoLogHandler.store(previous, std::memory_order_release);
  auto *result = read();
  mju_setLogHandler(previous);
  previousMujocoLogHandler.store(nullptr, std::memory_order_release);
  return result;
}

// Of a file loadMujocoXml has loaded, so what is wrong with it has been said.
mjSpec *parseMujocoXml(const std::string &path) {
  return readingMujocoXml(
      [&] { return mj_parseXML(path.c_str(), nullptr, nullptr, 0); });
}

mjModel *loadMujocoXml(const std::string &path) {
  char error[1024] = {};
  mjModel *model = readingMujocoXml([&] {
    loadMujocoPluginsFor(path);
    return mj_loadXML(path.c_str(), nullptr, error, sizeof(error));
  });
  // Every caller only sees a model that did not arrive. What MuJoCo objected to
  // -- a plugin that is not installed, a mesh that is missing -- is said here.
  if (!model)
    PH_LOG_ERROR("MuJoCo could not load '{}': {}", path, error);
  return model;
}

struct AuthoredFlexSettings {
  PhPhysicsDeformableDof dof = PhPhysicsDeformableDof::Vertex;
  bool hasDof = false;
  bool planar = false;
  float young = 0.0f;
  float poisson = 0.0f;
  float thickness = 0.0f;
  float damping = 0.0f;
  PhPhysicsDeformableElastic2d elastic2d = PhPhysicsDeformableElastic2d::None;
  PhPhysicsDeformableSection section = PhPhysicsDeformableSection::Circle;
  PhVector2f sectionSize = PhVector2f::Zero();
  // Compiled into the rod's bending record, so only the source says it.
  float shear = 0.0f;
};

struct CompoundMassProperties {
  int memberCount = 0;
  float mass = 0.0f;
  PhVector3f centerOfMass = PhVector3f::Zero();
  PhVector3f inertiaDiagonal = PhVector3f::Zero();
  PhQuaternionf inertiaRotation = PhQuaternionf::Identity();
  float gravityScale = 1.0f;
};

Eigen::Matrix3d mujocoRotation(const mjtNum *matrix) {
  return Eigen::Map<const Eigen::Matrix<mjtNum, 3, 3, Eigen::RowMajor>>(matrix)
      .template cast<double>();
}

CompoundMassProperties
aggregateMassProperties(const mjModel *model, const mjData *data, int owner,
                        const std::vector<int> &physicalOwner,
                        const std::vector<bool> &generatedFlexBody) {
  CompoundMassProperties result;
  const Eigen::Matrix3d toPhantom =
      (Eigen::Matrix3d() << 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 1.0, 0.0)
          .finished();
  const Eigen::Matrix3d ownerRotation = mujocoRotation(data->xmat + 9 * owner);
  const Eigen::Vector3d ownerPosition(data->xpos[3 * owner],
                                      data->xpos[3 * owner + 1],
                                      data->xpos[3 * owner + 2]);

  Eigen::Vector3d weightedCenter = Eigen::Vector3d::Zero();
  double weightedGravityScale = 0.0;
  std::vector<std::pair<int, Eigen::Vector3d>> members;
  for (int body = 1; body < model->nbody; ++body) {
    if (physicalOwner[static_cast<size_t>(body)] != owner ||
        generatedFlexBody[static_cast<size_t>(body)] ||
        model->body_mass[body] <= 0.0)
      continue;
    const Eigen::Vector3d inertialPosition(data->xipos[3 * body],
                                           data->xipos[3 * body + 1],
                                           data->xipos[3 * body + 2]);
    const Eigen::Vector3d localCenter = toPhantom * ownerRotation.transpose() *
                                        (inertialPosition - ownerPosition);
    const double mass = model->body_mass[body];
    ++result.memberCount;
    result.mass += static_cast<float>(mass);
    weightedCenter += mass * localCenter;
    const double gravcomp =
        model->body_gravcomp ? model->body_gravcomp[body] : 0.0;
    weightedGravityScale += mass * (1.0 - gravcomp);
    members.emplace_back(body, localCenter);
  }
  if (result.mass <= 0.0f)
    return result;

  const Eigen::Vector3d center = weightedCenter / result.mass;
  result.centerOfMass = {static_cast<float>(center.x()),
                         static_cast<float>(center.y()),
                         static_cast<float>(center.z())};
  result.gravityScale = static_cast<float>(weightedGravityScale / result.mass);

  Eigen::Matrix3d inertia = Eigen::Matrix3d::Zero();
  for (const auto &[body, localCenter] : members) {
    const Eigen::Matrix3d inertialRotation =
        mujocoRotation(data->ximat + 9 * body);
    const Eigen::Matrix3d relativeRotation =
        toPhantom * ownerRotation.transpose() * inertialRotation *
        toPhantom.transpose();
    const Eigen::Vector3d diagonal(model->body_inertia[3 * body],
                                   model->body_inertia[3 * body + 2],
                                   model->body_inertia[3 * body + 1]);
    inertia +=
        relativeRotation * diagonal.asDiagonal() * relativeRotation.transpose();
    const Eigen::Vector3d offset = localCenter - center;
    inertia += model->body_mass[body] *
               (offset.squaredNorm() * Eigen::Matrix3d::Identity() -
                offset * offset.transpose());
  }

  Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d> solver(inertia);
  if (solver.info() != Eigen::Success)
    return result;
  Eigen::Matrix3d axes = solver.eigenvectors();
  if (axes.determinant() < 0.0)
    axes.col(2) *= -1.0;
  const Eigen::Vector3d eigenvalues = solver.eigenvalues().cwiseMax(1.0e-9);
  result.inertiaDiagonal = {static_cast<float>(eigenvalues.x()),
                            static_cast<float>(eigenvalues.y()),
                            static_cast<float>(eigenvalues.z())};
  result.inertiaRotation = PhQuaternionf(PhMatrix3f(axes.cast<float>()));
  return result;
}

PhPhysicsDeformableElastic2d elastic2dFromMujoco(int mode) {
  switch (mode) {
  case 1:
    return PhPhysicsDeformableElastic2d::Bend;
  case 2:
    return PhPhysicsDeformableElastic2d::Stretch;
  case 3:
    return PhPhysicsDeformableElastic2d::Both;
  default:
    return PhPhysicsDeformableElastic2d::None;
  }
}

PhPhysicsDeformableSide sideFromMujoco(int side) {
  switch (side) {
  case 1:
    return PhPhysicsDeformableSide::Front;
  case 2:
    return PhPhysicsDeformableSide::Back;
  default:
    return PhPhysicsDeformableSide::Both;
  }
}

PhPhysicsTendonTensionReference tensionReferenceFromMujoco(int reference) {
  switch (reference) {
  case mjTENREF_FIRST:
    return PhPhysicsTendonTensionReference::First;
  case mjTENREF_LAST:
    return PhPhysicsTendonTensionReference::Last;
  default:
    return PhPhysicsTendonTensionReference::Mean;
  }
}

PhPhysicsDeformableDof deformableDofFromMujoco(int interpolation) {
  // Negative for a shell.
  if (std::abs(interpolation) == 1)
    return PhPhysicsDeformableDof::Trilinear;
  if (std::abs(interpolation) == 2)
    return PhPhysicsDeformableDof::Quadratic;
  return PhPhysicsDeformableDof::Vertex;
}

PhPhysicsDeformableDof deformableDofFromName(const std::string &name) {
  if (name == "radial")
    return PhPhysicsDeformableDof::Radial;
  if (name == "trilinear")
    return PhPhysicsDeformableDof::Trilinear;
  if (name == "quadratic")
    return PhPhysicsDeformableDof::Quadratic;
  return PhPhysicsDeformableDof::Vertex;
}

// The nodes of an interpolated flex, laid out as MuJoCo does (mju_cellLookup):
// a grid of cells, (cells * order + 1) nodes per axis, x outermost. A negative
// flex_interp is a shell: its nodes are only those on the outside of the grid,
// in the same order, drawn in onto the surface as a cage each vertex is bound
// to four nodes of.
//
// A control point is a place in the grid, which is what <flexcomp><pin> counts
// by; a node is a place in the model's arrays. They differ for a shell.
struct FlexNodeGrid {
  const mjModel *model = nullptr;
  int flex = 0;
  int order = 0;
  bool shell = false;
  std::array<int, 3> cells{};
  std::array<int, 3> nodes{};
  std::vector<int> cageControlPoints;

  FlexNodeGrid(const mjModel *model, int flex) : model(model), flex(flex) {
    const int interp = model->flex_interp[flex];
    order = std::abs(interp);
    shell = interp < 0;
    for (int axis = 0; axis < 3; ++axis) {
      cells[axis] = std::max(model->flex_cellnum[3 * flex + axis], 1);
      nodes[axis] = cells[axis] * order + 1;
    }
    if (shell)
      for (int point = 0; point < nodes[0] * nodes[1] * nodes[2]; ++point)
        if (!isInterior(point))
          cageControlPoints.push_back(point);
  }

  int controlPoint(int node) const {
    return shell ? cageControlPoints.at(static_cast<size_t>(node)) : node;
  }

  std::array<int, 3> nodeCoordinate(int node) const {
    return {node / (nodes[1] * nodes[2]), (node / nodes[2]) % nodes[1],
            node % nodes[2]};
  }

  bool isInterior(int node) const {
    const auto n = nodeCoordinate(node);
    for (int axis = 0; axis < 3; ++axis)
      if (n[axis] == 0 || n[axis] == nodes[axis] - 1)
        return false;
    return true;
  }

  // Where the node sits in the flex's [0,1]^3 parameter space.
  PhVector3f parameter(int node) const {
    const auto n = nodeCoordinate(node);
    return {static_cast<float>(n[0]) / (nodes[0] - 1),
            static_cast<float>(n[1]) / (nodes[1] - 1),
            static_cast<float>(n[2]) / (nodes[2] - 1)};
  }

  // Whether the node has a part in where a vertex is.
  bool moves(int vertex, int node) const {
    constexpr double negligible = 1.0e-6;
    if (shell) {
      const int binding = 4 * (model->flex_cagevertadr[flex] + vertex);
      for (int i = binding; i < binding + 4; ++i)
        if (model->flex_vertnode[i] == node &&
            std::abs(model->flex_vertweight[i]) > negligible)
          return true;
      return false;
    }
    return std::abs(basis(vertexCoordinate(vertex), node)) > negligible;
  }

  // How far apart a vertex and a node are at rest, squared: in the flex's
  // parameter space for a volume, in the model's for a cage, which fills no
  // such space.
  float distanceSquared(const mjData *data, int vertex, int node) const {
    if (!shell) {
      const auto *coordinate = vertexCoordinate(vertex);
      return (PhVector3f(static_cast<float>(coordinate[0]),
                         static_cast<float>(coordinate[1]),
                         static_cast<float>(coordinate[2])) -
              parameter(node))
          .squaredNorm();
    }
    const int address = model->flex_nodeadr[flex] + node;
    const int body = model->flex_nodebodyid[address];
    mjtNum point[3];
    mju_mulMatVec3(point, data->xmat + 9 * body,
                   model->flex_node + 3 * address);
    mju_addTo3(point, data->xpos + 3 * body);
    const mjtNum distance = mju_dist3(
        point, data->flexvert_xpos + 3 * (model->flex_vertadr[flex] + vertex));
    return static_cast<float>(distance * distance);
  }

private:
  const mjtNum *vertexCoordinate(int vertex) const {
    return model->flex_vert0 + 3 * (model->flex_vertadr[flex] + vertex);
  }

  // The node's weight at a vertex: zero unless the node belongs to the cell
  // MuJoCo looks the vertex up in.
  double basis(const mjtNum *coordinate, int node) const {
    const auto n = nodeCoordinate(node);
    double result = 1.0;
    for (int axis = 0; axis < 3; ++axis) {
      const double scaled = coordinate[axis] * cells[axis];
      const int cell =
          std::clamp(static_cast<int>(std::floor(scaled)), 0, cells[axis] - 1);
      const int index = n[axis] - cell * order;
      if (index < 0 || index > order)
        return 0.0;
      const double local = std::clamp(scaled - cell, 0.0, 1.0);
      for (int other = 0; other <= order; ++other)
        if (other != index)
          result *=
              (order * local - other) / static_cast<double>(index - other);
    }
    return result;
  }
};

PhPhysicsDeformableSelfCollision selfCollisionFromMujoco(int mode) {
  switch (mode) {
  case mjFLEXSELF_NONE:
    return PhPhysicsDeformableSelfCollision::None;
  case mjFLEXSELF_NARROW:
    return PhPhysicsDeformableSelfCollision::Narrow;
  case mjFLEXSELF_BVH:
    return PhPhysicsDeformableSelfCollision::Bvh;
  case mjFLEXSELF_SAP:
    return PhPhysicsDeformableSelfCollision::Sap;
  default:
    return PhPhysicsDeformableSelfCollision::Automatic;
  }
}

PhPhysicsDeformableEquality equalityFromMujoco(int mode) {
  switch (mode) {
  case 1:
    return PhPhysicsDeformableEquality::Edge;
  // 2 was the vertex equality, which MuJoCo 4 no longer has.
  case 3:
    return PhPhysicsDeformableEquality::Strain;
  default:
    return PhPhysicsDeformableEquality::None;
  }
}

void collectAuthoredFlexSettings(
    const std::filesystem::path &path,
    std::unordered_map<std::string, AuthoredFlexSettings> &result,
    std::unordered_set<std::string> &visited) {
  std::error_code ec;
  const auto canonical = std::filesystem::weakly_canonical(path, ec);
  const std::string key = (ec ? path : canonical).string();
  if (!visited.insert(key).second)
    return;
  pugi::xml_document document;
  if (!document.load_file(path.string().c_str()))
    return;
  for (const auto &entry :
       document.select_nodes("//flexcomp | //deformable/flex")) {
    const pugi::xml_node node = entry.node();
    const std::string name = node.attribute("name").as_string();
    if (name.empty())
      continue;
    if (const auto dof = node.attribute("dof")) {
      auto &settings = result[name];
      settings.dof = deformableDofFromName(dof.as_string());
      settings.hasDof = true;
      settings.planar = std::string_view(dof.as_string()) == "2d";
    }
  }
  for (const auto &entry : document.select_nodes("//include")) {
    const std::string file = entry.node().attribute("file").as_string();
    if (!file.empty())
      collectAuthoredFlexSettings(path.parent_path() / file, result, visited);
  }
}

// What the compiled model no longer says of its flexes. The elasticity is read
// as MuJoCo parses it, since a flex may inherit it from a <default>; the kind
// of freedom a flexcomp gives its vertices only the file says.
std::unordered_map<std::string, AuthoredFlexSettings>
authoredFlexSettings(const std::string &path) {
  std::unordered_map<std::string, AuthoredFlexSettings> result;
  std::unordered_set<std::string> visited;
  collectAuthoredFlexSettings(path, result, visited);
  mjSpec *spec = parseMujocoXml(path);
  if (!spec)
    return result;
  for (mjsElement *element = mjs_firstElement(spec, mjOBJ_FLEX); element;
       element = mjs_nextElement(spec, element)) {
    const mjsFlex *flex = mjs_asFlex(element);
    const mjString *name = mjs_getName(element);
    if (!flex || !name || name->empty())
      continue;
    auto &settings = result[*name];
    settings.young = static_cast<float>(flex->young);
    settings.poisson = static_cast<float>(flex->poisson);
    settings.thickness = std::max(0.0f, static_cast<float>(flex->thickness));
    settings.damping = static_cast<float>(flex->damping);
    settings.shear = static_cast<float>(flex->shear);
    settings.elastic2d = elastic2dFromMujoco(flex->elastic2d);
    if (flex->section == mjFLEXSECTION_BOX)
      settings.section = PhPhysicsDeformableSection::Box;
    settings.sectionSize = {static_cast<float>(flex->sectionsize[0]),
                            static_cast<float>(flex->sectionsize[1])};
  }
  mj_deleteSpec(spec);
  return result;
}

bool hasAuthoredKeyframe(const std::filesystem::path &path,
                         std::unordered_set<std::string> &visited) {
  std::error_code ec;
  const auto canonical = std::filesystem::weakly_canonical(path, ec);
  const std::string key = (ec ? path : canonical).string();
  if (!visited.insert(key).second)
    return false;
  pugi::xml_document document;
  if (!document.load_file(path.string().c_str()))
    return false;
  if (document.select_node("//keyframe/key"))
    return true;
  for (const auto &entry : document.select_nodes("//include")) {
    const std::string file = entry.node().attribute("file").as_string();
    if (!file.empty() &&
        hasAuthoredKeyframe(path.parent_path() / file, visited))
      return true;
  }
  return false;
}

bool hasAuthoredKeyframe(const std::string &path) {
  std::unordered_set<std::string> visited;
  return hasAuthoredKeyframe(std::filesystem::path(path), visited);
}

// MuJoCo is right handed and Z up, Phantom left handed and Y up: the two
// differ by swapping Y and Z, a mirror (every right-handed file comes in
// through one, see ph3dMirrorDepth). It is applied to every value as it is
// read, rather than at the root of the tree: a root transform leaves each
// node's own transform in MuJoCo's frame, and sends anything computed in world
// space (a gizmo drag, another backend's reading of a collider) off along the
// wrong axis.
//
// Points and directions swap. A rotation is conjugated by the mirror, which
// for a quaternion turns its axis the other way. An axial vector (a hinge's
// axis, a torque, an angular velocity) does too, so a hinge keeps its angle
// and a motor its sense. Triangles and tetrahedra swap two corners to keep
// facing out. MuJoCo's Z-axis capsule is Phantom's Y-axis one, and a box's
// extents swap with its frame. PhMujocoWorld writes back through the same
// mirror, so an imported model simulates as the file it came from.
template <typename T> PhVector3f toPhantom(const T *v) {
  return {static_cast<float>(v[0]), static_cast<float>(v[2]),
          static_cast<float>(v[1])};
}

template <typename T> PhVector3f toPhantomAxial(const T *v) {
  return -toPhantom(v);
}

// A point mjData gives in world space, in the frame of `body`. The body's pose
// comes from the same mjData: a jointed body's node stands at qpos0, so its
// world matrix and a keyframe's positions would disagree.
PhVector3f bodyLocalPoint(const mjData *data, int body,
                          const mjtNum *worldPoint) {
  mjtNum offset[3], local[3];
  mju_sub3(offset, worldPoint, data->xpos + 3 * body);
  mju_mulMatTVec3(local, data->xmat + 9 * body, offset);
  return toPhantom(local);
}

// Extents and inertia diagonals are stated along the frame's axes, so they
// follow the axes: the y and z components swap.
PhVector3f toPhantomExtents(float x, float y, float z) { return {x, z, y}; }

PhQuaternionf toPhantomRotation(const mjtNum *quat) {
  return {static_cast<float>(quat[0]), static_cast<float>(-quat[1]),
          static_cast<float>(-quat[3]), static_cast<float>(-quat[2])};
}

// The corner of a triangle or tetrahedron read in the k'th place.
constexpr int kRewound[4] = {0, 2, 1, 3};

bool looksLikeMjcf(const std::string &path) {
  std::ifstream file(path, std::ios::binary);
  if (!file)
    return false;
  std::string head(2048, '\0');
  file.read(head.data(), static_cast<std::streamsize>(head.size()));
  head.resize(static_cast<size_t>(file.gcount()));
  return head.find("<mujoco") != std::string::npos;
}

int geomAlbedoTexId(const mjModel *model, int geomIndex);

template <typename T> void appendKeyValue(std::string &key, const T &value) {
  static_assert(std::is_trivially_copyable_v<T>);
  key.append(reinterpret_cast<const char *>(&value), sizeof(value));
}

std::string geomShapeKey(const mjModel *model, int geomIndex) {
  std::string key;
  const int type = model->geom_type[geomIndex];
  appendKeyValue(key, type);
  if (type == mjGEOM_MESH || type == mjGEOM_SDF) {
    appendKeyValue(key, model->geom_dataid[geomIndex]);
  } else {
    for (int axis = 0; axis < 3; ++axis)
      appendKeyValue(key, model->geom_size[3 * geomIndex + axis]);
  }
  return key;
}

std::string geomVisualMeshKey(const mjModel *model, int geomIndex) {
  std::string key = geomShapeKey(model, geomIndex);
  if (model->geom_type[geomIndex] == mjGEOM_MESH ||
      model->geom_type[geomIndex] == mjGEOM_SDF)
    appendKeyValue(key, geomAlbedoTexId(model, geomIndex));
  return key;
}

std::string geomVisualMaterialKey(const mjModel *model, int geomIndex) {
  std::string key;
  const int material = model->geom_matid[geomIndex];
  appendKeyValue(key, material);
  const bool usesMesh = model->geom_type[geomIndex] == mjGEOM_MESH;
  appendKeyValue(key, usesMesh);
  appendKeyValue(key, geomAlbedoTexId(model, geomIndex));
  if (material < 0) {
    for (int channel = 0; channel < 4; ++channel)
      appendKeyValue(key, model->geom_rgba[4 * geomIndex + channel]);
  } else if (model->geom_type[geomIndex] == mjGEOM_PLANE &&
             model->mat_texuniform[material]) {
    appendKeyValue(key, model->geom_size[3 * geomIndex]);
    appendKeyValue(key, model->geom_size[3 * geomIndex + 1]);
  }
  return key;
}

std::string geomPhysicsMaterialKey(const mjModel *model, int geomIndex) {
  std::string key;
  appendKeyValue(key, model->geom_condim[geomIndex]);
  appendKeyValue(key, model->geom_gap[geomIndex]);
  appendKeyValue(key, model->geom_priority[geomIndex]);
  appendKeyValue(key, model->geom_adhesion[geomIndex]);
  for (int value = 0; value < 3; ++value)
    appendKeyValue(key, model->geom_friction[3 * geomIndex + value]);
  for (int value = 0; value < mjNREF; ++value)
    appendKeyValue(key, model->geom_solref[mjNREF * geomIndex + value]);
  for (int value = 0; value < mjNIMP; ++value)
    appendKeyValue(key, model->geom_solimp[mjNIMP * geomIndex + value]);
  return key;
}

// Whether the pose `data` is in moves a flex's vertices on the joints of their
// own bodies, as a keyframe may. Where the bodies they are welded to carry them
// is not a deformation the model starts with, but the pose of those bodies.
bool startsDeformed(const mjModel *model, const mjData *data, int flex) {
  if (model->flex_interp[flex] != 0)
    return false;
  for (int vertex = 0; vertex < model->flex_vertnum[flex]; ++vertex) {
    const int body = model->flex_vertbodyid[model->flex_vertadr[flex] + vertex];
    if (model->body_jntnum[body] != 3)
      continue;
    for (int i = 0; i < 3; ++i) {
      const int joint = model->body_jntadr[body] + i;
      const int qpos = model->jnt_qposadr[joint];
      if (model->jnt_type[joint] == mjJNT_SLIDE &&
          data->qpos[qpos] != model->qpos0[qpos])
        return true;
    }
  }
  return false;
}

// Where a flex's vertices are in the pose the model was compiled in, which is
// the one its edges, elements and bends are at rest in.
std::vector<PhVector3f> flexRestVertices(const mjModel *model, int flex) {
  std::vector<PhVector3f> vertices;
  mjData *rest = mj_makeData(model);
  if (!rest)
    return vertices;
  mj_kinematics(model, rest);
  mj_comPos(model, rest);
  mj_flex(model, rest);
  const int count = model->flex_vertnum[flex];
  vertices.reserve(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i)
    vertices.push_back(
        toPhantom(rest->flexvert_xpos + 3 * (model->flex_vertadr[flex] + i)));
  mj_deleteData(rest);
  return vertices;
}

// How MuJoCo enforces a joint or tendon limit, or a tendon's friction, when the
// model says anything other than the default. Those that say the same thing
// share one resource: a model with a thousand joints states a handful of
// distinct limits.
class LimitSettings {
public:
  PhRef<PhPhysicsSettingsResource> get(const mjtNum *solref,
                                       const mjtNum *solimp) {
    mjtNum defaultSolref[mjNREF];
    mjtNum defaultSolimp[mjNIMP];
    mj_defaultSolRefImp(defaultSolref, defaultSolimp);
    if (std::equal(solref, solref + mjNREF, defaultSolref) &&
        std::equal(solimp, solimp + mjNIMP, defaultSolimp))
      return {};
    std::string key;
    for (int i = 0; i < mjNREF; ++i)
      appendKeyValue(key, solref[i]);
    for (int i = 0; i < mjNIMP; ++i)
      appendKeyValue(key, solimp[i]);
    auto &settings = _bySignature[key];
    if (!settings) {
      settings = std::make_shared<PhMujocoConstraintSettingsResource>();
      settings->setId("mjlimit_shared_" + std::to_string(_bySignature.size()));
      settings->setTimeConstant(static_cast<float>(solref[0]));
      settings->setDampingRatio(static_cast<float>(solref[1]));
      settings->setMinImpedance(static_cast<float>(solimp[0]));
      settings->setMaxImpedance(static_cast<float>(solimp[1]));
      settings->setImpedanceWidth(static_cast<float>(solimp[2]));
      settings->setImpedanceMidpoint(static_cast<float>(solimp[3]));
      settings->setImpedancePower(static_cast<float>(solimp[4]));
    }
    return PhRef<PhPhysicsSettingsResource>(settings);
  }

private:
  std::unordered_map<std::string,
                     std::shared_ptr<PhMujocoConstraintSettingsResource>>
      _bySignature;
};

// The plugin instances a model declares, one resource each. Whatever names an
// instance takes the same resource, so the instance stays one.
class PluginSettings {
public:
  PhRef<PhPhysicsSettingsResource> get(const mjModel *model, int instance) {
    if (instance < 0 || instance >= model->nplugin)
      return {};
    auto &settings = _byInstance[instance];
    if (!settings) {
      const mjpPlugin *plugin = mjp_getPluginAtSlot(model->plugin[instance]);
      if (!plugin)
        return {};
      settings = std::make_shared<PhMujocoPluginSettingsResource>();
      settings->setId("mjplugin_" + std::to_string(instance));
      settings->setPlugin(plugin->name);
      std::map<std::string, std::string> config;
      for (int i = 0; i < plugin->nattribute; ++i) {
        const char *value =
            mj_getPluginConfig(model, instance, plugin->attributes[i]);
        if (value && *value)
          config[plugin->attributes[i]] = value;
      }
      settings->setConfig(config);
    }
    return PhRef<PhPhysicsSettingsResource>(settings);
  }

  // An actuator plugin integrates state of its own for each actuator.
  void setActivations(int instance, int count) {
    if (const auto it = _byInstance.find(instance); it != _byInstance.end())
      it->second->setActivations(count);
  }

private:
  std::unordered_map<int, std::shared_ptr<PhMujocoPluginSettingsResource>>
      _byInstance;
};

// The spring MuJoCo runs along a tendon. The rest band is read compiled: a
// model that leaves it out means "the length it has at rest", which only the
// compiler knows.
void importTendonSpring(const mjModel *model, int tendon,
                        PhTendonComponent3d &component, LimitSettings &limits) {
  component.setSettings(limits.get(model->tendon_solref_lim + mjNREF * tendon,
                                   model->tendon_solimp_lim + mjNIMP * tendon));
  component.setStiffness(static_cast<float>(model->tendon_stiffness[tendon]));
  component.setDamping(static_cast<float>(model->tendon_damping[tendon]));
  component.setSpringMinLength(
      static_cast<float>(model->tendon_lengthspring[2 * tendon]));
  component.setSpringMaxLength(
      static_cast<float>(model->tendon_lengthspring[2 * tendon + 1]));
  component.setSpringYield(
      static_cast<float>(model->tendon_springyield[tendon]));
}

// The ellipsoid MuJoCo's fluid model reads a geom as: a sphere, capsule or
// cylinder by its radius and half length, anything else by its size.
PhVector3f fluidSemiAxes(const mjModel *model, int geom) {
  const auto s0 = static_cast<float>(model->geom_size[3 * geom]);
  const auto s1 = static_cast<float>(model->geom_size[3 * geom + 1]);
  const auto s2 = static_cast<float>(model->geom_size[3 * geom + 2]);
  switch (model->geom_type[geom]) {
  case mjGEOM_SPHERE:
    return toPhantomExtents(s0, s0, s0);
  case mjGEOM_CAPSULE:
    return toPhantomExtents(s0, s0, s1 + s0);
  case mjGEOM_CYLINDER:
    return toPhantomExtents(s0, s0, s1);
  default:
    return toPhantomExtents(s0, s1, s2);
  }
}

// Set a node's local pose in place. Never assign a whole PhTransform to a node
// (that would copy a null parent and sever the hierarchy linkage).
void setLocalPose(PhNode3d &node, const mjtNum *pos, const mjtNum *quat) {
  node.transform().setPosition(toPhantom(pos));
  node.transform().setRotation(toPhantomRotation(quat));
}

// Visual mesh in the engine's canonical (Y-up) frame. Orientation is reconciled
// by the caller applying the axis-fix rotation to the visual node.
std::shared_ptr<PhMesh3dResource> makeVisualMesh(int geomType,
                                                 const mjtNum *size) {
  const auto s0 = static_cast<float>(size[0]);
  const auto s1 = static_cast<float>(size[1]);
  const auto s2 = static_cast<float>(size[2]);
  switch (geomType) {
  case mjGEOM_BOX:
    // Extents follow the frame's axes, which the basis change permutes.
    return std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(2 * s0, 2 * s2, 2 * s1));
  case mjGEOM_SPHERE:
    return std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeSphereGeometry(s0));
  case mjGEOM_CAPSULE:
    return std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeCapsuleGeometry(s0, 2 * s1));
  case mjGEOM_CYLINDER:
    return std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeCylinderGeometry(s0, 2 * s1));
  case mjGEOM_ELLIPSOID:
    return std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeEllipsoidGeometry(s0, s2, s1));
  case mjGEOM_PLANE:
    return std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(2 * (s0 > 0 ? s0 : 25.0f),
                                             2 * (s1 > 0 ? s1 : 25.0f)));
  default:
    return nullptr; // mesh / hfield -> later phase
  }
}

// Collision shape matching the geom. `size` follows MuJoCo's geom_size.
std::shared_ptr<PhCollisionShapeResource>
makeCollisionShape(int geomType, const mjtNum *size) {
  const auto s0 = static_cast<float>(size[0]);
  const auto s1 = static_cast<float>(size[1]);
  const auto s2 = static_cast<float>(size[2]);
  auto shape = std::make_shared<PhCollisionShapeResource>();
  switch (geomType) {
  case mjGEOM_BOX:
    shape->setShapeType(PhCollisionShapeType::Box);
    shape->setHalfExtents(toPhantomExtents(s0, s1, s2));
    break;
  case mjGEOM_SPHERE:
    shape->setShapeType(PhCollisionShapeType::Sphere);
    shape->setRadius(s0);
    break;
  case mjGEOM_CAPSULE:
    shape->setShapeType(PhCollisionShapeType::Capsule);
    shape->setRadius(s0);
    shape->setHeight(2 * (s1 + s0)); // MJCF halflen = height/2 - radius = s1
    break;
  case mjGEOM_CYLINDER:
    shape->setShapeType(PhCollisionShapeType::Cylinder);
    shape->setRadius(s0);
    shape->setHeight(2 * s1);
    break;
  case mjGEOM_ELLIPSOID:
    shape->setShapeType(PhCollisionShapeType::Ellipsoid);
    shape->setHalfExtents(toPhantomExtents(s0, s1, s2));
    break;
  case mjGEOM_PLANE:
    // Infinite half-space. Stated in Phantom's frame (surface normal +Y), the
    // basis change on the collider having turned MuJoCo's +Z into it, so the
    // extents swap accordingly.
    shape->setShapeType(PhCollisionShapeType::Plane);
    shape->setHalfExtents(
        {s0 > 0 ? s0 : 25.0f, s2 > 0 ? s2 : 0.05f, s1 > 0 ? s1 : 25.0f});
    break;
  default:
    return nullptr; // hfield / sdf -> later phase
  }
  return shape;
}

struct CubeAtlasUv {
  int face = 0;
  float u = 0.5f;
  float v = 0.5f;
};

int cubeFace(const float *p) {
  const float x = p[0], y = p[1], z = p[2];
  const float ax = std::abs(x), ay = std::abs(y), az = std::abs(z);
  if (ax >= ay && ax >= az)
    return x >= 0.0f ? 0 : 1;
  if (ay >= az)
    return y >= 0.0f ? 2 : 3;
  return z >= 0.0f ? 4 : 5;
}

// Match OpenGL cube-map coordinates in MuJoCo's classic renderer. The model's
// face data is stored in +X,-X,+Y,-Y,+Z,-Z order. `v` is converted from
// OpenGL's bottom-left convention to the top-left convention used by Phantom's
// 2D textures.
CubeAtlasUv cubeAtlasUv(const float *p, int face) {
  const float x = p[0], y = p[1], z = p[2];
  CubeAtlasUv out;
  float sc = 0.0f, tc = 0.0f, major = 1.0f;
  out.face = face;
  switch (face) {
  case 0:
    major = std::max(std::abs(x), 1e-12f);
    sc = -z;
    tc = -y;
    break;
  case 1:
    major = std::max(std::abs(x), 1e-12f);
    sc = z;
    tc = -y;
    break;
  case 2:
    major = std::max(std::abs(y), 1e-12f);
    sc = x;
    tc = z;
    break;
  case 3:
    major = std::max(std::abs(y), 1e-12f);
    sc = x;
    tc = -z;
    break;
  case 4:
    major = std::max(std::abs(z), 1e-12f);
    sc = x;
    tc = -y;
    break;
  default:
    major = std::max(std::abs(z), 1e-12f);
    sc = -x;
    tc = -y;
    break;
  }
  out.u = std::clamp(0.5f * (sc / major + 1.0f), 0.0f, 1.0f);
  out.v = std::clamp(0.5f * (1.0f - tc / major), 0.0f, 1.0f);
  return out;
}

PhVector2f atlasUv(const CubeAtlasUv &uv, int faceSize) {
  constexpr int columns = 3;
  constexpr int rows = 2;
  const int tileSize = faceSize + 2;
  const int atlasWidth = columns * tileSize;
  const int atlasHeight = rows * tileSize;
  const int tileX = (uv.face % columns) * tileSize;
  const int tileY = (uv.face / columns) * tileSize;
  const float x = static_cast<float>(tileX + 1) +
                  uv.u * static_cast<float>(std::max(faceSize - 1, 0));
  const float y = static_cast<float>(tileY + 1) +
                  uv.v * static_cast<float>(std::max(faceSize - 1, 0));
  return {(x + 0.5f) / static_cast<float>(atlasWidth),
          (y + 0.5f) / static_cast<float>(atlasHeight)};
}

bool isCubeTexture(const mjModel *m, int texId) {
  return texId >= 0 && texId < m->ntex &&
         (m->tex_type[texId] == mjTEXTURE_CUBE ||
          m->tex_type[texId] == mjTEXTURE_SKYBOX);
}

// Convert a MuJoCo mesh (compiled vertices/faces) into a Phantom mesh, with
// smooth per-vertex normals accumulated from the faces. Cube textures are
// flattened to a guarded 3x2 atlas, so their direction coordinates are emitted
// here as ordinary 2D UVs.
std::shared_ptr<PhMesh3dResource>
buildMeshFromModel(const mjModel *m, int meshId, int textureId = -1) {
  if (meshId < 0 || meshId >= m->nmesh)
    return nullptr;
  const int vadr = m->mesh_vertadr[meshId];
  const int vnum = m->mesh_vertnum[meshId];
  const int fadr = m->mesh_faceadr[meshId];
  const int fnum = m->mesh_facenum[meshId];
  if (vnum <= 0 || fnum <= 0)
    return nullptr;

  // Positions and smooth per-vertex normals on the shared vertex set.
  std::vector<PhMesh3d::Vertex> verts(static_cast<size_t>(vnum));
  for (int i = 0; i < vnum; ++i) {
    // Vertices are points in the geom's frame, so they take the basis change
    // like any other local value.
    const float *p = m->mesh_vert + 3 * (vadr + i);
    verts[static_cast<size_t>(i)].position = toPhantom(p);
    verts[static_cast<size_t>(i)].normal = {0.0f, 0.0f, 0.0f};
    verts[static_cast<size_t>(i)].color = {1.0f, 1.0f, 1.0f, 1.0f};
    verts[static_cast<size_t>(i)].texCoord = {0.0f, 0.0f};
  }
  for (int f = 0; f < fnum; ++f) {
    const int *face = m->mesh_face + 3 * (fadr + f);
    const PhVector3f &a = verts[static_cast<uint32_t>(face[0])].position;
    const PhVector3f n =
        (verts[static_cast<uint32_t>(face[kRewound[1]])].position - a)
            .cross(verts[static_cast<uint32_t>(face[kRewound[2]])].position -
                   a);
    for (int k = 0; k < 3; ++k)
      verts[static_cast<uint32_t>(face[k])].normal =
          verts[static_cast<uint32_t>(face[k])].normal + n;
  }
  for (auto &v : verts)
    v.normal = v.normal.squaredNorm() > 1e-12f ? v.normal.normalized()
                                               : PhVector3f{0.0f, 1.0f, 0.0f};

  // MuJoCo indexes texcoords per face-corner, independently of vertices, so a
  // vertex can carry different UVs on different faces. Expand to per-corner
  // vertices when the mesh is textured; otherwise keep the shared index buffer.
  const int tcadr = m->mesh_texcoordadr[meshId];
  const bool cubeMapped = isCubeTexture(m, textureId);
  const bool hasUv = tcadr >= 0 || cubeMapped;
  const int cubeFaceSize =
      cubeMapped ? std::max(m->tex_width[textureId], 1) : 0;

  auto mesh = std::make_shared<PhMesh3d>();
  std::vector<uint32_t> indices(static_cast<size_t>(fnum) * 3);
  if (hasUv) {
    std::vector<PhMesh3d::Vertex> expanded(static_cast<size_t>(fnum) * 3);
    for (int f = 0; f < fnum; ++f) {
      const int *face = m->mesh_face + 3 * (fadr + f);
      const int *ftc =
          cubeMapped ? nullptr : m->mesh_facetexcoord + 3 * (fadr + f);
      int cubeFaceIndex = -1;
      if (cubeMapped) {
        float centroid[3] = {};
        for (int k = 0; k < 3; ++k) {
          const float *p = m->mesh_vert + 3 * (vadr + face[k]);
          centroid[0] += p[0];
          centroid[1] += p[1];
          centroid[2] += p[2];
        }
        cubeFaceIndex = cubeFace(centroid);
      }
      for (int k = 0; k < 3; ++k) {
        const size_t out = static_cast<size_t>(3 * f + k);
        const int corner = kRewound[k];
        PhMesh3d::Vertex v = verts[static_cast<uint32_t>(face[corner])];
        if (cubeMapped) {
          const float *p = m->mesh_vert + 3 * (vadr + face[corner]);
          v.texCoord = atlasUv(cubeAtlasUv(p, cubeFaceIndex), cubeFaceSize);
        } else {
          const float *t = m->mesh_texcoord + 2 * (tcadr + ftc[corner]);
          // MuJoCo already flips V into top-left origin at mesh load (and
          // stores texture rows top-to-bottom), which is the convention the
          // renderer samples with -- so the texcoords are used as-is.
          v.texCoord = {t[0], t[1]};
        }
        expanded[out] = v;
        indices[out] = static_cast<uint32_t>(out);
      }
    }
    mesh->setVertexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(expanded.data()),
                    expanded.size() * sizeof(PhMesh3d::Vertex)),
        static_cast<uint32_t>(expanded.size()));
  } else {
    for (int f = 0; f < fnum; ++f) {
      const int *face = m->mesh_face + 3 * (fadr + f);
      for (int k = 0; k < 3; ++k)
        indices[static_cast<size_t>(3 * f + k)] =
            static_cast<uint32_t>(face[kRewound[k]]);
    }
    mesh->setVertexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(verts.data()),
                    verts.size() * sizeof(PhMesh3d::Vertex)),
        static_cast<uint32_t>(vnum));
  }
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  PhMesh3d::PhSubMesh3d sub;
  sub.indexCount = static_cast<uint32_t>(indices.size());
  mesh->addSubMesh(sub);

  auto resource = std::make_shared<PhMesh3dResource>(std::move(mesh));
  return resource;
}

// Collide a mesh geom against its own geometry. The shape carries the mesh, and
// the backend builds the convex hull from it -- a bounding box would let a
// concave or slender part collide at visibly wrong places.
std::shared_ptr<PhCollisionShapeResource>
makeMeshShape(const mjModel *m, int meshId,
              std::shared_ptr<PhMesh3dResource> mesh,
              bool triangleMesh = false) {
  if (meshId < 0 || meshId >= m->nmesh || !mesh)
    return nullptr;
  auto shape = std::make_shared<PhCollisionShapeResource>();
  shape->setShapeType(triangleMesh ? PhCollisionShapeType::TriangleMesh
                                   : PhCollisionShapeType::ConvexHull);
  shape->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
  return shape;
}

std::shared_ptr<PhTactileSensorComponent3d>
makeTactileSensor(const mjModel *model, int sensorIndex) {
  if (model->sensor_type[sensorIndex] != mjSENS_TACTILE)
    return nullptr;
  const int meshId = model->sensor_objid[sensorIndex];
  if (meshId < 0 || meshId >= model->nmesh)
    return nullptr;
  const int vertexAddress = model->mesh_vertadr[meshId];
  const int vertexCount = model->mesh_vertnum[meshId];
  if (vertexCount <= 0)
    return nullptr;

  auto sensor = std::make_shared<PhTactileSensorComponent3d>();
  sensor->setId("mjsensor_" + std::to_string(sensorIndex));
  if (const char *name = mj_id2name(model, mjOBJ_SENSOR, sensorIndex))
    sensor->setName(name);

  std::vector<PhVector3f> positions;
  positions.reserve(static_cast<size_t>(vertexCount));
  for (int vertex = 0; vertex < vertexCount; ++vertex) {
    const float *value = model->mesh_vert + 3 * (vertexAddress + vertex);
    positions.push_back(toPhantom(value));
  }
  sensor->setTaxelPositions(std::move(positions));

  const int normalAddress = model->mesh_normaladr[meshId];
  const int normalCount = model->mesh_normalnum[meshId];
  const bool hasFrame = normalCount == 3 * vertexCount;
  const int stride = hasFrame ? 9 : 3;
  std::vector<PhVector3f> normals;
  std::vector<PhVector3f> tangent1;
  std::vector<PhVector3f> tangent2;
  if (normalAddress >= 0 && normalCount >= vertexCount) {
    normals.reserve(static_cast<size_t>(vertexCount));
    if (hasFrame) {
      tangent1.reserve(static_cast<size_t>(vertexCount));
      tangent2.reserve(static_cast<size_t>(vertexCount));
    }
    const float *source = model->mesh_normal + 3 * normalAddress;
    for (int vertex = 0; vertex < vertexCount; ++vertex) {
      const float *normal = source + stride * vertex;
      normals.push_back(toPhantom(normal));
      if (hasFrame) {
        tangent1.push_back(toPhantom(normal + 3));
        tangent2.push_back(toPhantom(normal + 6));
      }
    }
  }
  sensor->setTaxelNormals(std::move(normals));
  sensor->setTaxelTangent1(std::move(tangent1));
  sensor->setTaxelTangent2(std::move(tangent2));

  const int faceAddress = model->mesh_faceadr[meshId];
  const int faceCount = model->mesh_facenum[meshId];
  std::vector<uint32_t> triangles;
  triangles.reserve(static_cast<size_t>(std::max(faceCount, 0)) * 3);
  for (int face = 0; face < faceCount; ++face)
    for (int corner = 0; corner < 3; ++corner)
      triangles.push_back(static_cast<uint32_t>(
          model->mesh_face[3 * (faceAddress + face) + kRewound[corner]]));
  sensor->setTriangles(std::move(triangles));
  return sensor;
}

// Bounding box of a mesh's vertices, the fallback when its geometry is not
// available to collide against.
std::shared_ptr<PhCollisionShapeResource> makeMeshAabbBox(const mjModel *m,
                                                          int meshId) {
  if (meshId < 0 || meshId >= m->nmesh)
    return nullptr;
  const int vadr = m->mesh_vertadr[meshId];
  const int vnum = m->mesh_vertnum[meshId];
  if (vnum <= 0)
    return nullptr;
  float lo[3] = {1e30f, 1e30f, 1e30f};
  float hi[3] = {-1e30f, -1e30f, -1e30f};
  for (int i = 0; i < vnum; ++i) {
    const float *p = m->mesh_vert + 3 * (vadr + i);
    const PhVector3f phantom = toPhantom(p);
    for (int k = 0; k < 3; ++k) {
      lo[k] = std::min(lo[k], phantom[k]);
      hi[k] = std::max(hi[k], phantom[k]);
    }
  }
  auto shape = std::make_shared<PhCollisionShapeResource>();
  shape->setShapeType(PhCollisionShapeType::Box);
  shape->setHalfExtents({std::max((hi[0] - lo[0]) * 0.5f, 0.001f),
                         std::max((hi[1] - lo[1]) * 0.5f, 0.001f),
                         std::max((hi[2] - lo[2]) * 0.5f, 0.001f)});
  return shape;
}

// Material values from the compiled MuJoCo model, or the geom/flex defaults
// when no material is assigned.
int materialAlbedoTexId(const mjModel *m, int matId);
int materialTextureId(const mjModel *m, int matId, mjtTextureRole role);

void applyMaterialParameters(PhPbrMaterial3dResource &material,
                             const mjModel *model, int materialId,
                             const float *rgba) {
  const float emission =
      materialId >= 0 ? model->mat_emission[materialId] : 0.0f;
  const float specular =
      materialId >= 0 ? model->mat_specular[materialId] : 0.5f;
  const float shininess =
      materialId >= 0 ? model->mat_shininess[materialId] : 0.5f;
  const float reflectance =
      materialId >= 0 ? model->mat_reflectance[materialId] : 0.0f;
  const float metallic =
      materialId >= 0 ? model->mat_metallic[materialId] : -1.0f;
  const float authoredRoughness =
      materialId >= 0 ? model->mat_roughness[materialId] : -1.0f;

  const bool hasOrmMap =
      materialTextureId(model, materialId, mjTEXROLE_ORM) >= 0;
  const bool hasMetalnessMap =
      hasOrmMap ||
      materialTextureId(model, materialId, mjTEXROLE_METALLIC) >= 0;
  const bool hasRoughnessMap =
      hasOrmMap ||
      materialTextureId(model, materialId, mjTEXROLE_ROUGHNESS) >= 0;
  const bool hasEmissionMap =
      materialTextureId(model, materialId, mjTEXROLE_EMISSIVE) >= 0;
  const bool usesPbr = metallic >= 0.0f || authoredRoughness >= 0.0f ||
                       hasMetalnessMap || hasRoughnessMap;

  material.setBaseMetalness(metallic >= 0.0f ? metallic
                                             : (hasMetalnessMap ? 1.0f : 0.0f));
  float roughness = authoredRoughness;
  if (roughness < 0.0f) {
    if (hasRoughnessMap) {
      roughness = 1.0f;
    } else {
      const float phongExponent = std::max(shininess, 0.0f) * 128.0f;
      roughness = std::sqrt(2.0f / (phongExponent + 2.0f));
    }
  }
  if (!usesPbr)
    material.setSpecularWeight(specular);
  material.setSpecularRoughness(roughness);
  // MuJoCo's legacy reflectance is a planar-reflection effect. OpenPBR has no
  // direct equivalent, so a coat is the closest local-surface approximation;
  // MuJoCo itself ignores reflectance when a PBR material is selected.
  material.setCoatWeight(usesPbr ? 0.0f : reflectance);
  material.setCoatRoughness(roughness);
  material.setEmissionColor(hasEmissionMap
                                ? PhColor(1.0f, 1.0f, 1.0f, 1.0f)
                                : PhColor(rgba[0], rgba[1], rgba[2], 1.0f));
  material.setEmissionLuminance(
      emission > 0.0f ? emission : (hasEmissionMap ? 1.0f : 0.0f));
}

std::shared_ptr<PhPbrMaterial3dResource> makeGeomMaterial(const mjModel *m,
                                                          int geomIndex) {
  const int matId = m->geom_matid[geomIndex];
  const float *rgba =
      matId >= 0 ? m->mat_rgba + 4 * matId : m->geom_rgba + 4 * geomIndex;
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(rgba[0], rgba[1], rgba[2], rgba[3]));
  applyMaterialParameters(*material, m, matId, rgba);
  if (matId >= 0) {
    PhVector2f uvScale{m->mat_texrepeat[2 * matId],
                       m->mat_texrepeat[2 * matId + 1]};
    const int textureId = materialAlbedoTexId(m, matId);
    if (textureId >= 0 && m->tex_type[textureId] == mjTEXTURE_2D &&
        m->mat_texuniform[matId] && m->geom_type[geomIndex] == mjGEOM_PLANE) {
      const float halfWidth = m->geom_size[3 * geomIndex] > 0.0
                                  ? m->geom_size[3 * geomIndex]
                                  : 25.0f;
      const float halfDepth = m->geom_size[3 * geomIndex + 1] > 0.0
                                  ? m->geom_size[3 * geomIndex + 1]
                                  : 25.0f;
      uvScale.x() *= 2.0f * halfWidth;
      uvScale.y() *= 2.0f * halfDepth;
    }
    material->setUvScale(uvScale);
  }
  // A geom rgba with alpha below one (MJCF's translucent walls) blends: mark
  // the material transparent so it renders in the alpha pass rather than
  // opaque.
  if (rgba[3] < 1.0f)
    material->setTransparent(true);
  // Mesh geoms are solid, closed surfaces (e.g. a thin card whose far side
  // would otherwise show through); render them single-sided. Primitives stay
  // double-sided so an open plane is visible from both sides.
  if (m->geom_type[geomIndex] == mjGEOM_MESH)
    material->setDoubleSided(false);
  return material;
}

// The material a flex is drawn with. MuJoCo 4 gives each element its own; a
// deformable here is one mesh with one material, so it takes its first
// element's, as MuJoCo's own island view does.
int flexMaterialIndex(const mjModel *m, int flexIndex) {
  return m->flex_elemnum[flexIndex] > 0
             ? m->flex_matid[m->flex_elemadr[flexIndex]]
             : -1;
}

std::shared_ptr<PhPbrMaterial3dResource> makeFlexMaterial(const mjModel *m,
                                                          int flexIndex) {
  const int matId = flexMaterialIndex(m, flexIndex);
  const float *rgba =
      matId >= 0 ? m->mat_rgba + 4 * matId : m->flex_rgba + 4 * flexIndex;
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(rgba[0], rgba[1], rgba[2], rgba[3]));
  applyMaterialParameters(*material, m, matId, rgba);
  material->setDoubleSided(false);
  if (matId >= 0)
    material->setUvScale(
        {m->mat_texrepeat[2 * matId], m->mat_texrepeat[2 * matId + 1]});
  if (rgba[3] < 1.0f)
    material->setTransparent(true);
  return material;
}

std::vector<std::shared_ptr<PhMesh3dResource>>
buildFlexMeshes(const mjModel *model, mjData *data) {
  std::vector<std::shared_ptr<PhMesh3dResource>> result(
      static_cast<size_t>(model->nflex));
  if (model->nflex == 0)
    return result;

  mjvScene scene;
  mjvOption option;
  mjvPerturb perturb;
  mjvCamera camera;
  mjv_defaultScene(&scene);
  mjv_defaultOption(&option);
  mjv_defaultPerturb(&perturb);
  mjv_defaultCamera(&camera);
  option.flags[mjVIS_FLEXFACE] = 0;
  option.flags[mjVIS_FLEXSKIN] = 1;
  mjv_makeScene(model, &scene,
                std::max(1000, static_cast<int>(model->ngeom + model->nflex)));
  mjv_updateScene(model, data, &option, &perturb, &camera, mjCAT_ALL, &scene);

  for (int f = 0; f < model->nflex; ++f) {
    const int faceCount = scene.flexfaceused[f];
    if (faceCount <= 0)
      continue;
    const int faceAddress = scene.flexfaceadr[f];
    std::vector<PhMesh3d::Vertex> vertices(static_cast<size_t>(faceCount) * 3);
    std::vector<uint32_t> indices(vertices.size());
    for (int face = 0; face < faceCount; ++face) {
      for (int corner = 0; corner < 3; ++corner) {
        const size_t destination = static_cast<size_t>(face) * 3 + corner;
        const size_t source =
            static_cast<size_t>(faceAddress + face) * 9 + kRewound[corner] * 3;
        const float *position = scene.flexface + source;
        const float *normal = scene.flexnormal + source;
        auto &vertex = vertices[destination];
        vertex.position = toPhantom(position);
        vertex.normal = toPhantom(normal);
        if (scene.flextexcoord && model->flex_texcoordadr[f] >= 0) {
          const size_t textureSource =
              static_cast<size_t>(faceAddress + face) * 6 +
              kRewound[corner] * 2;
          vertex.texCoord = {scene.flextexcoord[textureSource],
                             scene.flextexcoord[textureSource + 1]};
        }
        indices[destination] = static_cast<uint32_t>(destination);
      }
    }

    auto mesh = std::make_shared<PhMesh3d>();
    mesh->setVertexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                    vertices.size() * sizeof(PhMesh3d::Vertex)),
        static_cast<uint32_t>(vertices.size()));
    mesh->setIndexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                    indices.size() * sizeof(uint32_t)),
        static_cast<uint32_t>(indices.size()));
    PhMesh3d::PhSubMesh3d subMesh;
    subMesh.indexCount = static_cast<uint32_t>(indices.size());
    mesh->addSubMesh(subMesh);

    auto resource = std::make_shared<PhMesh3dResource>(std::move(mesh));
    result[static_cast<size_t>(f)] = std::move(resource);
  }

  mjv_freeScene(&scene);
  return result;
}

// The albedo texture a material samples, or -1. MuJoCo uses cube maps as
// ordinary surface textures too; those are flattened into a 2D atlas below.
int materialTextureId(const mjModel *m, int matId, mjtTextureRole role) {
  if (matId < 0 || matId >= m->nmat)
    return -1;
  const int texId = m->mat_texid[matId * mjNTEXROLE + role];
  return texId >= 0 && texId < m->ntex ? texId : -1;
}

int materialAlbedoTexId(const mjModel *m, int matId) {
  int texId = materialTextureId(m, matId, mjTEXROLE_RGB);
  if (texId < 0)
    texId = materialTextureId(m, matId, mjTEXROLE_RGBA);
  if (texId < 0)
    return texId;
  const int type = m->tex_type[texId];
  if (type != mjTEXTURE_2D && type != mjTEXTURE_CUBE &&
      type != mjTEXTURE_SKYBOX)
    return -1;
  return texId;
}

int geomAlbedoTexId(const mjModel *m, int geomIndex) {
  return materialAlbedoTexId(m, m->geom_matid[geomIndex]);
}

int flexAlbedoTexId(const mjModel *m, int flexIndex) {
  return materialAlbedoTexId(m, flexMaterialIndex(m, flexIndex));
}

// MuJoCo hides geoms in groups 3+ by convention (they carry collision geometry
// that overlaps the visual geoms). Rendering them z-fights with, and hides, the
// real surfaces, so they get a collider but no visual mesh.
bool isRenderableGeom(const mjModel *m, int geomIndex) {
  return m->geom_group[geomIndex] < 3;
}

// Lift a MuJoCo texture (decoded into the model) into an engine image. Cube
// faces are stored consecutively by MuJoCo; flatten them into a guarded 3x2
// atlas because Phantom's PBR material currently samples Texture2D.
std::shared_ptr<PhImage> buildTextureImage(const mjModel *m, int texId) {
  const int w = m->tex_width[texId];
  const int h = m->tex_height[texId];
  const int nch = m->tex_nchannel[texId];
  if (w <= 0 || h <= 0 || (nch != 1 && nch != 3 && nch != 4))
    return nullptr;
  const auto format = nch == 1   ? PhPixelFormat::R8
                      : nch == 4 ? PhPixelFormat::RGBA8
                                 : PhPixelFormat::RGB8;
  if (isCubeTexture(m, texId)) {
    const bool repeatedFace = h == w;
    if (!repeatedFace && h < 6 * w)
      return nullptr;
    constexpr int columns = 3;
    constexpr int rows = 2;
    const int tileSize = w + 2;
    auto image =
        std::make_shared<PhImage>(columns * tileSize, rows * tileSize, format);
    const uint8_t *source = m->tex_data + m->tex_adr[texId];
    uint8_t *destination = image->data();
    const int destinationWidth = image->width();
    const size_t faceBytes =
        static_cast<size_t>(w) * static_cast<size_t>(w) * nch;
    for (int face = 0; face < 6; ++face) {
      const uint8_t *faceSource =
          source + (repeatedFace ? 0 : static_cast<size_t>(face) * faceBytes);
      const int tileX = (face % columns) * tileSize;
      const int tileY = (face / columns) * tileSize;
      // Duplicate the edge texels into a one-pixel guard. Linear sampling at a
      // cube edge then stays on that face instead of bleeding from its atlas
      // neighbour.
      for (int y = -1; y <= w; ++y) {
        const int sourceY = std::clamp(y, 0, w - 1);
        for (int x = -1; x <= w; ++x) {
          const int sourceX = std::clamp(x, 0, w - 1);
          const size_t sourceOffset =
              (static_cast<size_t>(sourceY) * w + sourceX) * nch;
          const size_t destinationOffset =
              (static_cast<size_t>(tileY + y + 1) * destinationWidth + tileX +
               x + 1) *
              nch;
          std::memcpy(destination + destinationOffset,
                      faceSource + sourceOffset, static_cast<size_t>(nch));
        }
      }
    }
    return image;
  }
  auto image = std::make_shared<PhImage>(w, h, format);
  std::memcpy(image->data(), m->tex_data + m->tex_adr[texId],
              static_cast<size_t>(w) * static_cast<size_t>(h) *
                  static_cast<size_t>(nch));
  return image;
}

std::shared_ptr<PhImage> buildBaseColorOpacityImage(const mjModel *model,
                                                    int materialId) {
  const int opacityId = materialTextureId(model, materialId, mjTEXROLE_OPACITY);
  if (opacityId < 0)
    return nullptr;
  const int colorId = materialAlbedoTexId(model, materialId);
  // A cube atlas and a regular UV opacity map do not share a coordinate
  // layout. MuJoCo's PBR opacity layers are 2D, so only combine compatible
  // color sources here.
  if (colorId >= 0 && isCubeTexture(model, colorId))
    return nullptr;

  const auto color = colorId >= 0 ? buildTextureImage(model, colorId) : nullptr;
  const auto opacity = buildTextureImage(model, opacityId);
  if (!opacity)
    return nullptr;

  const int width = std::max(color ? color->width() : 0, opacity->width());
  const int height = std::max(color ? color->height() : 0, opacity->height());
  auto combined =
      std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  const auto sample = [width, height](const std::shared_ptr<PhImage> &image,
                                      int x, int y, const PhColor &fallback) {
    if (!image)
      return fallback;
    const int sourceX =
        std::min(image->width() - 1, x * image->width() / width);
    const int sourceY =
        std::min(image->height() - 1, y * image->height() / height);
    return image->getPixel(sourceX, sourceY);
  };
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      PhColor base = sample(color, x, y, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
      base.a *= sample(opacity, x, y, PhColor(1.0f, 1.0f, 1.0f, 1.0f)).r;
      combined->setPixel(x, y, base);
    }
  }
  return combined;
}

std::shared_ptr<PhImage> buildMetalnessRoughnessImage(const mjModel *model,
                                                      int materialId) {
  const int roughnessId =
      materialTextureId(model, materialId, mjTEXROLE_ROUGHNESS);
  const int metalnessId =
      materialTextureId(model, materialId, mjTEXROLE_METALLIC);
  const auto roughness =
      roughnessId >= 0 ? buildTextureImage(model, roughnessId) : nullptr;
  const auto metalness =
      metalnessId >= 0 ? buildTextureImage(model, metalnessId) : nullptr;
  if (!roughness && !metalness)
    return nullptr;

  const int width = std::max(roughness ? roughness->width() : 0,
                             metalness ? metalness->width() : 0);
  const int height = std::max(roughness ? roughness->height() : 0,
                              metalness ? metalness->height() : 0);
  auto packed = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  const auto sample = [width, height](const std::shared_ptr<PhImage> &image,
                                      int x, int y, float fallback) {
    if (!image)
      return fallback;
    const int sourceX =
        std::min(image->width() - 1, x * image->width() / width);
    const int sourceY =
        std::min(image->height() - 1, y * image->height() / height);
    return image->getPixel(sourceX, sourceY).r;
  };
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      packed->setPixel(x, y,
                       PhColor(1.0f, sample(roughness, x, y, 1.0f),
                               sample(metalness, x, y, 1.0f), 1.0f));
    }
  }
  return packed;
}

// Gear, control range, and the control law, shared by every transmission an
// actuator can drive. MuJoCo's <position>/<velocity> are fixed-gain servos with
// an affine bias (biasprm[1] = -kp for position, biasprm[2] = -kv for
// velocity); a plain <motor> has no bias. Detecting this is what makes a
// position servo hold its target instead of applying zero force at control 0 --
// without it a servo-held joint (an arm, a winch) swings free under gravity.
void applyActuatorSettings(PhActuatorComponent3d &actuator, const mjModel *m,
                           const mjData *data, int actuatorIndex) {
  actuator.setGear(static_cast<float>(m->actuator_gear[6 * actuatorIndex]));
  if (m->actuator_ctrllimited[actuatorIndex]) {
    actuator.setControlMin(
        static_cast<float>(m->actuator_ctrlrange[2 * actuatorIndex]));
    actuator.setControlMax(
        static_cast<float>(m->actuator_ctrlrange[2 * actuatorIndex + 1]));
  }
  if (m->actuator_forcelimited[actuatorIndex]) {
    actuator.setForceMin(
        static_cast<float>(m->actuator_forcerange[2 * actuatorIndex]));
    actuator.setForceMax(
        static_cast<float>(m->actuator_forcerange[2 * actuatorIndex + 1]));
  }
  if (m->actuator_biastype[actuatorIndex] == mjBIAS_AFFINE) {
    const double kp = -m->actuator_biasprm[actuatorIndex * mjNBIAS + 1];
    const double kv = -m->actuator_biasprm[actuatorIndex * mjNBIAS + 2];
    actuator.setBias(
        static_cast<float>(m->actuator_biasprm[actuatorIndex * mjNBIAS]));
    if (kp != 0.0) {
      actuator.setActuatorType(PhPhysicsActuatorType::Position);
      actuator.setGain(static_cast<float>(kp));
      actuator.setDamping(static_cast<float>(kv));
    } else if (kv != 0.0) {
      actuator.setActuatorType(PhPhysicsActuatorType::Velocity);
      actuator.setGain(static_cast<float>(kv));
    }
  }
  if (m->actuator_gaintype[actuatorIndex] == mjGAIN_MUSCLE &&
      m->actuator_biastype[actuatorIndex] == mjBIAS_MUSCLE) {
    actuator.setActuatorType(PhPhysicsActuatorType::Muscle);
    const mjtNum *gain = m->actuator_gainprm + actuatorIndex * mjNGAIN;
    const mjtNum *dynamics = m->actuator_dynprm + actuatorIndex * mjNDYN;
    PhPhysicsMuscleDesc muscle;
    muscle.lengthRangeMin =
        static_cast<float>(m->actuator_lengthrange[2 * actuatorIndex]);
    muscle.lengthRangeMax =
        static_cast<float>(m->actuator_lengthrange[2 * actuatorIndex + 1]);
    muscle.operatingRangeMin = static_cast<float>(gain[0]);
    muscle.operatingRangeMax = static_cast<float>(gain[1]);
    muscle.peakForce = static_cast<float>(
        gain[2] >= 0.0
            ? gain[2]
            : gain[3] /
                  std::max<mjtNum>(mjMINVAL, m->actuator_acc0[actuatorIndex]));
    muscle.normalizedLengthMin = static_cast<float>(gain[4]);
    muscle.normalizedLengthMax = static_cast<float>(gain[5]);
    muscle.normalizedVelocityMax = static_cast<float>(gain[6]);
    muscle.passiveForceMax = static_cast<float>(gain[7]);
    muscle.activeForceMax = static_cast<float>(gain[8]);
    muscle.activationTimeConstant = static_cast<float>(dynamics[0]);
    muscle.deactivationTimeConstant = static_cast<float>(dynamics[1]);
    muscle.smoothingWidth = static_cast<float>(dynamics[2]);
    actuator.setMuscle(std::move(muscle));
  }
  if (data && actuatorIndex >= 0 && actuatorIndex < m->nu)
    actuator.setControl(static_cast<float>(data->ctrl[actuatorIndex]));
}

} // namespace

std::string PhMujocoContainer3dResource::meshId(int geomIndex) {
  return "mesh_" + std::to_string(geomIndex);
}

std::string PhMujocoContainer3dResource::materialId(int geomIndex) {
  return "mat_" + std::to_string(geomIndex);
}

std::string PhMujocoContainer3dResource::flexMeshId(int flexIndex) {
  return "flex_mesh_" + std::to_string(flexIndex);
}

std::string PhMujocoContainer3dResource::flexMaterialId(int flexIndex) {
  return "flex_mat_" + std::to_string(flexIndex);
}

bool PhMujocoContainer3dResource::loadSource(const std::string &path) {
  if (!looksLikeMjcf(path))
    return false;

  mjModel *model = loadMujocoXml(path);
  if (!model)
    return false;

  clearSceneContents();
  mjData *data = mj_makeData(model);
  if (!data) {
    mj_deleteModel(model);
    return false;
  }
  mj_forward(model, data);
  auto flexMeshes = buildFlexMeshes(model, data);
  // Textures are shared across materials, so publish each once and reuse it.
  std::unordered_map<int, std::shared_ptr<PhTextureResource>> texByMjId;
  const auto textureById = [&](int texId) {
    if (texId < 0)
      return std::shared_ptr<PhTextureResource>();
    auto it = texByMjId.find(texId);
    if (it != texByMjId.end())
      return it->second;

    std::shared_ptr<PhTextureResource> texture;
    if (auto image = buildTextureImage(model, texId)) {
      auto imageTexture = std::make_shared<PhImageTextureResource>();
      imageTexture->setImage(std::move(image));
      if (isCubeTexture(model, texId)) {
        imageTexture->setWrapU(PhTextureWrap::ClampToEdge);
        imageTexture->setWrapV(PhTextureWrap::ClampToEdge);
      }
      const char *textureName = mj_id2name(model, mjOBJ_TEXTURE, texId);
      const std::string textureResourceId = "tex_" + std::to_string(texId);
      addTexture(textureResourceId,
                 textureName ? textureName : textureResourceId, imageTexture);
      texture = std::move(imageTexture);
    }
    texByMjId.emplace(texId, texture);
    return texture;
  };
  std::unordered_map<int, std::shared_ptr<PhTextureResource>>
      packedMetalnessRoughnessByMaterial;
  std::unordered_map<int, std::shared_ptr<PhTextureResource>>
      baseColorOpacityByMaterial;
  const auto baseColorOpacity = [&](int materialId) {
    if (const auto it = baseColorOpacityByMaterial.find(materialId);
        it != baseColorOpacityByMaterial.end())
      return it->second;

    std::shared_ptr<PhTextureResource> texture;
    if (auto image = buildBaseColorOpacityImage(model, materialId)) {
      auto imageTexture = std::make_shared<PhImageTextureResource>();
      imageTexture->setImage(std::move(image));
      const std::string id = "tex_base_opacity_" + std::to_string(materialId);
      addTexture(id, id, imageTexture);
      texture = std::move(imageTexture);
    }
    baseColorOpacityByMaterial.emplace(materialId, texture);
    return texture;
  };
  const auto packedMetalnessRoughness = [&](int materialId) {
    if (const auto it = packedMetalnessRoughnessByMaterial.find(materialId);
        it != packedMetalnessRoughnessByMaterial.end())
      return it->second;

    std::shared_ptr<PhTextureResource> texture;
    if (auto image = buildMetalnessRoughnessImage(model, materialId)) {
      auto imageTexture = std::make_shared<PhImageTextureResource>();
      imageTexture->setImage(std::move(image));
      const std::string id = "tex_mr_" + std::to_string(materialId);
      addTexture(id, id, imageTexture);
      texture = std::move(imageTexture);
    }
    packedMetalnessRoughnessByMaterial.emplace(materialId, texture);
    return texture;
  };
  const auto applyMaterialMaps = [&](PhPbrMaterial3dResource &material,
                                     int materialId) {
    if (materialId < 0)
      return;
    if (materialTextureId(model, materialId, mjTEXROLE_OPACITY) >= 0)
      material.setTransparent(true);
    if (auto texture =
            textureById(materialTextureId(model, materialId, mjTEXROLE_NORMAL)))
      material.setNormalMap(std::move(texture));
    if (auto texture = textureById(
            materialTextureId(model, materialId, mjTEXROLE_EMISSIVE)))
      material.setEmissionColorMap(std::move(texture));

    if (auto orm =
            textureById(materialTextureId(model, materialId, mjTEXROLE_ORM))) {
      material.setMetalnessRoughnessMap(orm);
      material.setGeometryOcclusionMap(std::move(orm));
    } else {
      if (auto texture = textureById(
              materialTextureId(model, materialId, mjTEXROLE_OCCLUSION)))
        material.setGeometryOcclusionMap(std::move(texture));
      if (auto texture = packedMetalnessRoughness(materialId))
        material.setMetalnessRoughnessMap(std::move(texture));
    }
  };
  struct SharedMesh {
    std::string id;
    std::shared_ptr<PhMesh3dResource> resource;
  };
  struct SharedMaterial {
    std::string id;
    std::shared_ptr<PhPbrMaterial3dResource> resource;
  };
  std::unordered_map<std::string, SharedMesh> meshBySignature;
  std::unordered_map<std::string, SharedMaterial> materialBySignature;
  for (int g = 0; g < model->ngeom; ++g) {
    const int geomType = model->geom_type[g];
    const bool isMesh = geomType == mjGEOM_MESH || geomType == mjGEOM_SDF;
    // A collision-only geom draws nothing. A mesh one still collides against
    // its mesh, so that is published all the same: without it the collider has
    // only the mesh's bounding box to offer.
    const bool renderable = isRenderableGeom(model, g);
    if (!renderable && !isMesh)
      continue;
    const int textureId = geomAlbedoTexId(model, g);
    const char *geomName = mj_id2name(model, mjOBJ_GEOM, g);
    const std::string name =
        geomName ? geomName : ("geom_" + std::to_string(g));
    const std::string meshSignature = geomVisualMeshKey(model, g);
    auto meshIt = meshBySignature.find(meshSignature);
    std::shared_ptr<PhMesh3dResource> mesh =
        meshIt == meshBySignature.end() ? nullptr : meshIt->second.resource;
    if (!mesh) {
      mesh = isMesh
                 ? buildMeshFromModel(model, model->geom_dataid[g], textureId)
                 : makeVisualMesh(geomType, model->geom_size + 3 * g);
      if (mesh) {
        const std::string id = meshId(g);
        addMesh(id, name, mesh);
        meshBySignature.emplace(meshSignature, SharedMesh{id, mesh});
      }
    } else {
      addMeshAlias(meshId(g), meshIt->second.id);
    }
    if (!mesh || !renderable)
      continue;

    const std::string materialSignature = geomVisualMaterialKey(model, g);
    auto materialIt = materialBySignature.find(materialSignature);
    std::shared_ptr<PhPbrMaterial3dResource> material =
        materialIt == materialBySignature.end() ? nullptr
                                                : materialIt->second.resource;
    if (!material) {
      material = makeGeomMaterial(model, g);
      auto texture = baseColorOpacity(model->geom_matid[g]);
      if (!texture)
        texture = textureById(geomAlbedoTexId(model, g));
      if (texture)
        material->setBaseColorMap(std::move(texture));
      applyMaterialMaps(*material, model->geom_matid[g]);
      const std::string id = materialId(g);
      addMaterial(id, name, material);
      materialBySignature.emplace(materialSignature,
                                  SharedMaterial{id, material});
    } else {
      addMaterialAlias(materialId(g), materialIt->second.id);
    }
  }
  for (int f = 0; f < model->nflex; ++f) {
    auto mesh = flexMeshes[static_cast<size_t>(f)];
    if (!mesh)
      continue;
    const char *flexName = mj_id2name(model, mjOBJ_FLEX, f);
    const std::string name =
        flexName ? flexName : ("flex_" + std::to_string(f));
    addMesh(flexMeshId(f), name, std::move(mesh));
    auto material = makeFlexMaterial(model, f);
    auto texture = baseColorOpacity(flexMaterialIndex(model, f));
    if (!texture)
      texture = textureById(flexAlbedoTexId(model, f));
    if (texture)
      material->setBaseColorMap(std::move(texture));
    applyMaterialMaps(*material, flexMaterialIndex(model, f));
    addMaterial(flexMaterialId(f), name, std::move(material));
  }
  mj_deleteData(data);
  mj_deleteModel(model);

  markSceneContentsLoaded();
  // Upload meshes and every material texture like the built-in container
  // loaders do, so the imported surface is GPU-ready on first render.
  prepareGpuResources();
  return true;
}

PH_REGISTRATION {
  PhType<PhMujocoContainer3dResource>("MujocoContainer3dResource")
      .module("Mujoco")
      .constructor<>()
      .base_class<PhSceneContainer3dResource>()
      .type_meta(PhMeta::Extensions, "xml mjcf")
      .type_meta(PhMeta::Preload, false);
}

void loadMujocoPlugins() {
  std::lock_guard lock(mujocoXmlLoadMutex);
  loadBundledMujocoPlugins();
}

std::unique_ptr<PhNode3d>
importMujocoScene(const std::string &path,
                  PhMujocoContainer3dResource *visuals) {
  if (!looksLikeMjcf(path))
    return nullptr;

  // Plain file imports do not have an AssetServer container to resolve. Build
  // the same visual resources privately so textures are not lost merely
  // because the caller did not first register the MJCF as an asset.
  std::shared_ptr<PhMujocoContainer3dResource> inlineVisuals;
  if (!visuals) {
    inlineVisuals = std::make_shared<PhMujocoContainer3dResource>();
    // A model the container cannot load is one the importer cannot either.
    if (!inlineVisuals->loadSource(path))
      return nullptr;
    visuals = inlineVisuals.get();
  }

  mjModel *model = loadMujocoXml(path);
  if (!model)
    return nullptr;
  mjData *data = mj_makeData(model);
  if (!data) {
    mj_deleteModel(model);
    return nullptr;
  }
  // A directly authored first <key> is the model's intended starting pose.
  // Keyframes private to an attached model are also present in the compiled
  // model, but selecting one would replace the attachment frame's pose.
  if (model->nkey > 0 && hasAuthoredKeyframe(path))
    mj_resetDataKeyframe(model, data, 0);
  mj_forward(model, data);
  const auto sourceFlexSettings =
      model->nflex > 0
          ? authoredFlexSettings(path)
          : std::unordered_map<std::string, AuthoredFlexSettings>{};

  // flexcomp expands each free vertex into an implementation-detail body with
  // three slide joints. Importing those as ordinary rigid bodies and then also
  // recreating the Flex would duplicate every particle. Keep authored bodies,
  // but suppress the recognizable generated point bodies.
  std::vector<bool> generatedFlexBody(static_cast<size_t>(model->nbody), false);
  std::vector<int> generatedFlexOwner(static_cast<size_t>(model->nbody), -1);
  std::vector<int> generatedFlexVertex(static_cast<size_t>(model->nbody), -1);
  for (int f = 0; f < model->nflex; ++f) {
    const bool interpolated = model->flex_interp[f] != 0;
    const int address =
        interpolated ? model->flex_nodeadr[f] : model->flex_vertadr[f];
    const int count =
        interpolated ? model->flex_nodenum[f] : model->flex_vertnum[f];
    for (int i = 0; i < count; ++i) {
      const int bodyId = interpolated ? model->flex_nodebodyid[address + i]
                                      : model->flex_vertbodyid[address + i];
      if (bodyId <= 0 || bodyId >= model->nbody ||
          model->body_geomnum[bodyId] != 0)
        continue;
      const int jointAddress = model->body_jntadr[bodyId];
      const int jointCount = model->body_jntnum[bodyId];
      // One slider is a radial vertex, two a planar one, three a free one.
      bool sliders = jointCount >= 1 && jointCount <= 3;
      for (int j = 0; j < jointCount; ++j)
        sliders = sliders && model->jnt_type[jointAddress + j] == mjJNT_SLIDE;
      generatedFlexBody[static_cast<size_t>(bodyId)] = sliders;
      if (sliders) {
        generatedFlexOwner[static_cast<size_t>(bodyId)] = f;
        generatedFlexVertex[static_cast<size_t>(bodyId)] = i;
      }
    }
  }
  // An open elastic rod also gets a twist body per edge: a world child with a
  // single hinge and nothing else, named after the flex. The deformable makes
  // them again, so they are not bodies of the scene; an actuator on one twists
  // that edge of the deformable instead.
  struct TwistJoint {
    int flex = -1;
    int edge = -1;
  };
  std::vector<TwistJoint> twistJoints(static_cast<size_t>(model->njnt));
  for (int f = 0; f < model->nflex; ++f) {
    const char *flexName = mj_id2name(model, mjOBJ_FLEX, f);
    if (model->flex_dim[f] != 1 || !flexName)
      continue;
    const std::string twist = std::string(flexName) + "_twist";
    for (int e = -1; e < model->flex_edgenum[f]; ++e) {
      const std::string jointName =
          e < 0 ? twist : twist + '_' + std::to_string(e);
      const int joint = mj_name2id(model, mjOBJ_JOINT, jointName.c_str());
      if (joint < 0 || model->jnt_type[joint] != mjJNT_HINGE)
        continue;
      const int bodyId = model->jnt_bodyid[joint];
      if (bodyId <= 0 || model->body_parentid[bodyId] != 0 ||
          model->body_jntnum[bodyId] != 1 || model->body_geomnum[bodyId] != 0)
        continue;
      generatedFlexBody[static_cast<size_t>(bodyId)] = true;
      // "<name>_twist" is the last edge's, "<name>_twist_<e>" the others'.
      twistJoints[static_cast<size_t>(joint)] = {
          f, e < 0 ? model->flex_edgenum[f] - 1 : e};
    }
  }

  // Note: body 0 is MuJoCo's "world" body; it names the world child below, not
  // the root container.
  auto model3d = std::make_unique<PhNode3d>("MuJoCo Model");
  PhNode3d *root = model3d.get();

  // The model's <option> becomes the world the subtree simulates in, so a
  // dropped MJCF brings its own gravity and medium instead of inheriting
  // whatever the scene happened to be set to. Gravity is stated in MuJoCo's
  // frame, like everything else read here.
  auto world = std::make_shared<PhPhysicsWorldComponent3d>();
  // Pin the backend: the model is authored against MuJoCo's semantics
  // (gravcomp, ellipsoid fluid drag, spatial tendons), which another engine
  // reproduces only approximately. Clearing this falls back to the engine
  // default, which is the way to try the model elsewhere.
  world->setProviderName("mujoco");
  world->setCollisionFilterMode(PhPhysicsCollisionFilterMode::Either);
  world->setGravity((model->opt.disableflags & mjDSBL_GRAVITY)
                        ? PhVector3f::Zero()
                        : toPhantom(model->opt.gravity));
  world->setFluidDensity(static_cast<float>(model->opt.density));
  world->setFluidViscosity(static_cast<float>(model->opt.viscosity));
  world->setFluidVelocity(toPhantom(model->opt.wind));
  auto worldSettings = std::make_shared<PhMujocoSettingsResource>();
  worldSettings->setIntegrator(model->opt.integrator);
  worldSettings->setSolver(model->opt.solver);
  worldSettings->setCone(model->opt.cone);
  worldSettings->setFrictionMix(model->opt.fricmix);
  worldSettings->setSolverMix(model->opt.solmix);
  worldSettings->setImpedanceRatio(model->opt.impratio);
  worldSettings->setIterations(model->opt.iterations);
  worldSettings->setTolerance(model->opt.tolerance);
  worldSettings->setTimestep(model->opt.timestep);
  worldSettings->setNoslipIterations(model->opt.noslip_iterations);
  worldSettings->setSdfIterations(model->opt.sdf_iterations);
  worldSettings->setDisableFlags(model->opt.disableflags);
  worldSettings->setEnableFlags(model->opt.enableflags);
  constexpr size_t bytesPerMegabyte = 1024 * 1024;
  worldSettings->setMemoryMegabytes(static_cast<int>(
      (static_cast<size_t>(model->narena) + bytesPerMegabyte - 1) /
      bytesPerMegabyte));
  world->setSettings(
      PhRef<PhPhysicsSettingsResource>(std::move(worldSettings)));
  root->addComponent(std::move(world));

  LimitSettings limitSettings;
  PluginSettings pluginSettings;
  std::vector<PhNode3d *> bodyNodes(static_cast<size_t>(model->nbody), nullptr);
  std::vector<PhRigidBodyComponent3d *> bodyRigid(
      static_cast<size_t>(model->nbody), nullptr);
  std::vector<int> physicalOwner(static_cast<size_t>(model->nbody), 0);
  for (int i = 1; i < model->nbody; ++i) {
    const bool ownsBody =
        !generatedFlexBody[static_cast<size_t>(i)] &&
        (model->body_parentid[i] == 0 || model->body_mocapid[i] >= 0 ||
         model->body_dofnum[i] > 0);
    physicalOwner[static_cast<size_t>(i)] =
        ownsBody ? i
                 : physicalOwner[static_cast<size_t>(model->body_parentid[i])];
  }

  for (int i = 0; i < model->nbody; ++i) {
    if (generatedFlexBody[static_cast<size_t>(i)]) {
      bodyNodes[static_cast<size_t>(i)] =
          bodyNodes[static_cast<size_t>(model->body_parentid[i])];
      continue;
    }
    PhNode3d *node = nullptr;
    if (i == 0) {
      node = root->createChild("world");
    } else {
      const char *name = mj_id2name(model, mjOBJ_BODY, i);
      node =
          bodyNodes[static_cast<size_t>(model->body_parentid[i])]->createChild(
              name ? name : ("body_" + std::to_string(i)));
      // A free body's pose is its state, so it comes from the configuration
      // (which the keyframe may have set) rather than the static body frame.
      // Jointed bodies keep their frame; their joints carry the coordinate.
      const int jointAdr = model->body_jntadr[i];
      const bool isFree = model->body_jntnum[i] == 1 && jointAdr >= 0 &&
                          model->jnt_type[jointAdr] == mjJNT_FREE;
      if (isFree) {
        const int parent = model->body_parentid[i];
        mjtNum invPos[3], invQuat[4], localPos[3], localQuat[4];
        mju_negPose(invPos, invQuat, data->xpos + 3 * parent,
                    data->xquat + 4 * parent);
        mju_mulPose(localPos, localQuat, invPos, invQuat, data->xpos + 3 * i,
                    data->xquat + 4 * i);
        setLocalPose(*node, localPos, localQuat);
      } else {
        setLocalPose(*node, model->body_pos + 3 * i, model->body_quat + 4 * i);
      }
    }
    node->setId("mjbody_" + std::to_string(i));
    bodyNodes[static_cast<size_t>(i)] = node;

    if (i != 0 && physicalOwner[static_cast<size_t>(i)] != i) {
      bodyRigid[static_cast<size_t>(i)] =
          bodyRigid[static_cast<size_t>(physicalOwner[static_cast<size_t>(i)])];
      continue;
    }

    auto body = std::make_shared<PhRigidBodyComponent3d>();
    // Mocap bodies are authored kinematic targets. Other bodies with degrees
    // of freedom are dynamic; welded/world bodies are static.
    const bool kinematic = i != 0 && model->body_mocapid[i] >= 0;
    const bool dynamic = i != 0 && model->body_dofnum[i] > 0;
    body->setMotionType(kinematic ? PhPhysicsBodyMotion::Kinematic
                                  : (dynamic ? PhPhysicsBodyMotion::Dynamic
                                             : PhPhysicsBodyMotion::Static));
    const CompoundMassProperties massProperties = aggregateMassProperties(
        model, data, i, physicalOwner, generatedFlexBody);
    if (massProperties.memberCount > 1) {
      body->setMass(massProperties.mass);
      body->setCenterOfMass(massProperties.centerOfMass);
      body->setInertiaDiagonal(massProperties.inertiaDiagonal);
      body->setInertiaRotation(massProperties.inertiaRotation);
    } else {
      body->setMass(std::max(static_cast<float>(model->body_mass[i]), 0.0001f));
      // The compiled model always carries a mass frame, whether it was authored
      // or derived from geoms.
      body->setCenterOfMass(toPhantom(model->body_ipos + 3 * i));
      const auto *inertia = model->body_inertia + 3 * i;
      body->setInertiaDiagonal(toPhantomExtents(
          static_cast<float>(inertia[0]), static_cast<float>(inertia[1]),
          static_cast<float>(inertia[2])));
      body->setInertiaRotation(toPhantomRotation(model->body_iquat + 4 * i));
    }
    // MuJoCo gravcomp applies an upward force of gravcomp*m*g; the engine
    // models this as a gravity scale (net gravity factor = 1 - gravcomp).
    // gravcomp>1 (e.g. a helium balloon at 7.2) makes the body rise.
    if (massProperties.memberCount > 1)
      body->setGravityScale(massProperties.gravityScale);
    else if (model->body_gravcomp)
      body->setGravityScale(1.0f - static_cast<float>(model->body_gravcomp[i]));
    // Preserve the first authored geom's fluid coefficients on the owning body
    // together with the model's ambient medium.
    const mjtNum *fluid = nullptr;
    int fluidGeom = -1;
    for (int g = model->body_geomadr[i];
         !fluid && g < model->body_geomadr[i] + model->body_geomnum[i]; ++g) {
      const auto *candidate = model->geom_fluid + g * mjNFLUID;
      if (candidate[0] != 0.0) {
        fluid = candidate;
        fluidGeom = g;
      }
    }
    if (fluid) {
      // A geom that collides carries its fluid shape onto its collider. One
      // that does not leaves no collider behind, so the body states the
      // ellipsoid itself: the geom's semi-axes, where the geom is.
      if (model->geom_contype[fluidGeom] == 0 &&
          model->geom_conaffinity[fluidGeom] == 0) {
        body->setFluidSemiAxes(fluidSemiAxes(model, fluidGeom));
        body->setFluidCenter(toPhantom(model->geom_pos + 3 * fluidGeom));
        body->setFluidRotation(
            toPhantomRotation(model->geom_quat + 4 * fluidGeom));
      }
      body->setFluidModel(PhPhysicsFluidModel::Aerodynamic);
      body->setBuoyancyScale(0.0f);
      body->setBluntDrag(static_cast<float>(fluid[1]));
      body->setSlenderDrag(static_cast<float>(fluid[2]));
      body->setFluidAngularDrag(static_cast<float>(fluid[3]));
      body->setKuttaLift(static_cast<float>(fluid[4]));
      body->setMagnusLift(static_cast<float>(fluid[5]));
      body->setFluidDensity(static_cast<float>(model->opt.density));
      body->setFluidViscosity(static_cast<float>(model->opt.viscosity));
    }
    body->setSettings(pluginSettings.get(model, model->body_plugin[i]));
    bodyRigid[static_cast<size_t>(i)] = body.get();
    node->addComponent(std::move(body));
  }

  for (int i = 0; i < model->nlight; ++i) {
    PhLightComponent3d::LightType type;
    switch (model->light_type[i]) {
    case mjLIGHT_DIRECTIONAL:
      type = PhLightComponent3d::LightType::Directional;
      break;
    case mjLIGHT_POINT:
      type = PhLightComponent3d::LightType::Point;
      break;
    case mjLIGHT_SPOT:
      type = PhLightComponent3d::LightType::Spot;
      break;
    default:
      continue;
    }

    const int bodyId = model->light_bodyid[i];
    if (bodyId < 0 || bodyId >= model->nbody ||
        !bodyNodes[static_cast<size_t>(bodyId)])
      continue;
    const char *name = mj_id2name(model, mjOBJ_LIGHT, i);
    auto *lightNode = bodyNodes[static_cast<size_t>(bodyId)]->createChild(
        name ? name : ("light_" + std::to_string(i)));
    lightNode->setId("mjlight_" + std::to_string(i));

    const PhTransformf parentWorld(
        bodyNodes[static_cast<size_t>(bodyId)]->worldMatrix());
    lightNode->transform().setPosition(
        parentWorld.worldToLocal(toPhantom(data->light_xpos + 3 * i)));
    const PhVector3f direction =
        lightNode->worldDirectionToParent(toPhantom(data->light_xdir + 3 * i));
    lightNode->transform().lookAtDirection(direction);

    auto light = std::make_shared<PhLightComponent3d>();
    light->setId("mjlight_component_" + std::to_string(i));
    light->setLightType(type);
    const float *diffuse = model->light_diffuse + 3 * i;
    const float *specular = model->light_specular + 3 * i;
    const bool hasDiffuse =
        diffuse[0] > 0.0f || diffuse[1] > 0.0f || diffuse[2] > 0.0f;
    const float *color = hasDiffuse ? diffuse : specular;
    light->setColor(PhColor(color[0], color[1], color[2], 1.0f));
    light->setIntensity(toRelativeLightIntensity(model->light_intensity[i]));
    light->setRange(model->light_range[i]);
    if (type == PhLightComponent3d::LightType::Spot) {
      const float outer = model->light_cutoff[i];
      light->setSpotAngle(outer);
      float inner = outer;
      const float exponent = model->light_exponent[i];
      if (exponent > 0.0f) {
        constexpr float radiansToDegrees = 180.0f / std::numbers::pi_v<float>;
        const float halfPowerAngle =
            std::acos(std::pow(0.5f, 1.0f / exponent)) * radiansToDegrees;
        inner = std::min(outer, halfPowerAngle);
      }
      light->setInnerSpotAngle(inner);
    }
    light->setCastShadows(model->light_castshadow[i] != 0);
    light->setEnabled(model->light_active[i] != 0);
    lightNode->addComponent(std::move(light));
  }

  std::vector<PhNode3d *> siteNodes(static_cast<size_t>(model->nsite), nullptr);
  // Sites are visible authoring markers and also define actuator/tendon
  // attachment frames. Keep their primitive and color in the imported scene;
  // they do not participate in collision.
  for (int i = 0; i < model->nsite; ++i) {
    const int bodyId = model->site_bodyid[i];
    if (bodyId < 0 || bodyId >= model->nbody ||
        !bodyNodes[static_cast<size_t>(bodyId)])
      continue;
    auto mesh = makeVisualMesh(model->site_type[i], model->site_size + 3 * i);
    if (!mesh)
      continue;
    const char *name = mj_id2name(model, mjOBJ_SITE, i);
    auto *siteNode = bodyNodes[static_cast<size_t>(bodyId)]->createChild(
        name ? name : ("site_" + std::to_string(i)));
    siteNodes[static_cast<size_t>(i)] = siteNode;
    siteNode->setId("mjsite_" + std::to_string(i));
    setLocalPose(*siteNode, model->site_pos + 3 * i, model->site_quat + 4 * i);
    auto meshComponent = std::make_shared<PhMeshComponent3d>();
    meshComponent->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    siteNode->addComponent(std::move(meshComponent));
    const float *rgba = model->site_rgba + 4 * i;
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(rgba[0], rgba[1], rgba[2], rgba[3]));
    material->setSpecularRoughness(0.45f);
    material->setTransparent(rgba[3] < 1.0f);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials({std::move(material)});
    siteNode->addComponent(std::move(renderer));
  }

  std::vector<PhJointComponent3d *> jointComponents(
      static_cast<size_t>(model->njnt), nullptr);

  // Joints (excluding free joints, which just make a body dynamic): each
  // becomes a PhJointComponent3d on its child body, connected to the parent
  // body. Anchor and axis are converted into Phantom's body-local frame along
  // with the body transform.
  for (int j = 0; j < model->njnt; ++j) {
    PhPhysicsJointType type;
    switch (model->jnt_type[j]) {
    case mjJNT_HINGE:
      type = PhPhysicsJointType::Hinge;
      break;
    case mjJNT_SLIDE:
      type = PhPhysicsJointType::Slider;
      break;
    case mjJNT_BALL:
      type = PhPhysicsJointType::Ball;
      break;
    default: // free / unsupported
      continue;
    }
    const int childBody = model->jnt_bodyid[j];
    if (!bodyRigid[static_cast<size_t>(childBody)])
      continue;
    const int parentBody = model->body_parentid[childBody];
    auto joint = std::make_shared<PhJointComponent3d>();
    // Name the joint from the model so a coupling / actuator referencing it
    // reads its authored name (arm1, ...) instead of a bare id.
    if (const char *jointName = mj_id2name(model, mjOBJ_JOINT, j))
      joint->setName(jointName);
    joint->setJointType(type);
    joint->setConnectedBody(PhRef<PhRigidBodyComponent3d>(
        bodyRigid[static_cast<size_t>(parentBody)]));
    const mjtNum *anchor = model->jnt_pos + 3 * j;
    const mjtNum *axis = model->jnt_axis + 3 * j;
    joint->setAnchor(toPhantom(anchor));
    // A hinge's axis is axial (it says which way round is positive); a
    // slide's is a direction.
    joint->setAxis(type == PhPhysicsJointType::Slider ? toPhantom(axis)
                                                      : toPhantomAxial(axis));
    if (model->jnt_limited[j]) {
      joint->setLowerLimit(static_cast<float>(model->jnt_range[2 * j]));
      joint->setUpperLimit(static_cast<float>(model->jnt_range[2 * j + 1]));
      joint->setSettings(limitSettings.get(model->jnt_solref + mjNREF * j,
                                           model->jnt_solimp + mjNIMP * j));
    }
    // Damping, armature and dry friction are per-degree-of-freedom in MuJoCo;
    // a hinge or slide has exactly one, so read the joint's first.
    joint->setStiffness(static_cast<float>(model->jnt_stiffness[j]));
    joint->setSpringReference(
        static_cast<float>(model->qpos_spring[model->jnt_qposadr[j]]));
    joint->setSpringYield(static_cast<float>(model->jnt_springyield[j]));
    // Post-keyframe coordinate: mj_resetDataKeyframe above put the model in its
    // intended starting pose, and a hinge or slide has one scalar for it.
    if (const int qpos = model->jnt_qposadr[j]; qpos >= 0 && qpos < model->nq)
      joint->setInitialPosition(static_cast<float>(data->qpos[qpos]));
    if (const int dof = model->jnt_dofadr[j]; dof >= 0 && dof < model->nv) {
      joint->setDamping(static_cast<float>(model->dof_damping[dof]));
      joint->setArmature(static_cast<float>(model->dof_armature[dof]));
      joint->setFrictionLoss(static_cast<float>(model->dof_frictionloss[dof]));
    }
    jointComponents[static_cast<size_t>(j)] = joint.get();
    bodyNodes[static_cast<size_t>(childBody)]->addComponent(std::move(joint));
  }

  // <exclude> names two bodies whose geoms never meet. Bodies welded into one
  // rigid body cannot collide with each other anyway.
  for (int e = 0; e < model->nexclude; ++e) {
    const int signature = model->exclude_signature[e];
    auto *first = bodyRigid[static_cast<size_t>(
        physicalOwner[static_cast<size_t>(signature >> 16)])];
    auto *second = bodyRigid[static_cast<size_t>(
        physicalOwner[static_cast<size_t>(signature & 0xFFFF)])];
    if (!first || !second || first == second)
      continue;
    auto exclusions = first->collisionExclusions();
    exclusions.push_back(second->id());
    first->setCollisionExclusions(std::move(exclusions));
  }

  // sleep="init" is a property of a whole kinematic tree: it starts at rest.
  for (int i = 1; i < model->nbody; ++i) {
    const int tree = model->body_treeid[i];
    if (tree < 0 || model->tree_sleep_policy[tree] != mjSLEEP_INIT)
      continue;
    if (auto *rigid = bodyRigid[static_cast<size_t>(
            physicalOwner[static_cast<size_t>(i)])])
      rigid->setStartAsleep(true);
  }

  // Equality constraints tie two bodies that are not parent and child, which
  // is how MuJoCo closes a kinematic loop (a parallel linkage, say). The
  // engine already expresses both kinds it can: connect is a ball joint about
  // the shared anchor, weld is a fixed one. Other kinds (joint coupling,
  // tendon, distance) have no equivalent and are left out.
  for (int e = 0; e < model->neq; ++e) {
    if (!model->eq_active0[e])
      continue;

    // A joint equality couples two joint coordinates by a polynomial (a
    // parallel linkage / gearing). It is not a spatial joint, so it becomes a
    // PhJointCouplingComponent3d on the root rather than a joint on a body.
    if (model->eq_type[e] == mjEQ_JOINT) {
      const int j1 = model->eq_obj1id[e];
      if (j1 < 0 || j1 >= model->njnt)
        continue;
      auto *couplingA = jointComponents[static_cast<size_t>(j1)];
      if (!couplingA)
        continue; // e.g. a free joint, which has no component
      auto coupling = std::make_shared<PhJointCouplingComponent3d>();
      coupling->setJointA(PhRef<PhJointComponent3d>(couplingA));
      const int j2 = model->eq_obj2id[e];
      if (j2 >= 0 && j2 < model->njnt &&
          jointComponents[static_cast<size_t>(j2)])
        coupling->setJointB(PhRef<PhJointComponent3d>(
            jointComponents[static_cast<size_t>(j2)]));
      std::array<float, 5> poly{};
      for (int k = 0; k < 5; ++k)
        poly[static_cast<size_t>(k)] =
            static_cast<float>(model->eq_data[mjNEQDATA * e + k]);
      coupling->setPolycoef(poly);
      coupling->setSettings(limitSettings.get(model->eq_solref + mjNREF * e,
                                              model->eq_solimp + mjNIMP * e));
      root->addComponent(std::move(coupling));
      continue;
    }

    PhPhysicsJointType type;
    switch (model->eq_type[e]) {
    case mjEQ_CONNECT:
      type = PhPhysicsJointType::Ball;
      break;
    case mjEQ_WELD:
      type = PhPhysicsJointType::Fixed;
      break;
    default:
      continue;
    }
    // eq_data holds the anchor in body A's frame for both kinds. Two sites
    // to keep together are the same thing said of the bodies they sit on,
    // since they meet where the model starts: the anchor is site 1.
    int bodyA = -1;
    int bodyB = -1;
    const mjtNum *anchor = model->eq_data + mjNEQDATA * e;
    if (model->eq_objtype[e] == mjOBJ_BODY) {
      bodyA = model->eq_obj1id[e];
      bodyB = model->eq_obj2id[e];
    } else if (model->eq_objtype[e] == mjOBJ_SITE &&
               model->eq_type[e] == mjEQ_CONNECT) {
      bodyA = model->site_bodyid[model->eq_obj1id[e]];
      bodyB = model->site_bodyid[model->eq_obj2id[e]];
      anchor = model->site_pos + 3 * model->eq_obj1id[e];
    }
    if (bodyA < 0 || bodyB < 0 || bodyA >= model->nbody ||
        bodyB >= model->nbody || !bodyNodes[static_cast<size_t>(bodyA)] ||
        !bodyRigid[static_cast<size_t>(bodyB)])
      continue;
    if (generatedFlexBody[static_cast<size_t>(bodyA)] ||
        generatedFlexBody[static_cast<size_t>(bodyB)])
      continue;

    auto constraint = std::make_shared<PhJointComponent3d>();
    constraint->setJointType(type);
    constraint->setConnectedBody(
        PhRef<PhRigidBodyComponent3d>(bodyRigid[static_cast<size_t>(bodyB)]));
    constraint->setAnchor(toPhantom(anchor));
    constraint->setSettings(limitSettings.get(model->eq_solref + mjNREF * e,
                                              model->eq_solimp + mjNIMP * e));
    bodyNodes[static_cast<size_t>(bodyA)]->addComponent(std::move(constraint));
  }

  std::vector<PhTendonComponent3d *> tendonComponents;
  std::vector<bool> tendonWrapGeom(static_cast<size_t>(model->ngeom), false);
  // Spatial tendons become a path of sites and geometry-wrap elements. Native
  // MuJoCo can reconstruct the exact geom wrap; other backends use the tangent
  // points computed at the authored pose as a stable routed-cable
  // approximation.
  tendonComponents.assign(static_cast<size_t>(model->ntendon), nullptr);
  for (int t = 0; t < model->ntendon; ++t) {
    if (model->tendon_num[t] < 2)
      continue;
    const int wrapBase = model->tendon_adr[t];

    // A fixed tendon couples joint coordinates rather than routing a path.
    if (model->wrap_type[wrapBase] == mjWRAP_JOINT) {
      std::vector<PhPhysicsTendonJointTerm> terms;
      for (int w = 0; w < model->tendon_num[t]; ++w) {
        if (model->wrap_type[wrapBase + w] != mjWRAP_JOINT)
          continue;
        const int jointId = model->wrap_objid[wrapBase + w];
        auto *jointComp = jointComponents[static_cast<size_t>(jointId)];
        if (!jointComp)
          continue; // e.g. a free joint, which has no component
        terms.push_back({jointComp->id(),
                         static_cast<float>(model->wrap_prm[wrapBase + w])});
      }
      if (terms.empty())
        continue;
      auto fixed = std::make_shared<PhTendonComponent3d>();
      fixed->setJointTerms(std::move(terms));
      importTendonSpring(model, t, *fixed, limitSettings);
      if (model->tendon_limited[t]) {
        fixed->setMinLength(static_cast<float>(model->tendon_range[2 * t]));
        fixed->setMaxLength(static_cast<float>(model->tendon_range[2 * t + 1]));
      }
      tendonComponents[static_cast<size_t>(t)] = fixed.get();
      root->addComponent(std::move(fixed));
      continue;
    }

    // Route through sites, pulleys and wrap geoms. A pulley begins a branch
    // whose path length is divided by its `prm`; the divisor is carried on the
    // following path element.
    std::vector<PhPhysicsTendonAttachment> attachments;
    bool importable = true;
    float pendingDivisor = 0.0f; // >0: the next site starts a new branch
    int dynamicPoint = data->ten_wrapadr[t];
    const int dynamicEnd = dynamicPoint + data->ten_wrapnum[t];
    auto localPoint = [&](int bodyIndex, const mjtNum *worldPoint) {
      return bodyLocalPoint(data, physicalOwner[static_cast<size_t>(bodyIndex)],
                            worldPoint);
    };
    for (int w = 0; w < model->tendon_num[t]; ++w) {
      const int wrapType = model->wrap_type[wrapBase + w];
      if (wrapType == mjWRAP_PULLEY) {
        pendingDivisor = static_cast<float>(model->wrap_prm[wrapBase + w]);
        if (pendingDivisor <= 0.0f)
          pendingDivisor = 1.0f;
        if (dynamicPoint < dynamicEnd && data->wrap_obj[dynamicPoint] == -2)
          ++dynamicPoint;
        continue;
      }
      if (wrapType == mjWRAP_SPHERE || wrapType == mjWRAP_CYLINDER ||
          wrapType == mjWRAP_SPOOL) {
        const int geom = model->wrap_objid[wrapBase + w];
        if (geom < 0 || geom >= model->ngeom) {
          importable = false;
          break;
        }
        const int geomBody = model->geom_bodyid[geom];
        const int owner = physicalOwner[static_cast<size_t>(geomBody)];
        auto *body = bodyRigid[static_cast<size_t>(owner)];
        if (!body) {
          importable = false;
          break;
        }
        PhPhysicsTendonAttachment attachment;
        attachment.type = wrapType == mjWRAP_SPOOL
                              ? PhPhysicsTendonAttachmentType::Spool
                              : PhPhysicsTendonAttachmentType::GeometryWrap;
        attachment.bodyId = body->id();
        attachment.colliderId = "mjcol_" + std::to_string(geom);
        attachment.pulleyDivisor = pendingDivisor;
        pendingDivisor = 0.0f;
        if (dynamicPoint + 1 < dynamicEnd &&
            data->wrap_obj[dynamicPoint] == geom &&
            data->wrap_obj[dynamicPoint + 1] == geom) {
          attachment.localAnchor =
              localPoint(geomBody, data->wrap_xpos + 3 * dynamicPoint);
          attachment.localExitAnchor =
              localPoint(geomBody, data->wrap_xpos + 3 * (dynamicPoint + 1));
          attachment.wrappingActive = true;
          dynamicPoint += 2;
        }
        attachment.capstanFriction =
            static_cast<float>(model->wrap_capstan[wrapBase + w]);
        // A spool's prm is its winding angle in qpos0, as refined by
        // mj_setConst; any other wrap's is its side site.
        if (wrapType == mjWRAP_SPOOL) {
          attachment.turns =
              static_cast<float>(model->wrap_prm[wrapBase + w] / (2.0 * mjPI));
          tendonWrapGeom[static_cast<size_t>(geom)] = true;
          attachments.push_back(std::move(attachment));
          continue;
        }
        const int sideSite =
            static_cast<int>(std::lround(model->wrap_prm[wrapBase + w]));
        if (sideSite >= 0 && sideSite < model->nsite) {
          const int sideBody = model->site_bodyid[sideSite];
          const int sideOwner = physicalOwner[static_cast<size_t>(sideBody)];
          if (auto *sideRigid = bodyRigid[static_cast<size_t>(sideOwner)]) {
            attachment.sideBodyId = sideRigid->id();
            attachment.sideLocalAnchor =
                localPoint(sideBody, data->site_xpos + 3 * sideSite);
          }
        }
        tendonWrapGeom[static_cast<size_t>(geom)] = true;
        attachments.push_back(std::move(attachment));
        continue;
      }
      if (wrapType != mjWRAP_SITE) {
        importable = false;
        break;
      }
      const int site = model->wrap_objid[wrapBase + w];
      const int siteBody = model->site_bodyid[site];
      const int owner = physicalOwner[static_cast<size_t>(siteBody)];
      auto *body = bodyRigid[static_cast<size_t>(owner)];
      if (!body) {
        importable = false;
        break;
      }
      PhPhysicsTendonAttachment attachment;
      attachment.bodyId = body->id();
      attachment.localAnchor = localPoint(siteBody, data->site_xpos + 3 * site);
      attachment.capstanFriction =
          static_cast<float>(model->wrap_capstan[wrapBase + w]);
      attachment.pulleyDivisor = pendingDivisor;
      pendingDivisor = 0.0f;
      attachments.push_back(std::move(attachment));
      if (dynamicPoint < dynamicEnd && data->wrap_obj[dynamicPoint] == -1)
        ++dynamicPoint;
    }
    if (!importable || attachments.size() < 2)
      continue;

    auto tendon = std::make_shared<PhTendonComponent3d>();
    tendon->setAttachments(std::move(attachments));
    importTendonSpring(model, t, *tendon, limitSettings);
    // Friction exists only where a bend has some.
    if (model->tendon_capnum[t] > 0) {
      tendon->setTensionReference(
          tensionReferenceFromMujoco(model->tendon_tensionref[t]));
      tendon->setFrictionSettings(
          limitSettings.get(model->tendon_solref_fri + mjNREF * t,
                            model->tendon_solimp_fri + mjNIMP * t));
    }
    if (model->tendon_limited[t]) {
      tendon->setMinLength(static_cast<float>(model->tendon_range[2 * t]));
      tendon->setMaxLength(static_cast<float>(model->tendon_range[2 * t + 1]));
    }
    tendonComponents[static_cast<size_t>(t)] = tendon.get();
    root->addComponent(std::move(tendon));
  }

  // Tendon and slider-crank actuators live on the model root; joint actuators
  // live on their driven body, and a rod's twist actuators on its node.
  struct TwistActuator {
    int flex = -1;
    std::shared_ptr<PhActuatorComponent3d> actuator;
  };
  std::vector<TwistActuator> twistActuators;
  for (int a = 0; a < model->nu; ++a) {
    if (model->actuator_trntype[a] == mjTRN_SLIDERCRANK) {
      const int crankSite = model->actuator_trnid[2 * a];
      const int sliderSite = model->actuator_trnid[2 * a + 1];
      if (crankSite < 0 || crankSite >= model->nsite || sliderSite < 0 ||
          sliderSite >= model->nsite)
        continue;
      const int crankOwner =
          physicalOwner[static_cast<size_t>(model->site_bodyid[crankSite])];
      const int sliderOwner =
          physicalOwner[static_cast<size_t>(model->site_bodyid[sliderSite])];
      if (!bodyRigid[static_cast<size_t>(crankOwner)] ||
          !bodyRigid[static_cast<size_t>(sliderOwner)])
        continue;
      PhPhysicsSliderCrankDesc transmission;
      transmission.crankBodyId =
          bodyRigid[static_cast<size_t>(crankOwner)]->id();
      transmission.sliderBodyId =
          bodyRigid[static_cast<size_t>(sliderOwner)]->id();
      transmission.crankLocalAnchor =
          bodyLocalPoint(data, crankOwner, data->site_xpos + 3 * crankSite);
      transmission.sliderLocalAnchor =
          bodyLocalPoint(data, sliderOwner, data->site_xpos + 3 * sliderSite);
      const mjtNum *sliderMatrix = data->site_xmat + 9 * sliderSite;
      const mjtNum sliderAxis[3]{sliderMatrix[2], sliderMatrix[5],
                                 sliderMatrix[8]};
      const PhVector3f worldAxis = toPhantom(sliderAxis);
      transmission.sliderLocalAxis =
          toPhantomRotation(data->xquat + 4 * sliderOwner).inverse() *
          worldAxis;
      transmission.sliderLocalAxis.normalize();
      transmission.crankLength =
          static_cast<float>(model->actuator_cranklength[a]);
      auto actuator = std::make_shared<PhActuatorComponent3d>();
      actuator->setId("mjact_" + std::to_string(a));
      applyActuatorSettings(*actuator, model, data, a);
      actuator->setSliderCrank(std::move(transmission));
      root->addComponent(std::move(actuator));
      continue;
    }
    if (model->actuator_trntype[a] == mjTRN_TENDON) {
      const int tendonId = model->actuator_trnid[2 * a];
      if (tendonId < 0 ||
          tendonId >= static_cast<int>(tendonComponents.size()) ||
          !tendonComponents[static_cast<size_t>(tendonId)])
        continue; // its tendon was not importable
      auto actuator = std::make_shared<PhActuatorComponent3d>();
      applyActuatorSettings(*actuator, model, data, a);
      actuator->setTargetTendon(PhRef<PhTendonComponent3d>(
          tendonComponents[static_cast<size_t>(tendonId)]));
      root->addComponent(std::move(actuator));
      continue;
    }
    // Adhesion: the actuator sticks a whole body's geoms to what they touch,
    // rather than driving a coordinate. It becomes a Body-target actuator on
    // the body's node, carrying the adhesion gain (max force per unit control).
    if (model->actuator_trntype[a] == mjTRN_BODY) {
      const int bodyId = model->actuator_trnid[2 * a];
      if (bodyId < 0 || bodyId >= model->nbody)
        continue;
      auto *body = bodyRigid[static_cast<size_t>(bodyId)];
      if (!body)
        continue;
      auto actuator = std::make_shared<PhActuatorComponent3d>();
      applyActuatorSettings(*actuator, model, data, a);
      actuator->setGain(
          static_cast<float>(model->actuator_gainprm[a * mjNGAIN]));
      actuator->setTargetBody(PhRef<PhRigidBodyComponent3d>(body));
      bodyNodes[static_cast<size_t>(bodyId)]->addComponent(std::move(actuator));
      continue;
    }
    // A site transmission pushes the site's body with the gear as a wrench in
    // the site's frame. The actuator sits on the site's node, which is that
    // frame. One measured against a reference site is not carried.
    if (model->actuator_trntype[a] == mjTRN_SITE) {
      const int site = model->actuator_trnid[2 * a];
      if (site < 0 || site >= model->nsite ||
          model->actuator_trnid[2 * a + 1] >= 0 ||
          !siteNodes[static_cast<size_t>(site)])
        continue;
      auto *body = bodyRigid[static_cast<size_t>(model->site_bodyid[site])];
      if (!body)
        continue;
      auto actuator = std::make_shared<PhActuatorComponent3d>();
      applyActuatorSettings(*actuator, model, data, a);
      actuator->setTargetBody(PhRef<PhRigidBodyComponent3d>(body));
      const mjtNum *gear = model->actuator_gear + 6 * a;
      actuator->setForceGear(toPhantom(gear));
      actuator->setTorqueGear(toPhantomAxial(gear + 3));
      siteNodes[static_cast<size_t>(site)]->addComponent(std::move(actuator));
      continue;
    }
    if (model->actuator_trntype[a] != mjTRN_JOINT)
      continue;
    const int jointId = model->actuator_trnid[2 * a];
    if (jointId < 0 || jointId >= model->njnt)
      continue;
    PhJointComponent3d *jointComp =
        jointComponents[static_cast<size_t>(jointId)];
    if (const auto &twist = twistJoints[static_cast<size_t>(jointId)];
        !jointComp && twist.flex >= 0) {
      // Its deformable does not exist yet; it is pointed at it below.
      auto actuator = std::make_shared<PhActuatorComponent3d>();
      applyActuatorSettings(*actuator, model, data, a);
      actuator->setTwistEdge(twist.edge);
      twistActuators.push_back({twist.flex, std::move(actuator)});
      continue;
    }
    if (!jointComp)
      continue; // e.g. actuator on a free joint

    auto actuator = std::make_shared<PhActuatorComponent3d>();
    applyActuatorSettings(*actuator, model, data, a);
    actuator->setSettings(pluginSettings.get(model, model->actuator_plugin[a]));
    pluginSettings.setActivations(model->actuator_plugin[a],
                                  model->actuator_actnum[a]);
    actuator->setTargetJoint(PhRef<PhJointComponent3d>(jointComp));
    const int childBody = model->jnt_bodyid[jointId];
    bodyNodes[static_cast<size_t>(childBody)]->addComponent(
        std::move(actuator));
  }

  std::unordered_map<std::string, std::shared_ptr<PhCollisionShapeResource>>
      collisionShapeBySignature;
  std::unordered_map<std::string, std::shared_ptr<PhPhysicsMaterialResource>>
      physicsMaterialBySignature;
  for (int g = 0; g < model->ngeom; ++g) {
    const int bodyId = model->geom_bodyid[g];
    PhNode3d *bodyNode = bodyNodes[static_cast<size_t>(bodyId)];
    if (!bodyNode)
      continue;
    const int geomType = model->geom_type[g];
    const mjtNum *size = model->geom_size + 3 * g;
    const mjtNum *pos = model->geom_pos + 3 * g;
    const mjtNum *quat = model->geom_quat + 4 * g;
    const bool isMesh = geomType == mjGEOM_MESH || geomType == mjGEOM_SDF;
    const int meshId = isMesh ? model->geom_dataid[g] : -1;

    // One node per geom, carrying both its collider and its visual mesh, posed
    // at the geom's converted local pose. The snapshot resolves the collider to
    // the nearest body and states it in that body's frame, so editing this node
    // moves collision and rendering together.
    const char *geomName = mj_id2name(model, mjOBJ_GEOM, g);
    auto *geomNode = bodyNode->createChild(
        geomName ? geomName : ("geom_" + std::to_string(g)));
    setLocalPose(*geomNode, pos, quat);

    // The visual mesh doubles as the collision geometry; fall back to the
    // bounding box when there is none to hand.
    const bool participatesInContacts =
        model->geom_contype[g] != 0 || model->geom_conaffinity[g] != 0;
    if (participatesInContacts || tendonWrapGeom[static_cast<size_t>(g)]) {
      const std::string shapeSignature = geomShapeKey(model, g);
      auto shapeIt = collisionShapeBySignature.find(shapeSignature);
      std::shared_ptr<PhCollisionShapeResource> shape =
          shapeIt == collisionShapeBySignature.end() ? nullptr
                                                     : shapeIt->second;
      if (!shape) {
        if (isMesh) {
          auto collisionMesh =
              visuals
                  ? visuals->findMesh(PhMujocoContainer3dResource::meshId(g))
                  : buildMeshFromModel(model, meshId,
                                       geomAlbedoTexId(model, g));
          shape = makeMeshShape(model, meshId, std::move(collisionMesh),
                                geomType == mjGEOM_SDF);
          if (!shape)
            shape = makeMeshAabbBox(model, meshId);
        } else {
          shape = makeCollisionShape(geomType, size);
        }
        if (shape) {
          shape->setId("mjshape_shared_" +
                       std::to_string(collisionShapeBySignature.size()));
          collisionShapeBySignature.emplace(shapeSignature, shape);
        }
      }
      if (!shape)
        continue;
      auto collider = std::make_shared<PhColliderComponent3d>();
      collider->setId("mjcol_" + std::to_string(g));
      collider->setShape(PhRef<PhCollisionShapeResource>(shape));
      collider->setContactMargin(static_cast<float>(model->geom_margin[g]));
      collider->setSettings(pluginSettings.get(model, model->geom_plugin[g]));
      const mjtNum *surfaceVelocity = model->geom_surfacevel + 6 * g;
      collider->setSurfaceLinearVelocity(toPhantom(surfaceVelocity));
      collider->setSurfaceAngularVelocity(toPhantomAxial(surfaceVelocity + 3));
      collider->setLayer(static_cast<uint32_t>(model->geom_contype[g]));
      collider->setMask(static_cast<uint32_t>(model->geom_conaffinity[g]));
      // Carry the geom's sliding friction so contacts damp like the source
      // model (MuJoCo's default is 1.0; a scene may set much less, e.g. .2
      // balloons).
      const std::string materialSignature = geomPhysicsMaterialKey(model, g);
      auto materialIt = physicsMaterialBySignature.find(materialSignature);
      std::shared_ptr<PhPhysicsMaterialResource> material =
          materialIt == physicsMaterialBySignature.end() ? nullptr
                                                         : materialIt->second;
      if (!material) {
        material = std::make_shared<PhPhysicsMaterialResource>();
        material->setId("mjphysmat_shared_" +
                        std::to_string(physicsMaterialBySignature.size()));
        const int contactDimensions = model->geom_condim[g];
        material->setContactDimensions(contactDimensions);
        material->setFriction(static_cast<float>(model->geom_friction[3 * g]));
        material->setTorsionalFriction(
            static_cast<float>(model->geom_friction[3 * g + 1]));
        material->setRollingFriction(
            static_cast<float>(model->geom_friction[3 * g + 2]));
        // Contact softness is MuJoCo's own vocabulary, so it travels as
        // backend settings on the material rather than as engine-level fields.
        auto contact = std::make_shared<PhMujocoContactSettingsResource>();
        contact->setTimeConstant(
            static_cast<float>(model->geom_solref[mjNREF * g]));
        contact->setDampingRatio(
            static_cast<float>(model->geom_solref[mjNREF * g + 1]));
        contact->setMinImpedance(
            static_cast<float>(model->geom_solimp[mjNIMP * g]));
        contact->setMaxImpedance(
            static_cast<float>(model->geom_solimp[mjNIMP * g + 1]));
        contact->setImpedanceWidth(
            static_cast<float>(model->geom_solimp[mjNIMP * g + 2]));
        contact->setImpedanceMidpoint(
            static_cast<float>(model->geom_solimp[mjNIMP * g + 3]));
        contact->setImpedancePower(
            static_cast<float>(model->geom_solimp[mjNIMP * g + 4]));
        contact->setContactDimensions(contactDimensions);
        contact->setContactGap(static_cast<float>(model->geom_gap[g]));
        contact->setPriority(model->geom_priority[g]);
        contact->setAdhesion(static_cast<float>(model->geom_adhesion[g]));
        material->setSettings(
            PhRef<PhPhysicsSettingsResource>(std::move(contact)));
        physicsMaterialBySignature.emplace(materialSignature, material);
      }
      collider->setMaterial(PhRef<PhPhysicsMaterialResource>(material));
      geomNode->addComponent(std::move(collider));
    }

    for (int sensorIndex = 0; sensorIndex < model->nsensor; ++sensorIndex) {
      if (model->sensor_type[sensorIndex] != mjSENS_TACTILE ||
          model->sensor_refid[sensorIndex] != g)
        continue;
      if (auto sensor = makeTactileSensor(model, sensorIndex))
        geomNode->addComponent(std::move(sensor));
    }

    // Collision-only geoms (groups 3+) keep their collider but get no visual:
    // rendering them z-fights with and hides the real surfaces they wrap.
    if (!isRenderableGeom(model, g))
      continue;

    // Visual on the same geom node. Primitives use the engine's canonical
    // frame; mesh geoms use the converted model triangles. Prefer the
    // container's published resource so the reference survives a save/load
    // round trip; fall back to a private copy when there is none.
    std::shared_ptr<PhMesh3dResource> mesh;
    if (visuals)
      mesh = visuals->findMesh(PhMujocoContainer3dResource::meshId(g));
    if (!mesh)
      mesh = isMesh
                 ? buildMeshFromModel(model, meshId, geomAlbedoTexId(model, g))
                 : makeVisualMesh(geomType, size);
    if (!mesh)
      continue;

    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    geomNode->addComponent(std::move(meshComp));

    std::shared_ptr<PhMaterial3dResource> material;
    if (visuals)
      material =
          visuals->findMaterial(PhMujocoContainer3dResource::materialId(g));
    if (!material)
      material = makeGeomMaterial(model, g);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials({std::move(material)});
    renderer->setCastShadows(model->geom_castshadow[g] != 0);
    geomNode->addComponent(std::move(renderer));
  }

  std::vector<std::shared_ptr<PhMesh3dResource>> inlineFlexMeshes;
  for (int f = 0; f < model->nflex; ++f) {
    std::shared_ptr<PhMesh3dResource> mesh;
    if (visuals)
      mesh = visuals->findMesh(PhMujocoContainer3dResource::flexMeshId(f));
    if (!mesh) {
      if (inlineFlexMeshes.empty())
        inlineFlexMeshes = buildFlexMeshes(model, data);
      mesh = inlineFlexMeshes[static_cast<size_t>(f)];
    }
    // A one-dimensional flex has edges but no render triangles, so MuJoCo's
    // visual scene does not publish a mesh for it. Keep the deformable and let
    // PhDeformableComponent3d build its dynamic cable tube from those edges.
    if (!mesh)
      mesh = std::make_shared<PhMesh3dResource>();

    const char *flexName = mj_id2name(model, mjOBJ_FLEX, f);
    auto *flexNode = bodyNodes[0]->createChild(
        flexName ? flexName : ("flex_" + std::to_string(f)));
    flexNode->setId("mjflex_" + std::to_string(f));
    auto meshComponent = std::make_shared<PhMeshComponent3d>();
    meshComponent->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    flexNode->addComponent(std::move(meshComponent));

    auto deformable = std::make_shared<PhDeformableComponent3d>();
    deformable->setId("mjdef_" + std::to_string(f));
    deformable->setDimension(model->flex_dim[f]);
    auto dof = deformableDofFromMujoco(model->flex_interp[f]);
    if (flexName) {
      const auto authored = sourceFlexSettings.find(flexName);
      if (authored != sourceFlexSettings.end() && authored->second.hasDof) {
        dof = authored->second.dof;
        deformable->setPlanar(authored->second.planar);
      }
    }
    deformable->setDof(dof);
    // Cells are counted along MuJoCo's axes; Phantom's Y is MuJoCo's Z.
    if (model->flex_interp[f] != 0)
      deformable->setCellCount({model->flex_cellnum[3 * f],
                                model->flex_cellnum[3 * f + 2],
                                model->flex_cellnum[3 * f + 1]});
    const int vertexAddress = model->flex_vertadr[f];
    const int vertexCount = model->flex_vertnum[f];
    std::vector<PhVector3f> vertices;
    vertices.reserve(static_cast<size_t>(vertexCount));
    for (int i = 0; i < vertexCount; ++i)
      vertices.push_back(
          toPhantom(data->flexvert_xpos + 3 * (vertexAddress + i)));
    deformable->setVertices(std::move(vertices));
    if (startsDeformed(model, data, f))
      deformable->setRestVertices(flexRestVertices(model, f));

    const int elementSize = model->flex_dim[f] + 1;
    const int elementCount = model->flex_elemnum[f] * elementSize;
    const int elementAddress = model->flex_elemdataadr[f];
    std::vector<uint32_t> elements;
    elements.reserve(static_cast<size_t>(elementCount));
    // A triangle or tetrahedron turns over in the mirror; an edge does not.
    const auto corner = [elementSize](int i) {
      return elementSize >= 3 ? i - i % elementSize + kRewound[i % elementSize]
                              : i;
    };
    for (int i = 0; i < elementCount; ++i)
      elements.push_back(
          static_cast<uint32_t>(model->flex_elem[elementAddress + corner(i)]));
    deformable->setElements(std::move(elements));

    std::vector<uint32_t> fixedVertices;
    std::vector<PhPhysicsDeformablePin> pins;
    std::vector<uint32_t> softPins;
    std::vector<PhPhysicsDeformableControlPin> controlPins;
    const auto appendPin = [&](uint32_t vertex, int targetBodyId) {
      if (vertex >= static_cast<uint32_t>(vertexCount) || targetBodyId <= 0 ||
          targetBodyId >= model->nbody) {
        fixedVertices.push_back(vertex);
        return;
      }
      auto *targetBody = bodyRigid[static_cast<size_t>(targetBodyId)];
      if (!targetBody) {
        fixedVertices.push_back(vertex);
        return;
      }
      pins.push_back(
          {vertex, targetBody->id(),
           bodyLocalPoint(data,
                          physicalOwner[static_cast<size_t>(targetBodyId)],
                          data->flexvert_xpos + 3 * (vertexAddress + vertex))});
    };

    // A <flexcomp><pin> vertex is compiled directly onto the containing body
    // instead of getting a generated three-slider particle body. Recover that
    // implicit attachment before processing explicit equality/connect pins.
    if (model->flex_interp[f] == 0) {
      for (int i = 0; i < vertexCount; ++i) {
        const int bodyId = model->flex_vertbodyid[vertexAddress + i];
        if (bodyId < 0 || bodyId >= model->nbody ||
            generatedFlexOwner[static_cast<size_t>(bodyId)] == f)
          continue;
        appendPin(static_cast<uint32_t>(i), bodyId);
      }
    } else {
      const FlexNodeGrid grid(model, f);
      const int nodeAddress = model->flex_nodeadr[f];
      const int nodeCount = model->flex_nodenum[f];
      // A node no vertex depends on is not an attachment of the surface:
      // MuJoCo holds the nodes of empty cells (no mesh inside) on the parent
      // only to keep them still.
      std::vector<bool> drivesSurface(static_cast<size_t>(nodeCount), false);
      // Every node of a shell's cage carries some of its elasticity.
      for (int i = 0; i < nodeCount; ++i)
        for (int vertex = 0;
             vertex < vertexCount && !drivesSurface[static_cast<size_t>(i)];
             ++vertex)
          drivesSurface[static_cast<size_t>(i)] =
              grid.shell || grid.moves(vertex, i);
      std::vector<int> controlTargets(static_cast<size_t>(nodeCount), -1);
      for (int i = 0; i < nodeCount; ++i) {
        const int bodyId = model->flex_nodebodyid[nodeAddress + i];
        if (bodyId < 0 || bodyId >= model->nbody ||
            !drivesSurface[static_cast<size_t>(i)] ||
            (bodyId > 0 &&
             generatedFlexOwner[static_cast<size_t>(bodyId)] == f))
          continue;
        controlTargets[static_cast<size_t>(i)] = bodyId;
        std::string targetId;
        if (bodyId > 0) {
          auto *targetBody = bodyRigid[static_cast<size_t>(bodyId)];
          if (targetBody)
            targetId = targetBody->id();
        }
        controlPins.push_back(
            {static_cast<uint32_t>(grid.controlPoint(i)), std::move(targetId)});
      }

      // Jolt and Bullet operate on the rendered mesh rather than MuJoCo's
      // interpolation nodes. Preserve every vertex whose complete
      // interpolation support is attached to the same body.
      std::unordered_set<uint32_t> constrainedVertices;
      std::unordered_map<int, size_t> constraintCounts;
      for (int vertex = 0; vertex < vertexCount; ++vertex) {
        int targetBodyId = -1;
        bool fullyPinned = true;
        for (int node = 0; node < nodeCount; ++node) {
          if (!grid.moves(vertex, node))
            continue;
          const int candidate = controlTargets[static_cast<size_t>(node)];
          if (candidate < 0 ||
              (targetBodyId >= 0 && candidate != targetBodyId)) {
            fullyPinned = false;
            break;
          }
          targetBodyId = candidate;
        }
        if (fullyPinned && targetBodyId >= 0) {
          appendPin(static_cast<uint32_t>(vertex), targetBodyId);
          constrainedVertices.insert(static_cast<uint32_t>(vertex));
          ++constraintCounts[targetBodyId];
        }
      }

      // Curved meshes can touch a controlled grid face at fewer vertices than
      // there are pinned control points. Add only enough nearest existing
      // vertices to represent the missing attachments; no topology is added.
      std::unordered_map<int, size_t> requiredCounts;
      for (int target : controlTargets)
        if (target >= 0)
          ++requiredCounts[target];
      for (int node = 0; node < nodeCount; ++node) {
        const int targetBodyId = controlTargets[static_cast<size_t>(node)];
        if (targetBodyId < 0 ||
            constraintCounts[targetBodyId] >= requiredCounts[targetBodyId])
          continue;
        uint32_t nearest = static_cast<uint32_t>(vertexCount);
        float nearestDistance = std::numeric_limits<float>::max();
        for (int vertex = 0; vertex < vertexCount; ++vertex) {
          const uint32_t index = static_cast<uint32_t>(vertex);
          if (constrainedVertices.count(index))
            continue;
          const float distance = grid.distanceSquared(data, vertex, node);
          if (distance < nearestDistance) {
            nearest = index;
            nearestDistance = distance;
          }
        }
        if (nearest < static_cast<uint32_t>(vertexCount)) {
          constrainedVertices.insert(nearest);
          ++constraintCounts[targetBodyId];
          appendPin(nearest, targetBodyId);
        }
      }
    }

    std::vector<uint32_t> softControlPins;
    for (int e = 0; e < model->neq; ++e) {
      if (!model->eq_active0[e] || model->eq_type[e] != mjEQ_CONNECT ||
          model->eq_objtype[e] != mjOBJ_BODY)
        continue;
      const int bodyA = model->eq_obj1id[e];
      const int bodyB = model->eq_obj2id[e];
      const auto appendEqualityPin = [&](int generatedBody, int otherBody) {
        if (generatedBody < 0 || generatedBody >= model->nbody ||
            generatedFlexOwner[static_cast<size_t>(generatedBody)] != f ||
            otherBody < 0 || otherBody >= model->nbody ||
            generatedFlexBody[static_cast<size_t>(otherBody)])
          return;
        // The vertex or node keeps its own freedom and an equality pulls it
        // back, unlike a <pin>, which leaves it none.
        deformable->setSoftPinSolref(
            {static_cast<float>(model->eq_solref[mjNREF * e]),
             static_cast<float>(model->eq_solref[mjNREF * e + 1])});
        std::array<float, 5> solimp{};
        for (int i = 0; i < mjNIMP; ++i)
          solimp[static_cast<size_t>(i)] =
              static_cast<float>(model->eq_solimp[mjNIMP * e + i]);
        deformable->setSoftPinSolimp(solimp);
        const int index =
            generatedFlexVertex[static_cast<size_t>(generatedBody)];
        if (model->flex_interp[f] == 0) {
          const uint32_t vertex = static_cast<uint32_t>(index);
          softPins.push_back(vertex);
          appendPin(vertex, otherBody);
          return;
        }
        std::string targetId;
        if (auto *target = otherBody > 0
                               ? bodyRigid[static_cast<size_t>(otherBody)]
                               : nullptr)
          targetId = target->id();
        const FlexNodeGrid grid(model, f);
        const auto controlPoint =
            static_cast<uint32_t>(grid.controlPoint(index));
        controlPins.push_back({controlPoint, targetId});
        softControlPins.push_back(controlPoint);
        // Jolt and Bullet hold the rendered mesh, so the vertex nearest the
        // node stands in for it.
        uint32_t nearest = static_cast<uint32_t>(vertexCount);
        float nearestDistance = std::numeric_limits<float>::max();
        for (int vertex = 0; vertex < vertexCount; ++vertex) {
          const uint32_t candidate = static_cast<uint32_t>(vertex);
          if (std::ranges::any_of(pins, [&](const auto &pin) {
                return pin.vertex == candidate;
              }))
            continue;
          const float distance = grid.distanceSquared(data, vertex, index);
          if (distance < nearestDistance) {
            nearest = candidate;
            nearestDistance = distance;
          }
        }
        if (nearest < static_cast<uint32_t>(vertexCount)) {
          softPins.push_back(nearest);
          appendPin(nearest, otherBody);
        }
      };
      appendEqualityPin(bodyA, bodyB);
      appendEqualityPin(bodyB, bodyA);
    }
    deformable->setSoftControlPins(std::move(softControlPins));
    std::sort(fixedVertices.begin(), fixedVertices.end());
    fixedVertices.erase(std::unique(fixedVertices.begin(), fixedVertices.end()),
                        fixedVertices.end());
    deformable->setFixedVertices(std::move(fixedVertices));
    std::sort(pins.begin(), pins.end(),
              [](const auto &a, const auto &b) { return a.vertex < b.vertex; });
    pins.erase(std::unique(pins.begin(), pins.end(),
                           [](const auto &a, const auto &b) {
                             return a.vertex == b.vertex &&
                                    a.bodyId == b.bodyId;
                           }),
               pins.end());
    deformable->setPins(std::move(pins));
    deformable->setSoftPins(std::move(softPins));
    std::sort(controlPins.begin(), controlPins.end(),
              [](const auto &a, const auto &b) {
                return a.controlPoint < b.controlPoint;
              });
    controlPins.erase(std::unique(controlPins.begin(), controlPins.end(),
                                  [](const auto &a, const auto &b) {
                                    return a.controlPoint == b.controlPoint &&
                                           a.bodyId == b.bodyId;
                                  }),
                      controlPins.end());
    deformable->setControlPins(std::move(controlPins));

    const int textureAddress = model->flex_texcoordadr[f];
    if (textureAddress >= 0) {
      std::vector<uint32_t> elementTextureCoordinates;
      elementTextureCoordinates.reserve(static_cast<size_t>(elementCount));
      uint32_t maximumTextureCoordinate = 0;
      bool validTextureCoordinates = true;
      for (int i = 0; i < elementCount; ++i) {
        const int sourceCoordinate =
            model->flex_elemtexcoord[elementAddress + corner(i)];
        if (sourceCoordinate < 0) {
          validTextureCoordinates = false;
          break;
        }
        const uint32_t coordinate = static_cast<uint32_t>(sourceCoordinate);
        elementTextureCoordinates.push_back(coordinate);
        maximumTextureCoordinate =
            std::max(maximumTextureCoordinate, coordinate);
      }
      if (validTextureCoordinates) {
        std::vector<PhVector2f> textureCoordinates;
        textureCoordinates.reserve(
            static_cast<size_t>(maximumTextureCoordinate) + 1);
        for (uint32_t i = 0; i <= maximumTextureCoordinate; ++i) {
          const float *coordinate =
              model->flex_texcoord + 2 * (textureAddress + static_cast<int>(i));
          textureCoordinates.emplace_back(coordinate[0], coordinate[1]);
        }
        deformable->setTextureCoordinates(std::move(textureCoordinates));
        deformable->setElementTextureCoordinates(
            std::move(elementTextureCoordinates));
      }
    }

    float generatedMass = 0.0f;
    int generatedCount = 0;
    float attachedMass = 0.0f;
    std::unordered_set<int> massBodies;
    const bool interpolated = model->flex_interp[f] != 0;
    const int massAddress =
        interpolated ? model->flex_nodeadr[f] : vertexAddress;
    const int massCount = interpolated ? model->flex_nodenum[f] : vertexCount;
    for (int i = 0; i < massCount; ++i) {
      const int bodyId = interpolated ? model->flex_nodebodyid[massAddress + i]
                                      : model->flex_vertbodyid[massAddress + i];
      if (bodyId <= 0 || !massBodies.insert(bodyId).second)
        continue;
      const float bodyMass = static_cast<float>(model->body_mass[bodyId]);
      attachedMass += bodyMass;
      if (generatedFlexOwner[static_cast<size_t>(bodyId)] == f) {
        generatedMass += bodyMass;
        ++generatedCount;
        // A model that builds its vertex bodies by hand can damp their
        // sliders, which a generated one never does.
        if (const int dof = model->body_dofadr[bodyId]; dof >= 0)
          deformable->setVertexDamping(
              static_cast<float>(model->dof_damping[dof]));
      }
    }
    // MuJoCo spreads a vertex flex's mass over every vertex, and the share of a
    // pinned one is carried by nothing. What the free vertices weigh is
    // therefore less than what the model states; the model's figure is the one
    // that reproduces it. An interpolated flex gives it all to its free nodes.
    if (!interpolated && generatedCount > 0 && generatedCount < vertexCount)
      generatedMass *=
          static_cast<float>(vertexCount) / static_cast<float>(generatedCount);
    deformable->setMass(std::max(
        generatedMass > 0.0f ? generatedMass : attachedMass, 0.000001f));
    deformable->setRadius(static_cast<float>(model->flex_radius[f]));
    deformable->setLayer(static_cast<uint32_t>(model->flex_contype[f]));
    deformable->setMask(static_cast<uint32_t>(model->flex_conaffinity[f]));
    deformable->setContactDimensions(model->flex_condim[f]);
    deformable->setFriction(
        {static_cast<float>(model->flex_friction[3 * f]),
         static_cast<float>(model->flex_friction[3 * f + 1]),
         static_cast<float>(model->flex_friction[3 * f + 2])});
    deformable->setContactSolref(
        {static_cast<float>(model->flex_solref[mjNREF * f]),
         static_cast<float>(model->flex_solref[mjNREF * f + 1])});
    std::array<float, 5> solimp{};
    for (int i = 0; i < mjNIMP; ++i)
      solimp[static_cast<size_t>(i)] =
          static_cast<float>(model->flex_solimp[mjNIMP * f + i]);
    deformable->setContactSolimp(solimp);
    deformable->setContactMargin(static_cast<float>(model->flex_margin[f]));
    deformable->setContactGap(static_cast<float>(model->flex_gap[f]));
    deformable->setContactPriority(model->flex_priority[f]);
    deformable->setIntersectionFreeContact(model->flex_ipc[f] != 0);
    deformable->setAdhesion(static_cast<float>(model->flex_adhesion[f]));
    deformable->setAdhesionSide(sideFromMujoco(model->flex_adhesionside[f]));
    deformable->setSelfCollision(
        selfCollisionFromMujoco(model->flex_selfcollide[f]));
    deformable->setEquality(equalityFromMujoco(model->flex_edgeequality[f]));
    for (int equality = 0; equality < model->neq; ++equality) {
      if ((model->eq_type[equality] != mjEQ_FLEX &&
           model->eq_type[equality] != mjEQ_FLEXSTRAIN) ||
          model->eq_obj1id[equality] != f)
        continue;
      deformable->setEdgeSolref(
          {static_cast<float>(model->eq_solref[mjNREF * equality]),
           static_cast<float>(model->eq_solref[mjNREF * equality + 1])});
      std::array<float, 5> edgeSolimp{};
      for (int i = 0; i < mjNIMP; ++i)
        edgeSolimp[static_cast<size_t>(i)] =
            static_cast<float>(model->eq_solimp[mjNIMP * equality + i]);
      deformable->setEdgeSolimp(edgeSolimp);
      break;
    }
    deformable->setEdgeStiffness(
        static_cast<float>(model->flex_edgestiffness[f]));
    deformable->setEdgeDamping(static_cast<float>(model->flex_edgedamping[f]));
    deformable->setElasticDamping(static_cast<float>(model->flex_damping[f]));
    // Compiled: a single authored value is already the bending one too where
    // MuJoCo makes it so.
    deformable->setYieldStrain(
        {static_cast<float>(model->flex_yield[2 * f]),
         static_cast<float>(model->flex_yield[2 * f + 1])});
    if (flexName) {
      const auto authored = sourceFlexSettings.find(flexName);
      if (authored != sourceFlexSettings.end()) {
        deformable->setYoung(authored->second.young);
        deformable->setPoisson(authored->second.poisson);
        deformable->setThickness(authored->second.thickness);
        deformable->setElasticDamping(authored->second.damping);
        deformable->setElastic2d(authored->second.elastic2d);
        deformable->setSection(authored->second.section);
        deformable->setSectionSize(authored->second.sectionSize);
        deformable->setShear(authored->second.shear);
      }
    }
    auto *deformableComponent = deformable.get();
    flexNode->addComponent(std::move(deformable));

    std::shared_ptr<PhMaterial3dResource> material;
    if (visuals)
      material =
          visuals->findMaterial(PhMujocoContainer3dResource::flexMaterialId(f));
    if (!material)
      material = makeFlexMaterial(model, f);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials({std::move(material)});
    flexNode->addComponent(std::move(renderer));
    deformableComponent->refreshRenderMesh();

    for (auto &twist : twistActuators) {
      if (twist.flex != f || !twist.actuator)
        continue;
      twist.actuator->setTargetDeformable(
          PhRef<PhDeformableComponent3d>(deformableComponent));
      flexNode->addComponent(std::move(twist.actuator));
    }
  }

  mj_deleteData(data);
  mj_deleteModel(model);
  return model3d;
}

std::unique_ptr<PhNode3d> importMujocoDrop(const PhDropPayload &payload,
                                           PhDropServer &instancer) {
  // Resolve the asset first: opening it publishes the visual subresources under
  // stable ids, which the subtree then references so a saved scene can find
  // them again. `path` stays on the asset; `sourcePath` carries the MJCF file.
  std::shared_ptr<PhMujocoContainer3dResource> visuals;
  if (auto *rs = instancer.resourceServer())
    if (auto *as = instancer.assetServer())
      if (const PhAsset *asset = as->findByPath(payload.path)) {
        as->openAsset(payload.path);
        visuals = std::dynamic_pointer_cast<PhMujocoContainer3dResource>(
            rs->findById(asset->id));
      }

  const std::string &file =
      payload.sourcePath.empty() ? payload.path : payload.sourcePath;
  return importMujocoScene(file, visuals.get());
}
