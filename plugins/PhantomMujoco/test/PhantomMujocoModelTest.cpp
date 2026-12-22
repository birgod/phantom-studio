#include "PhMujocoImporter.hpp"
#include "PhMujocoPluginSettingsResource.hpp"
#include "PhMujocoProvider.hpp"
#include "PhMujocoTestModels.hpp"
#if defined(PH_TEST_BULLET)
#include <PhBulletProvider.hpp>
#endif
#if defined(PH_TEST_JOLT)
#include <PhJoltProvider.hpp>
#endif
#include "core/PhString.hpp"
#include <physics/PhPhysicsProvider.hpp>
#include <physics/PhPhysicsWorld.hpp>
#include <resource/3d/PhMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <mujoco/mujoco.h>

namespace {

// Every model of the tree is a case. Nothing is listed by hand, so the models
// a new MuJoCo release adds are covered the day the tree is replaced.
std::vector<std::string> modelFiles() {
  std::vector<std::string> files;
  std::error_code error;
  for (std::filesystem::recursive_directory_iterator
           it(phMujocoModelRoot(), error),
       end;
       !error && it != end; it.increment(error))
    if (it->is_regular_file() && it->path().extension() == ".xml")
      files.push_back(std::filesystem::relative(it->path(), phMujocoModelRoot())
                          .generic_string());
  std::ranges::sort(files);
  return files;
}

std::string readFile(const std::filesystem::path &path) {
  std::ifstream file(path);
  return {std::istreambuf_iterator<char>(file), {}};
}

// Calls `visit` with the text of `path` and of every file it includes, until
// one of them answers.
template <class Visit>
std::string searchModel(const std::filesystem::path &path, const Visit &visit,
                        std::set<std::filesystem::path> &visited) {
  if (!visited.insert(std::filesystem::weakly_canonical(path)).second)
    return {};
  const std::string xml = readFile(path);
  if (std::string found = visit(xml); !found.empty())
    return found;
  static const std::regex include(R"re(<include\s+file="([^"]+)")re");
  for (std::sregex_iterator it(xml.begin(), xml.end(), include), end; it != end;
       ++it)
    if (std::string found =
            searchModel(path.parent_path() / (*it)[1].str(), visit, visited);
        !found.empty())
      return found;
  return {};
}

// The first MuJoCo plugin the model names that this build has not registered.
// Empty when the model asks for nothing this build lacks.
std::string missingPlugin(const std::filesystem::path &path) {
  std::set<std::filesystem::path> visited;
  return searchModel(
      path,
      [](const std::string &xml) -> std::string {
        static const std::regex plugin(R"re(\bplugin="([^"]+)")re");
        for (std::sregex_iterator it(xml.begin(), xml.end(), plugin), end;
             it != end; ++it)
          if (!mjp_getPlugin((*it)[1].str().c_str(), nullptr))
            return (*it)[1].str();
        return {};
      },
      visited);
}

// Whether the model itself states a keyframe. One it merely inherits from a
// model it attaches does not count: the importer starts from a model's own
// first keyframe, and so does the reference it is compared against.
bool authorsKeyframe(const std::filesystem::path &path) {
  std::set<std::filesystem::path> visited;
  return !searchModel(
              path,
              [](const std::string &xml) -> std::string {
                static const std::regex key(R"re(<key[\s/>])re");
                return std::regex_search(xml, key) ? "key" : "";
              },
              visited)
              .empty();
}

bool isFinite(const PhVector3f &v) {
  return std::isfinite(v.x()) && std::isfinite(v.y()) && std::isfinite(v.z());
}

// Imports a model of the tree into `scene`, or skips the running test when the
// model names a MuJoCo plugin this build does not have.
void importModel(const std::string &relative, PhScene3d &scene,
                 PhMujocoContainer3dResource *visuals = nullptr) {
  const std::string path = phMujocoModel(relative);
  // Importing first gives the bundled MuJoCo plugin libraries their chance to
  // register, so "missing" below means missing from this build.
  auto root = importMujocoScene(path, visuals);
  if (!root) {
    if (const std::string plugin = missingPlugin(path); !plugin.empty()) {
      GTEST_SKIP() << "MuJoCo plugin '" << plugin << "' is not in this build";
    }
  }
  ASSERT_NE(root, nullptr);
  scene.rootNode()->addChild(std::move(root));
}

struct Backend {
  const char *name;
  std::unique_ptr<PhPhysicsProvider> (*create)();
};

std::vector<Backend> backends() {
  std::vector<Backend> all;
  all.push_back({"Mujoco", [] {
                   return std::unique_ptr<PhPhysicsProvider>(
                       std::make_unique<PhMujocoProvider>());
                 }});
#if defined(PH_TEST_JOLT)
  all.push_back({"Jolt", [] {
                   return std::unique_ptr<PhPhysicsProvider>(
                       std::make_unique<PhJoltProvider>());
                 }});
#endif
#if defined(PH_TEST_BULLET)
  all.push_back({"Bullet", [] {
                   return std::unique_ptr<PhPhysicsProvider>(
                       std::make_unique<PhBulletProvider>());
                 }});
#endif
  return all;
}

// What a backend is known to get wrong, and why. A listed case is asserted to
// still fail, so an entry cannot outlive the bug it records.
const char *knownFailure(const std::string &model, std::string_view backend) {
  struct Known {
    const char *model;
    const char *backend;
    const char *reason;
  };
  static constexpr Known known[] = {
      {"replicate/leaves.xml", "Bullet",
       "fluid drag is applied explicitly and diverges on 1e-4 kg leaves"},
  };
  for (const auto &entry : known)
    if (model == entry.model && backend == entry.backend)
      return entry.reason;
  return nullptr;
}

// Models the MuJoCo backend does not yet reproduce, and what is missing. A
// listed model is asserted to still deviate, so an entry cannot outlive its
// cause.
const char *knownDeviation(const std::string &model) {
  struct Known {
    const char *model;
    const char *reason;
  };
  static constexpr Known known[] = {
      // What MuJoCo compiles from the scene's single-precision geometry is not
      // what it compiles from the model's own.
      {"surfacevel/carousel.xml",
       "a mesh hull rebuilt from its vertices yields other contact points"},
  };

  for (const auto &entry : known)
    if (model == entry.model)
      return entry.reason;
  return nullptr;
}

// The MuJoCo plugin instances a snapshot rides: one per settings resource,
// however many bodies, colliders and actuators share it.
size_t pluginInstances(const PhPhysicsSceneSnapshot &snapshot) {
  std::set<const PhPhysicsSettingsResource *> instances;
  const auto note = [&](const auto &settings) {
    if (dynamic_cast<const PhMujocoPluginSettingsResource *>(settings.get()))
      instances.insert(settings.get());
  };
  for (const auto &body : snapshot.bodies)
    note(body.settings);
  for (const auto &collider : snapshot.colliders)
    note(collider.settings);
  for (const auto &actuator : snapshot.actuators)
    note(actuator.settings);
  return instances.size();
}

// MuJoCo is right handed and Z up, Phantom left handed and Y up: Y and Z swap.
PhVector3f toPhantom(const mjtNum *v) {
  return {static_cast<float>(v[0]), static_cast<float>(v[2]),
          static_cast<float>(v[1])};
}

using NativeModel = std::unique_ptr<mjModel, decltype(&mj_deleteModel)>;

// The model as MuJoCo compiles it from the vertices of its own compiled meshes,
// each moved by up to `size`. The faces of a hull come out of the last digits
// of its vertices, and they decide which contacts are made on it. Null for a
// model without meshes.
NativeModel recompiled(const std::string &path, double size,
                       std::mt19937 &random) {
  NativeModel result(nullptr, &mj_deleteModel);
  const std::unique_ptr<mjSpec, decltype(&mj_deleteSpec)> spec(
      mj_parseXML(path.c_str(), nullptr, nullptr, 0), &mj_deleteSpec);
  if (!spec)
    return result;
  const NativeModel first(mj_compile(spec.get(), nullptr), &mj_deleteModel);
  if (!first || first->nmesh == 0)
    return result;
  for (mjsElement *element = mjs_firstElement(spec.get(), mjOBJ_MESH); element;
       element = mjs_nextElement(spec.get(), element)) {
    mjsMesh *mesh = mjs_asMesh(element);
    const int id = mjs_getId(element);
    if (!mesh || mesh->plugin.active || id < 0 || id >= first->nmesh)
      continue;
    // Compiled vertices are in the mesh's inertial frame; back to its own.
    std::vector<float> vertices;
    for (int i = 0; i < first->mesh_vertnum[id]; ++i) {
      const float *vertex =
          first->mesh_vert + 3 * (first->mesh_vertadr[id] + i);
      const mjtNum local[3] = {vertex[0], vertex[1], vertex[2]};
      mjtNum point[3];
      mju_rotVecQuat(point, local, first->mesh_quat + 4 * id);
      mju_addTo3(point, first->mesh_pos + 3 * id);
      for (const mjtNum coordinate : point)
        vertices.push_back(static_cast<float>(
            coordinate +
            size * (random() / (0.5 * std::mt19937::max()) - 1.0)));
    }
    mjs_setString(mesh->file, "");
    mjs_setFloat(mesh->uservert, vertices.data(),
                 static_cast<int>(vertices.size()));
    mjs_setInt(mesh->userface, first->mesh_face + 3 * first->mesh_faceadr[id],
               3 * first->mesh_facenum[id]);
    mjs_setFloat(mesh->usernormal, nullptr, 0);
    mjs_setFloat(mesh->usertexcoord, nullptr, 0);
    mjs_setInt(mesh->userfacenormal, nullptr, 0);
    mjs_setInt(mesh->userfacetexcoord, nullptr, 0);
    for (int axis = 0; axis < 3; ++axis) {
      mesh->scale[axis] = 1.0;
      mesh->refpos[axis] = 0.0;
      mesh->refquat[axis + 1] = 0.0;
    }
    mesh->refquat[0] = 1.0;
  }
  result.reset(mj_compile(spec.get(), nullptr));
  if (result && (result->nq != first->nq || result->nbody != first->nbody ||
                 result->nflexvert != first->nflexvert))
    result.reset();
  return result;
}

std::string caseName(const std::string &model) {
  std::string name =
      std::filesystem::path(model).replace_extension().generic_string();
  for (char &c : name)
    if (!PhString::isAsciiAlnum(c))
      c = '_';
  return name;
}

// Registered by hand at the end of the file rather than as TEST_P: GCC 14 on
// arm64 crashes instantiating gtest's parameter generators in this file.
class PhantomMujocoModelTest : public testing::Test {
public:
  explicit PhantomMujocoModelTest(std::string model)
      : _model(std::move(model)) {}

protected:
  const std::string _model;
};

class PhantomMujocoModelSimulationTest : public testing::Test {
public:
  PhantomMujocoModelSimulationTest(std::string model, Backend backend)
      : _model(std::move(model)), _backend(backend) {}

protected:
  const std::string _model;
  const Backend _backend;
};

#define PH_MODEL_CASE(Fixture, Name)                                           \
  class Name : public Fixture {                                                \
  public:                                                                      \
    using Fixture::Fixture;                                                    \
    void TestBody() override;                                                  \
  };

PH_MODEL_CASE(PhantomMujocoModelTest, Imports)
PH_MODEL_CASE(PhantomMujocoModelTest, TracksNative)
PH_MODEL_CASE(PhantomMujocoModelTest, VisualsSurviveReload)
PH_MODEL_CASE(PhantomMujocoModelSimulationTest, Simulates)

} // namespace

// What "the importer supports MuJoCo's models" means, stated over all of them:
// each official model becomes a scene that says what MuJoCo says, and that
// scene is the same one after a save.
void Imports::TestBody() {
  PhScene3d scene;
  importModel(_model, scene);
  if (IsSkipped() || HasFatalFailure())
    return;

  char error[1024]{};
  const std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(phMujocoModel(_model).c_str(), nullptr, error, sizeof(error)),
      &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;

  const PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();
  EXPECT_FALSE(snapshot.bodies.empty());
  EXPECT_EQ(snapshot.actuators.size(), static_cast<size_t>(native->nu));
  EXPECT_EQ(snapshot.tendons.size(), static_cast<size_t>(native->ntendon));
  ASSERT_EQ(snapshot.deformables.size(), static_cast<size_t>(native->nflex))
      << "every flex is one deformable";
  for (int flex = 0; flex < native->nflex; ++flex) {
    EXPECT_EQ(snapshot.deformables[flex].dimension, native->flex_dim[flex]);
    EXPECT_EQ(snapshot.deformables[flex].vertices.size(),
              static_cast<size_t>(native->flex_vertnum[flex]));
  }

  // A plugin instance is one thing however many bodies, geoms and actuators
  // name it: what one plugin drives finds the rest through the one they share.
  std::set<int> nativeInstances;
  for (int body = 0; body < native->nbody; ++body)
    nativeInstances.insert(native->body_plugin[body]);
  for (int geom = 0; geom < native->ngeom; ++geom)
    if (native->geom_contype[geom] || native->geom_conaffinity[geom])
      nativeInstances.insert(native->geom_plugin[geom]);
  for (int actuator = 0; actuator < native->nu; ++actuator)
    nativeInstances.insert(native->actuator_plugin[actuator]);
  nativeInstances.erase(-1);
  EXPECT_EQ(pluginInstances(snapshot), nativeInstances.size());

  // The model is authored against MuJoCo's semantics, so the import pins its
  // world to this backend instead of leaving it to whichever is the default.
  const auto worlds = scene.physicsWorlds();
  ASSERT_EQ(worlds.size(), 1u);
  EXPECT_EQ(worlds[0]->providerName(), "mujoco");

  PhScene3d reloaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      reloaded, PhScene3dArchive::saveScene(scene), nullptr, nullptr));
  const auto reloadedWorlds = reloaded.physicsWorlds();
  ASSERT_EQ(reloadedWorlds.size(), 1u);
  EXPECT_EQ(reloadedWorlds[0]->providerName(), "mujoco");
  const PhPhysicsSceneSnapshot restored = reloaded.buildPhysicsSnapshot();
  EXPECT_EQ(restored.bodies.size(), snapshot.bodies.size());
  EXPECT_EQ(restored.colliders.size(), snapshot.colliders.size());
  EXPECT_EQ(restored.joints.size(), snapshot.joints.size());
  EXPECT_EQ(restored.jointCouplings.size(), snapshot.jointCouplings.size());
  EXPECT_EQ(restored.tendons.size(), snapshot.tendons.size());
  EXPECT_EQ(restored.actuators.size(), snapshot.actuators.size());
  EXPECT_EQ(restored.deformables.size(), snapshot.deformables.size());
  EXPECT_EQ(pluginInstances(restored), pluginInstances(snapshot));
}

// The criterion the importer and the MuJoCo backend answer to: the scene, run
// by that backend, is where MuJoCo itself puts the model. Nothing here is a
// number someone chose for one model.
void TracksNative::TestBody() {
  const std::string path = phMujocoModel(_model);
  PhScene3d scene;
  importModel(_model, scene);
  if (IsSkipped() || HasFatalFailure())
    return;

  char error[1024]{};
  const std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  const std::unique_ptr<mjData, decltype(&mj_deleteData)> data(
      mj_makeData(native.get()), &mj_deleteData);
  ASSERT_NE(data, nullptr);
  // The scene keeps single precision, so the model it rebuilds starts a
  // rounding error away from MuJoCo's. Some models turn that much into
  // centimetres on their own -- a contact cap that flips which contacts it
  // keeps, a pile of grains -- and nothing rebuilt from the scene can track
  // those more closely than MuJoCo tracks itself. A second native run, nudged
  // by about one such rounding error, measures how closely that is.
  const std::unique_ptr<mjData, decltype(&mj_deleteData)> nudged(
      mj_makeData(native.get()), &mj_deleteData);
  ASSERT_NE(nudged, nullptr);
  const auto start = [&](const mjModel *model, mjData *state) {
    if (model->nkey > 0 && authorsKeyframe(path))
      mj_resetDataKeyframe(model, state, 0);
    else
      mj_resetData(model, state);
  };
  start(native.get(), data.get());
  start(native.get(), nudged.get());
  for (int i = 0; i < native->nq; ++i)
    nudged->qpos[i] += i % 2 ? 1.0e-7 : -1.0e-7;

  const PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();
  PhMujocoProvider provider;
  const auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);

  // The model's own timestep, the same number of times on both sides.
  const int steps =
      std::max(1, static_cast<int>(std::lround(0.25 / native->opt.timestep)));
  for (int i = 0; i < steps; ++i) {
    mj_step(native.get(), data.get());
    mj_step(native.get(), nudged.get());
    world->step(native->opt.timestep);
  }
  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  // A world MuJoCo refused has nothing in it, and nothing is never far from
  // anything.
  ASSERT_EQ(writeBack.deformables.size(), snapshot.deformables.size());
  ASSERT_EQ(writeBack.bodies.empty(),
            std::ranges::none_of(snapshot.bodies, [](const auto &body) {
              return body.motion != PhPhysicsBodyMotion::Static;
            }));

  float worst = 0.0f;
  std::string where;
  const auto note = [&](float distance, const std::string &what) {
    if (distance > worst || !std::isfinite(distance)) {
      worst = distance;
      where = what;
    }
  };
  // The importer names what it makes after the index MuJoCo gave it.
  for (const auto &body : writeBack.bodies) {
    if (!body.nodeId.starts_with("mjbody_"))
      continue;
    const int index = std::stoi(body.nodeId.substr(7));
    const char *name = mj_id2name(native.get(), mjOBJ_BODY, index);
    note((body.worldTransform.position() - toPhantom(data->xpos + 3 * index))
             .norm(),
         "body " + std::to_string(index) +
             (name ? " (" + std::string(name) + ")" : ""));
  }
  for (const auto &deformable : writeBack.deformables) {
    if (!deformable.deformableId.starts_with("mjdef_"))
      continue;
    const int flex = std::stoi(deformable.deformableId.substr(6));
    const int count = native->flex_vertnum[flex];
    ASSERT_EQ(deformable.worldVertices.size(), static_cast<size_t>(count));
    const mjtNum *vertices =
        data->flexvert_xpos + 3 * native->flex_vertadr[flex];
    for (int vertex = 0; vertex < count; ++vertex)
      note((deformable.worldVertices[vertex] - toPhantom(vertices + 3 * vertex))
               .norm(),
           "flex " + std::to_string(flex));
  }

  double drift = 0.0;
  const auto measureDrift = [&](const mjData &other) {
    for (int i = 0; i < 3 * native->nbody; ++i)
      drift = std::max(drift, std::abs(data->xpos[i] - other.xpos[i]));
    for (int i = 0; i < 3 * native->nflexvert; ++i)
      drift = std::max(
          drift, std::abs(data->flexvert_xpos[i] - other.flexvert_xpos[i]));
  };
  const auto tracksNative = [&] {
    return worst < std::max(1.0e-3f, 2.0f * static_cast<float>(drift));
  };
  measureDrift(*nudged);
  const char *reason = knownDeviation(_model);
  // A model whose contacts flip on a rounding error flips on some nudges and
  // not on others, so one that looks off is measured with more of them, its
  // meshes rounded as well.
  std::mt19937 random(1);
  for (int run = 0; run < 8 && !reason && !tracksNative(); ++run) {
    const double size = run % 2 ? 1.0e-8 : 1.0e-7;
    const NativeModel rounded = recompiled(path, size, random);
    const mjModel *model = rounded ? rounded.get() : native.get();
    const std::unique_ptr<mjData, decltype(&mj_deleteData)> other(
        mj_makeData(model), &mj_deleteData);
    ASSERT_NE(other, nullptr);
    start(model, other.get());
    for (int i = 0; i < model->nq; ++i)
      other->qpos[i] += size * (random() / (0.5 * std::mt19937::max()) - 1.0);
    for (int i = 0; i < steps; ++i)
      mj_step(model, other.get());
    measureDrift(*other);
  }

  const bool tracks = tracksNative();
  if (reason)
    EXPECT_FALSE(tracks) << "this tracks now; take it off knownDeviations ("
                         << reason << ")";
  else
    EXPECT_TRUE(tracks) << where << " is " << worst << " m from where MuJoCo "
                        << "puts it after " << steps << " steps (MuJoCo drifts "
                        << drift << " m from itself)";
}

template <class Component, class Visit>
void forEachComponent(PhNode3d *node, const Visit &visit) {
  for (auto *component : node->getComponents<Component>())
    visit(*component);
  for (auto *child : node->children())
    forEachComponent<Component>(child, visit);
}

// What the scene shows is built from the sub-resources the model's asset
// publishes, and a saved scene has to find every one of them again.
void VisualsSurviveReload::TestBody() {
  PhResourceServer resources;
  ASSERT_TRUE(resources.initialize());
  const auto visuals = std::make_shared<PhMujocoContainer3dResource>();
  visuals->setId("model");
  // A model MuJoCo cannot load here publishes nothing; importModel says why.
  if (visuals->loadSource(phMujocoModel(_model)))
    visuals->publishInto(resources);

  PhScene3d scene;
  importModel(_model, scene, visuals.get());
  if (IsSkipped() || HasFatalFailure())
    return;

  size_t meshes = 0;
  forEachComponent<PhMeshComponent3d>(scene.rootNode(),
                                      [&](PhMeshComponent3d &mesh) {
                                        ++meshes;
                                        EXPECT_NE(mesh.mesh().get(), nullptr);
                                      });
  EXPECT_GT(meshes, 0u);

  PhScene3d reloaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      reloaded, PhScene3dArchive::saveScene(scene), &resources, nullptr));
  size_t reloadedMeshes = 0;
  forEachComponent<PhMeshComponent3d>(
      reloaded.rootNode(), [&](PhMeshComponent3d &mesh) {
        ++reloadedMeshes;
        EXPECT_NE(mesh.mesh().get(), nullptr) << "mesh lost on reload";
      });
  EXPECT_EQ(reloadedMeshes, meshes);
  forEachComponent<PhMeshRendererComponent3d>(
      reloaded.rootNode(), [&](PhMeshRendererComponent3d &renderer) {
        for (const auto &material : renderer.materials())
          EXPECT_NE(material.get(), nullptr) << "material lost on reload";
      });
}

// ...and every backend can run it: the world is built, and a quarter second
// later everything in it is still somewhere.
void Simulates::TestBody() {
  const std::string &model = _model;
  const Backend &backend = _backend;
  PhScene3d scene;
  importModel(model, scene);
  if (IsSkipped() || HasFatalFailure())
    return;
  const PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();

  const auto provider = backend.create();
  const auto world = provider->createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 15; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);

  std::string problem;
  // A world the backend refused to build is empty, and an empty world is
  // finite.
  if (writeBack.deformables.size() != snapshot.deformables.size())
    problem = "the world lost its deformables";
  for (const auto &body : writeBack.bodies)
    if (!isFinite(body.worldTransform.position()))
      problem = "body " + body.bodyId + " is not finite";
  for (const auto &deformable : writeBack.deformables)
    if (!std::ranges::all_of(deformable.worldVertices, isFinite))
      problem = "deformable " + deformable.deformableId + " is not finite";

  if (const char *reason = knownFailure(model, backend.name))
    EXPECT_FALSE(problem.empty())
        << "this passes now; take it off knownFailures (" << reason << ")";
  else
    EXPECT_TRUE(problem.empty()) << problem;
}

namespace {

// What INSTANTIATE_TEST_SUITE_P would register, under the same names.
template <class Fixture, class Case, class... Args>
void registerCase(const char *suite, const char *test,
                  const std::string &suffix, const std::string &model,
                  Args... args) {
  testing::RegisterTest(
      suite, (test + ("/" + suffix)).c_str(), nullptr, model.c_str(), __FILE__,
      __LINE__, [=]() -> Fixture * { return new Case(model, args...); });
}

[[maybe_unused]] const bool registered = [] {
  constexpr const char *models = "Models/PhantomMujocoModelTest";
  constexpr const char *simulations = "Models/PhantomMujocoModelSimulationTest";
  const std::vector<std::string> files = modelFiles();
  for (const std::string &model : files)
    registerCase<PhantomMujocoModelTest, Imports>(models, "Imports",
                                                  caseName(model), model);
  for (const std::string &model : files)
    registerCase<PhantomMujocoModelTest, TracksNative>(models, "TracksNative",
                                                       caseName(model), model);
  for (const std::string &model : files)
    registerCase<PhantomMujocoModelTest, VisualsSurviveReload>(
        models, "VisualsSurviveReload", caseName(model), model);
  for (const std::string &model : files)
    for (const Backend &backend : backends())
      registerCase<PhantomMujocoModelSimulationTest, Simulates>(
          simulations, "Simulates", caseName(model) + "_" + backend.name, model,
          backend);
  return true;
}();

} // namespace
