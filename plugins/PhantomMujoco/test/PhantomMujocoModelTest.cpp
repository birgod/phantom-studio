#include "PhMujocoImporter.hpp"
#include "PhMujocoProvider.hpp"
#include "PhMujocoTestModels.hpp"
#include <PhNode3d.hpp>
#include <PhPhysicsWorld.hpp>
#include <PhScene3d.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <memory>
#include <mujoco/mujoco.h>
#include <regex>
#include <set>
#include <string>
#include <vector>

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

std::string caseName(const testing::TestParamInfo<std::string> &info) {
  std::string name =
      std::filesystem::path(info.param).replace_extension().generic_string();
  for (char &c : name)
    if (!std::isalnum(static_cast<unsigned char>(c)))
      c = '_';
  return name;
}

// The first MuJoCo plugin `path` (or a file it includes) names that this build
// has not registered. Empty when the model asks for nothing this build lacks.
std::string missingPlugin(const std::filesystem::path &path,
                          std::set<std::filesystem::path> &visited) {
  if (!visited.insert(std::filesystem::weakly_canonical(path)).second)
    return {};
  std::ifstream file(path);
  const std::string xml{std::istreambuf_iterator<char>(file), {}};

  static const std::regex plugin(R"re(\bplugin="([^"]+)")re");
  for (std::sregex_iterator it(xml.begin(), xml.end(), plugin), end; it != end;
       ++it)
    if (!mjp_getPlugin((*it)[1].str().c_str(), nullptr))
      return (*it)[1].str();

  static const std::regex include(R"re(<include\s+file="([^"]+)")re");
  for (std::sregex_iterator it(xml.begin(), xml.end(), include), end; it != end;
       ++it)
    if (auto missing =
            missingPlugin(path.parent_path() / (*it)[1].str(), visited);
        !missing.empty())
      return missing;
  return {};
}

bool isFinite(const PhVector3f &v) {
  return std::isfinite(v.x()) && std::isfinite(v.y()) && std::isfinite(v.z());
}

class PhantomMujocoModelTest : public testing::TestWithParam<std::string> {};

} // namespace

// The floor under every behavioural test: each official model loads, becomes a
// scene, and survives being simulated. What a particular model should *do* is
// asserted elsewhere; this is what none of them may fail to do.
TEST_P(PhantomMujocoModelTest, ImportsAndSimulates) {
  const std::string path = phMujocoModel(GetParam());

  // Importing first gives the bundled MuJoCo plugin libraries their chance to
  // register, so "missing" below means missing from this build.
  PhNode3d *root = importMujocoScene(path);
  if (!root) {
    std::set<std::filesystem::path> visited;
    if (const std::string plugin = missingPlugin(path, visited);
        !plugin.empty()) {
      GTEST_SKIP() << "MuJoCo plugin '" << plugin << "' is not in this build";
    }
  }
  ASSERT_NE(root, nullptr);
  PhScene3d scene;
  scene.getRootNode()->addChild(root);

  char error[1024]{};
  const std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;

  const PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();
  EXPECT_FALSE(snapshot.bodies.empty());
  EXPECT_EQ(snapshot.deformables.size(), static_cast<size_t>(native->nflex))
      << "every flex is one deformable";

  PhMujocoProvider provider;
  const auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 15; ++i)
    world->step(1.0 / 60.0);

  // A world MuJoCo refused to compile is empty, and an empty world is finite.
  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  EXPECT_EQ(writeBack.deformables.size(), snapshot.deformables.size());
  for (const auto &body : writeBack.bodies)
    EXPECT_TRUE(isFinite(body.worldTransform.position())) << body.bodyId;
  for (const auto &deformable : writeBack.deformables)
    EXPECT_TRUE(std::ranges::all_of(deformable.worldVertices, isFinite))
        << deformable.deformableId;
}

INSTANTIATE_TEST_SUITE_P(Models, PhantomMujocoModelTest,
                         testing::ValuesIn(modelFiles()), caseName);
