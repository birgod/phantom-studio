#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhAssetTypeDesc.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhShowClock.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhVolumeResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhVolumeMeshComponent3d.hpp>
#include <scene/3d/components/PhVolumeRendererComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/PhDropServer.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// Surfaces of volumes from files, as meshes. The files are of a kind of this
// test's own: a word for each channel, and how large it is.
namespace {

namespace fs = std::filesystem;

// One triangle up to a height, of what the file says.
class TriangleCodec : public PhVolumeCodecInterface {
public:
  using Kind = PhVolumeContents::Channel::Kind;
  std::atomic<int> made{0};
  std::atomic<int> milliseconds{0}; // that each takes
  PhVolumeSurfaceRequest asked() const {
    const std::lock_guard lock(_mutex);
    return _asked;
  }

  const char *name() const override { return "triangle"; }
  const std::vector<std::string> &extensions() const override {
    static const std::vector<std::string> kExtensions = {"trivol"};
    return kExtensions;
  }
  bool describe(const std::string &path, PhVolumeContents &out,
                std::string &) const override {
    std::ifstream in(path);
    std::string word;
    float high = 0.0f;
    while (in >> word >> high) {
      PhVolumeContents::Channel channel;
      channel.name = word;
      channel.kind = word == "density" ? Kind::Number
                     : word == "Cd"    ? Kind::Color
                                       : Kind::Shape;
      channel.cellSize = 0.1f;
      channel.box.expand(PhVector3f(0.0f, 0.0f, 0.0f));
      channel.box.expand(PhVector3f(1.0f, high, 1.0f));
      out.channels.push_back(std::move(channel));
    }
    return true;
  }
  bool read(const std::string &, const PhVolumeRequest &, PhVolumeCells &,
            std::string &) const override {
    return true;
  }
  bool surface(const std::string &path, const PhVolumeSurfaceRequest &request,
               PhVolumeSurface &out, std::string &error) const override {
    auto &self = const_cast<TriangleCodec &>(*this);
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
    ++self.made;
    {
      const std::lock_guard lock(_mutex);
      self._asked = request;
    }
    std::ifstream in(path);
    std::string word;
    float high = 0.0f;
    while (in >> word >> high) {
      if (high < 0.0f) {
        error = "it is broken";
        return false;
      }
      if (word != request.channel || high == 0.0f)
        continue;
      out.positions = {
          {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, high, 0.0f}};
      out.normals.assign(3, PhVector3f(0.0f, 0.0f, 1.0f));
      if (!request.color.empty())
        out.colors.assign(3, PhVector3f(1.0f, 0.5f, 0.0f));
      out.triangles = {0, 1, 2};
    }
    return true;
  }

private:
  mutable std::mutex _mutex;
  PhVolumeSurfaceRequest _asked;
};

class PhVolumeMesh : public ::testing::Test {
protected:
  static bool _engineReady;
  static std::shared_ptr<TriangleCodec> _codec;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
    _codec = std::make_shared<TriangleCodec>();
    PhVolumeCodecs().add(_codec);
    PhAssetTypes::invalidate();
  }
  static void TearDownTestSuite() {
    PhVolumeCodecs().remove("triangle");
    PhAssetTypes::invalidate();
    _codec.reset();
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  PhScene3d scene;
  PhNode3d *node = nullptr;
  std::shared_ptr<PhVolumeMeshComponent3d> shown;
  double now = 0.0;
  fs::path folder;

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    const auto *test = ::testing::UnitTest::GetInstance()->current_test_info();
    folder = fs::temp_directory_path() /
             (std::string("PhVolumeMeshTest_") + test->name());
    fs::remove_all(folder);
    fs::create_directories(folder);
    _codec->milliseconds = 0;
    _codec->made = 0;
    node = scene.createNode("Liquid");
    node->addComponent(std::make_shared<PhMeshComponent3d>());
    node->addComponent(std::make_shared<PhMeshRendererComponent3d>());
    shown = std::make_shared<PhVolumeMeshComponent3d>();
    node->addComponent(shown);
    scene.load();
    step();
  }
  void TearDown() override {
    std::error_code ignored;
    fs::remove_all(folder, ignored);
  }

  std::string write(const std::string &name, const std::string &text) const {
    const fs::path path = folder / name;
    std::ofstream(path) << text;
    return path.string();
  }
  std::shared_ptr<PhVolumeResource> show(const std::string &path) {
    auto volume = std::make_shared<PhVolumeResource>();
    volume->loadSource(path);
    shown->setVolume(PhRef<PhVolumeResource>(volume));
    return volume;
  }
  void step(double seconds = 0.0) {
    now += seconds;
    scene.advanceContent(now);
  }
  bool settle(const std::function<bool()> &isDone) {
    const auto end =
        std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < end) {
      step();
      if (isDone())
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
  }
  // Of what is drawn; 0 for nothing, below 0 for no mesh at all.
  float height() const {
    const auto *drawn = node->getComponent<PhMeshComponent3d>()->drawnMesh();
    if (!drawn)
      return -1.0f;
    float most = 0.0f;
    for (const auto &vertex : drawn->mesh()->vertices())
      most = std::max({most, vertex.position.y(), -vertex.position.z()});
    return most;
  }
  bool settle(float high) {
    return settle([&] { return std::abs(height() - high) < 1e-5f; });
  }
  bool says(const std::string &word) const {
    return shown->status().message.find(word) != std::string::npos;
  }
};
bool PhVolumeMesh::_engineReady = false;
std::shared_ptr<TriangleCodec> PhVolumeMesh::_codec;

TEST_F(PhVolumeMesh, IsTheMeshOfItsNode) {
  EXPECT_TRUE(says("Name a volume"));
  show(write("one.trivol", "surface 2 Cd 1"));
  ASSERT_TRUE(settle(2.0f)) << shown->status().message;
  EXPECT_EQ(shown->status().severity, PhSeverity::Ok);
  EXPECT_TRUE(says("1 triangles")) << shown->status().message;
  EXPECT_TRUE(shown->isOfShape());
  const auto mesh =
      node->getComponent<PhMeshComponent3d>()->drawnMesh()->mesh();
  EXPECT_EQ(mesh->indexCount(), 3u);
  // Auto finds the colour.
  EXPECT_NEAR(mesh->vertices()[0].color.g, 0.5f, 1e-5f);
  EXPECT_FALSE(shown->hasLiveContent());
  const int before = _codec->made;
  step(0.1);
  EXPECT_EQ(_codec->made, before) << "nothing is made twice";
  shown->setVolume({});
  step();
  EXPECT_LE(height(), 0.0f);
}

TEST_F(PhVolumeMesh, TakesTheShapeBeforeTheSmoke) {
  show(write("one.trivol", "density 1 surface 2"));
  ASSERT_TRUE(settle(2.0f));
  EXPECT_EQ(shown->shapeOptions(), "\tAuto\ndensity\nsurface");
  shown->setOffset(0.25f);
  ASSERT_TRUE(settle([&] { return _codec->asked().level == 0.25f; }));
  ASSERT_TRUE(settle(2.0f));
  shown->setShape("density");
  ASSERT_TRUE(settle(1.0f));
  EXPECT_TRUE(shown->isOfSmoke());
  EXPECT_EQ(_codec->asked().level, shown->threshold());
  shown->setMaxCells(64);
  shown->setSimplify(0.5f);
  ASSERT_TRUE(settle([&] {
    return _codec->asked().maxCells == 64u && _codec->asked().simplify == 0.5f;
  }));
  shown->setShape("none");
  step();
  EXPECT_TRUE(says("no none")) << shown->status().message;
  EXPECT_LE(height(), 0.0f);
}

TEST_F(PhVolumeMesh, StandsUpFromAFileWithZUp) {
  const auto volume = show(write("one.trivol", "surface 2"));
  volume->setUpAxis(PhVolumeUpAxis::Z);
  ASSERT_TRUE(settle(2.0f));
  const auto vertices =
      node->getComponent<PhMeshComponent3d>()->drawnMesh()->mesh()->vertices();
  EXPECT_NEAR(vertices[2].position.z(), -2.0f, 1e-5f);
  EXPECT_NEAR(vertices[2].normal.y(), 1.0f, 1e-5f);
}

TEST_F(PhVolumeMesh, PlaysOneFileAfterAnother) {
  for (int i = 0; i < 5; ++i) // the third is empty
    write(std::format("s.{:04}.trivol", i + 1),
          std::format("surface {}", i == 2 ? 0 : i + 1));
  const auto volume = show((folder / "s.0001.trivol").string());
  volume->setFrameRate(10.0);
  ASSERT_TRUE(settle(1.0f));
  EXPECT_DOUBLE_EQ(shown->duration(), 0.5);
  for (const int frame : {1, 4, 0, 3}) {
    shown->seek(frame * 0.1);
    EXPECT_TRUE(settle(float(frame + 1))) << frame;
  }
  shown->seek(0.2);
  EXPECT_TRUE(settle([&] { return says("nothing in it"); }));
  EXPECT_LE(height(), 0.0f);
  // By itself, in a scene that is stopped too.
  shown->seek(0.0);
  shown->play();
  EXPECT_TRUE(shown->hasLiveContent());
  step(0.1);
  EXPECT_TRUE(settle(2.0f));
  step(0.5); // round
  EXPECT_TRUE(settle(2.0f));
  shown->stop();
  EXPECT_TRUE(settle(1.0f));
}

TEST_F(PhVolumeMesh, SaysWhatIsWrongWithAFile) {
  show(write("one.trivol", "surface -1"));
  ASSERT_TRUE(settle([&] { return says("it is broken"); }))
      << shown->status().message;
  EXPECT_TRUE(says("one.trivol"));
  EXPECT_EQ(shown->status().severity, PhSeverity::Error);
  show(write("none.trivol", ""));
  step();
  EXPECT_TRUE(says("nothing in the file")) << shown->status().message;
  show(write("color.trivol", "Cd 1"));
  step();
  EXPECT_TRUE(says("no shape")) << shown->status().message;
}

TEST_F(PhVolumeMesh, WhoeverCannotWaitHasTheFirstAtOnce) {
  _codec->milliseconds = 100;
  show(write("one.trivol", "surface 2"));
  const auto mesh = PhMeshModifierComponent3d::finishedMesh(*node);
  ASSERT_TRUE(mesh);
  EXPECT_EQ(mesh->vertexCount(), 3u);
}

TEST_F(PhVolumeMesh, ThingsLandOnIt) {
  _codec->milliseconds = 100;
  auto collider = std::make_shared<PhColliderComponent3d>();
  node->addComponent(collider);
  collider->setDrawnMesh(PhDrawnCollision::Surface);
  show(write("one.trivol", "surface 2"));
  const auto met = collider->met();
  ASSERT_TRUE(met.get());
  ASSERT_TRUE(met->collisionMesh());
  EXPECT_FLOAT_EQ(met->collisionMesh()->localBounds().max.y(), 2.0f);
}

TEST_F(PhVolumeMesh, AShapeThatIsDroppedIsAMesh) {
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  auto &drops = PhEngine::instance().getSubsystem<PhDropServer>();
  const auto into = folder / "into";
  fs::create_directories(into);
  const auto dropped = [&](const std::string &name, const std::string &text) {
    const auto result = assets.importAsset(write(name, text), into.string());
    EXPECT_TRUE(result.succeeded);
    PhDropPayload payload;
    payload.path = result.assets.at(0).assetPath;
    payload.typeName = result.assets.at(0).asset.typeName;
    return drops.resolve(PhDropTarget::Scene3d, payload).node3d;
  };
  const auto shape = dropped("liquid.trivol", "surface 1 Cd 1");
  ASSERT_TRUE(shape);
  EXPECT_TRUE(shape->getComponent<PhVolumeMeshComponent3d>());
  EXPECT_TRUE(shape->getComponent<PhMeshRendererComponent3d>());
  EXPECT_FALSE(shape->getComponent<PhVolumeRendererComponent3d>());
  const auto smoke = dropped("smoke.trivol", "density 1 surface 1");
  ASSERT_TRUE(smoke);
  EXPECT_TRUE(smoke->getComponent<PhVolumeRendererComponent3d>());
  EXPECT_FALSE(smoke->getComponent<PhVolumeMeshComponent3d>());
}

// ⚠️ The last one: the clock stays driven.
TEST_F(PhVolumeMesh, AMovieWaitsForEachFrame) {
  for (int i = 0; i < 12; ++i)
    write(std::format("s.{:04}.trivol", i + 1),
          std::format("surface {}", i + 1));
  const auto volume = show((folder / "s.0001.trivol").string());
  volume->setFrameRate(10.0);
  _codec->milliseconds = 15;
  PhShowClock::drive(0);
  for (int i = 0; i < 12; ++i) {
    shown->seek(i * 0.1);
    step();
    EXPECT_NEAR(height(), float(i + 1), 1e-5f);
  }
}

} // namespace
