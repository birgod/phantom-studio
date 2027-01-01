#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuSettings.hpp>
#include <os/PhFile.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhGridRendererComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <settings/PhSettingsServer.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// A mesh of a model far away is drawn with fewer triangles
// (PhMesh3dResource::viewSeen), which nobody is to see.
namespace {

class PhMeshDetail : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    // None are kept of a mesh that a test before this one had too.
    PhFile::removeAll("cache://mesh-levels");
  }
};

bool PhMeshDetail::_engineReady = false;

// 64 thousand triangles, 1 m across.
std::shared_ptr<PhMesh3dResource> ball(bool isOfAFile) {
  auto mesh = std::make_shared<PhMesh3dResource>();
  auto geometry = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 256, 128);
  if (isOfAFile)
    mesh->setMeshFromOwner(std::move(geometry));
  else
    mesh->setMesh(std::move(geometry));
  return mesh;
}

// By a camera with half a right angle to each side, `away` metres off.
uint32_t indicesSeen(const PhMesh3dResource &mesh, float away,
                     float pixels = 1.0f) {
  PhMatrix4f transform = PhMatrix4f::Zero();
  transform(0, 0) = transform(1, 1) = 1.0f;
  transform(2, 2) = transform(3, 2) = 1.0f;
  transform(3, 3) = away;
  return mesh.viewSeen(transform, 1000.0f, 1000.0f, pixels).mesh().indexCount();
}

void waitForLevels() {
  ASSERT_TRUE(
      PhEngine::instance().getSubsystem<PhResourceServer>().waitForLoads(
          std::chrono::seconds(60)));
}

} // namespace

TEST_F(PhMeshDetail, TheFurtherAwayTheCoarser) {
  const auto mesh = ball(true);
  const uint32_t all = mesh->indexCount();
  // Until they are made.
  EXPECT_EQ(indicesSeen(*mesh, 100.0f), all);
  waitForLevels();

  EXPECT_EQ(indicesSeen(*mesh, 0.6f), all);
  EXPECT_EQ(indicesSeen(*mesh, 0.2f), all) << "seen from inside";
  const uint32_t near = indicesSeen(*mesh, 10.0f);
  const uint32_t far = indicesSeen(*mesh, 100.0f);
  EXPECT_LT(near, all / 2);
  EXPECT_LT(far, near / 2);
  EXPECT_EQ(indicesSeen(*mesh, 100.0f, 0.0f), all);
  // What reads the mesh has all of it.
  EXPECT_EQ(mesh->view().mesh().indexCount(), all);
}

// Its wires are its own while they can be told apart, and of a coarser one
// where they could not.
TEST_F(PhMeshDetail, OfItsEdgesAsManyAsCanBeToldApart) {
  const auto mesh = ball(true);
  const uint32_t all = mesh->indexCount();
  const auto seen = [&](float away) {
    PhMatrix4f transform = PhMatrix4f::Zero();
    transform(0, 0) = transform(1, 1) = 1.0f;
    transform(2, 2) = transform(3, 2) = 1.0f;
    transform(3, 3) = away;
    return mesh->viewSeen(transform, 1000.0f, 1000.0f, 4.0f, true)
        .mesh()
        .indexCount();
  };
  seen(100.0f);
  waitForLevels();
  // Edges of a hundredth of a metre, here 9 pixels long and there 1, which the
  // surface would allow to be fewer in both.
  ASSERT_LT(indicesSeen(*mesh, 1.0f, 4.0f), all);
  EXPECT_EQ(seen(1.0f), all);
  const uint32_t far = seen(5.5f);
  EXPECT_LT(far, all / 4);
  // No fewer than that takes.
  EXPECT_GT(far, indicesSeen(*mesh, 5.5f, 4.0f));
  EXPECT_LT(seen(50.0f), far);
}

// As when a project is opened another time: not even its first picture has all
// of the triangles.
TEST_F(PhMeshDetail, WhatWasMadeOnceIsThereAtOnce) {
  uint32_t far = 0;
  {
    const auto mesh = ball(true);
    indicesSeen(*mesh, 100.0f);
    waitForLevels();
    far = indicesSeen(*mesh, 100.0f);
  }
  const auto again = ball(true);
  EXPECT_LT(far, again->indexCount());
  EXPECT_EQ(indicesSeen(*again, 100.0f), far);
}

// Another mesh the next moment, for all anyone knows.
TEST_F(PhMeshDetail, WhatIsNotOfAFileIsDrawnWhole) {
  const auto mesh = ball(false);
  EXPECT_EQ(indicesSeen(*mesh, 100.0f), mesh->indexCount());
  waitForLevels();
  EXPECT_EQ(indicesSeen(*mesh, 100.0f), mesh->indexCount());
}

TEST_F(PhMeshDetail, ThePictureIsTheSame) {
  PhScene3d scene;
  scene.setAmbientLight(PhColor(0.1f, 0.1f, 0.1f, 1.0f));
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const auto add = [&](std::shared_ptr<PhMesh3dResource> mesh,
                       const PhVector3f &at, float scale) {
    auto *node =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Thing"));
    node->transform().setPosition(at);
    node->transform().setScale({scale, scale, scale});
    auto component = std::make_shared<PhMeshComponent3d>();
    component->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    node->addComponent(std::move(component));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    node->addComponent(std::move(renderer));
  };
  const auto mesh = ball(true);
  add(mesh, {-1.5f, 1.0f, 0.0f}, 2.0f);
  add(mesh, {1.5f, 1.0f, 3.0f}, 2.0f);
  add(std::make_shared<PhMesh3dResource>(
          PhPrimitiveMesh3d::makePlaneGeometry(20.0f, 20.0f)),
      PhVector3f::Zero(), 1.0f);

  auto *sun = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Sun"));
  sun->transform().setPosition({5.0f, 10.0f, -5.0f});
  sun->transform().lookAt(PhVector3f::Zero());
  auto light = std::make_shared<PhLightComponent3d>();
  light->setLightType(PhLightComponent3d::LightType::Directional);
  light->setCastShadows(true);
  sun->addComponent(std::move(light));
  auto *eye = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
  eye->transform().setPosition({0.0f, 6.0f, -12.0f});
  eye->transform().lookAt(PhVector3f::Zero());
  auto camera = std::make_shared<PhCameraComponent3d>();
  camera->setPerspective(45.0f, 0.1f, 100.0f);
  camera->setResolution({512, 512});
  eye->addComponent(camera);
  scene.setRuntimeCamera(camera.get());

  constexpr int kSize = 256;
  PhScene3dRenderer renderer;
  renderer.setSize(kSize, kSize);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  // How bright each pixel is; none where nothing can be drawn.
  const auto drawn = [&] {
    std::vector<float> pixels;
    if (renderer.render(scene) && renderer.image())
      for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x)
          pixels.push_back(renderer.image()->getPixel(x, y).r);
    return pixels;
  };
  if (drawn().empty())
    GTEST_SKIP() << "offscreen render unavailable";
  waitForLevels();
  ASSERT_LT(mesh->viewSeen(camera->viewProjectionMatrix() *
                               scene.rootNode()->getChild(0)->worldMatrix(),
                           kSize, kSize, 1.0f)
                .mesh()
                .indexCount(),
            mesh->indexCount() / 4);

  auto *settings = PhSettingsServer::section<PhGpuSettings>();
  ASSERT_NE(settings, nullptr);
  const auto coarse = drawn();
  settings->meshError = 0.0f;
  const auto whole = drawn();
  settings->meshError = 1.0f;
  ASSERT_EQ(coarse.size(), size_t(kSize) * kSize);
  ASSERT_EQ(whole.size(), coarse.size());
  double sum = 0.0;
  int differ = 0;
  for (size_t i = 0; i < whole.size(); ++i) {
    const float off = std::abs(coarse[i] - whole[i]);
    sum += off;
    differ += off > 0.1f;
  }
  EXPECT_GT(sum, 0.0) << "it is not another mesh at all";
  EXPECT_LT(sum / (kSize * kSize), 0.002);
  EXPECT_LT(differ, kSize * kSize / 200);
}

namespace {

// A scene, and its pictures.
struct Stage {
  static constexpr int kSize = 256;

  Stage() {
    scene.setAmbientLight(PhColor(0.2f, 0.2f, 0.2f, 1.0f));
    auto *sun = scene.rootNode()->createChild("Sun");
    sun->transform().setPosition({5.0f, 10.0f, -5.0f});
    sun->transform().lookAt(PhVector3f::Zero());
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(PhLightComponent3d::LightType::Directional);
    sun->addComponent(std::move(light));
    eye = scene.rootNode()->createChild("Eye");
    camera = std::make_shared<PhCameraComponent3d>();
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    camera->setResolution({kSize, kSize});
    eye->addComponent(camera);
    scene.setRuntimeCamera(camera.get());
    renderer.setSize(kSize, kSize);
    PhSettingsServer::section<PhGpuSettings>()->meshError = 0.0f;
  }
  ~Stage() {
    auto *settings = PhSettingsServer::section<PhGpuSettings>();
    settings->meshError = 1.0f;
    settings->occlusionCulling = true;
  }

  PhNode3d *add(std::shared_ptr<PhMesh3dResource> mesh, const PhVector3f &at,
                const PhVector3f &scale, const PhColor &color,
                bool isTransparent = false) {
    auto *node = scene.rootNode()->createChild("Thing");
    node->transform().setPosition(at);
    node->transform().setScale(scale);
    auto component = std::make_shared<PhMeshComponent3d>();
    component->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    node->addComponent(std::move(component));
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(color);
    material->setTransparent(isTransparent);
    auto look = std::make_shared<PhMeshRendererComponent3d>();
    look->setMaterialAt(0, material);
    node->addComponent(std::move(look));
    return node;
  }
  // None where nothing can be drawn.
  std::vector<uint8_t> picture() {
    if (!renderer.render(scene) || !renderer.image())
      return {};
    const PhImage &image = *renderer.image();
    return {image.data(),
            image.data() + size_t(kSize) * kSize * image.bytesPerPixel()};
  }

  PhScene3d scene;
  PhNode3d *eye = nullptr;
  std::shared_ptr<PhCameraComponent3d> camera;
  PhScene3dRenderer renderer;
};

// 32 thousand triangles, round a circle of a metre.
std::shared_ptr<PhMesh3dResource> ring(bool isOfAFile) {
  auto mesh = std::make_shared<PhMesh3dResource>();
  auto geometry = PhPrimitiveMesh3d::makeTorusGeometry(0.5f, 0.2f, 256, 64);
  if (isOfAFile)
    mesh->setMeshFromOwner(std::move(geometry));
  else
    mesh->setMesh(std::move(geometry));
  return mesh;
}

} // namespace

// Only the parts of a large mesh that are in the picture are drawn: it is the
// same as with all of them.
TEST_F(PhMeshDetail, APartOfAMeshLooksAsAllOfItDoes) {
  Stage stage;
  std::vector<PhMeshComponent3d *> shapes;
  for (int i = 0; i < 3; ++i)
    shapes.push_back(stage
                         .add(ring(true), {float(i) * 2.0f - 2.0f, 0.0f, 0.0f},
                              {i == 2 ? -2.0f : 2.0f, 2.0f, 2.0f},
                              PhColor(1.0f, 0.4f, 0.2f, i == 1 ? 0.5f : 1.0f),
                              i == 1)
                         ->getComponent<PhMeshComponent3d>());
  const PhVector3f eyes[] = {
      {0.0f, 0.0f, -1.6f}, {2.4f, 0.3f, -1.3f}, {-3.0f, 0.9f, -0.6f}};
  int cut = 0;
  for (const PhVector3f &from : eyes) {
    stage.eye->transform().setPosition(from);
    stage.eye->transform().lookAt({from.x() * 0.6f, 0.4f, 0.0f});
    const auto parts = stage.picture();
    if (parts.empty())
      GTEST_SKIP() << "offscreen render unavailable";
    const PhMatrix4f view = stage.camera->viewProjectionMatrix();
    for (const auto *shape : shapes)
      cut += !shape->mesh()
                  ->view()
                  .seen(view * shape->node()->worldMatrix())
                  .isWhole();
    for (auto *shape : shapes)
      shape->setMesh(PhRef<PhMesh3dResource>(ring(false)));
    EXPECT_TRUE(parts == stage.picture());
    for (auto *shape : shapes)
      shape->setMesh(PhRef<PhMesh3dResource>(ring(true)));
  }
  EXPECT_GE(cut, 3);
}

// What is far away in a large mesh is coarser than what is near in it.
TEST_F(PhMeshDetail, EachPlaceOfALargeMeshIsAsCoarseAsItMayBe) {
  // 262 thousand triangles, round a circle of 20 m that one stands on.
  constexpr float kFar = 20.0f;
  const auto wide = [&](size_t slots) {
    auto geometry = PhPrimitiveMesh3d::makeTorusGeometry(kFar, 2.0f, 1024, 128);
    // Rippled, or it would be coarse at once.
    std::vector<PhMesh3d::Vertex> vertices(geometry->vertices().begin(),
                                           geometry->vertices().end());
    for (PhMesh3d::Vertex &vertex : vertices) {
      const PhVector3f &at = vertex.position;
      vertex.position = at + vertex.normal * (0.1f * std::sin(5.0f * at.x()) *
                                              std::sin(5.0f * at.y() + 1.0f) *
                                              std::sin(5.0f * at.z()));
    }
    geometry->setVertexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                    vertices.size() * sizeof(PhMesh3d::Vertex)),
        static_cast<uint32_t>(vertices.size()));
    const uint32_t count = geometry->indexCount();
    geometry->clearSubMeshes();

    const uint32_t each = count / 3 / static_cast<uint32_t>(slots) * 3;
    for (uint32_t slot = 0; slots > 1 && slot < slots; ++slot)
      geometry->addSubMesh({slot * each, each, 0, slot});
    auto mesh = std::make_shared<PhMesh3dResource>();
    mesh->setMeshFromOwner(std::move(geometry));
    return mesh;
  };
  Stage stage;
  PhNode3d *const things[] = {
      stage.add(wide(1), {0.0f, -1.0f, 0.0f}, {1.0f, 1.0f, 1.0f},
                PhColor(1.0f, 0.4f, 0.2f, 1.0f)),
      stage.add(wide(2), {0.0f, 5.0f, 0.0f}, {1.0f, 1.0f, 1.0f},
                PhColor(0.3f, 0.6f, 1.0f, 1.0f)),
      stage.add(wide(1), {0.0f, 10.0f, 0.0f}, {1.0f, 1.0f, 1.0f},
                PhColor(0.4f, 1.0f, 0.3f, 0.5f), true)};
  auto *const two = things[1]->getComponent<PhMeshRendererComponent3d>();
  two->setMaterialAt(1, two->getMaterialAt(0));
  stage.eye->transform().setPosition({0.0f, 2.0f, -kFar - 1.0f});
  stage.eye->transform().lookAt({3.0f, 3.0f, 0.0f});
  auto *settings = PhSettingsServer::section<PhGpuSettings>();
  settings->meshError = 1.0f;
  // They are asked for though one stands within.
  if (stage.picture().empty())
    GTEST_SKIP() << "offscreen render unavailable";
  waitForLevels();

  for (const PhNode3d *thing : things) {
    const auto &mesh = *thing->getComponent<PhMeshComponent3d>()->mesh();
    const PhMatrix4f transform =
        stage.camera->viewProjectionMatrix() * thing->worldMatrix();
    const auto count = [&](float pixels, size_t &pieces) {
      auto seen = mesh.piecesSeen(transform, stage.kSize, stage.kSize, pixels);
      uint32_t indices = 0;
      pieces = 0;
      seen.each([&](const PhMesh3dResource::Piece &piece) {
        const auto &subMeshes = piece.view.mesh().subMeshes();
        const auto add = [&](uint32_t, uint32_t drawn) { indices += drawn; };
        ++pieces;
        if (subMeshes.empty())
          piece.cut.each(0, 0, piece.view.mesh().indexCount(), add);
        for (size_t i = 0; i < subMeshes.size(); ++i)
          piece.cut.each(i, subMeshes[i].firstIndex, subMeshes[i].indexCount,
                         add);
      });
      std::vector<const void *> order, back;
      seen.each([&](const PhMesh3dResource::Piece &piece) {
        order.push_back(piece.view.shape());
      });
      seen.eachFinestFirst([&](const PhMesh3dResource::Piece &piece) {
        back.push_back(piece.view.shape());
      });
      std::ranges::reverse(back);
      EXPECT_EQ(order, back);
      return indices;
    };
    size_t pieces = 0;
    const uint32_t all = count(0.0f, pieces);
    EXPECT_EQ(pieces, 1u);
    EXPECT_LT(count(1.0f, pieces), all / 3);
    EXPECT_GE(pieces, 2u);
  }

  const auto coarse = stage.picture();
  settings->meshError = 0.0f;
  const auto whole = stage.picture();
  ASSERT_EQ(coarse.size(), whole.size());
  double sum = 0.0;
  size_t differ = 0;
  for (size_t i = 0; i < whole.size(); ++i) {
    const int off = std::abs(int(coarse[i]) - int(whole[i]));
    sum += off;
    differ += off > 40;
  }
  EXPECT_GT(sum, 0.0) << "it is not another mesh at all";
  EXPECT_LT(sum / static_cast<double>(whole.size()), 1.0);
  EXPECT_LT(differ, whole.size() / 400);
}

// What is behind walls is left out, and nobody sees that.
TEST_F(PhMeshDetail, WhatIsBehindWallsIsNotMissed) {
  Stage stage;
  const auto cube = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f));
  // Two rooms with a door between.
  const PhColor plaster(0.8f, 0.8f, 0.7f, 1.0f);
  stage.add(cube, {0.0f, -1.5f, 0.0f}, {20.0f, 0.1f, 20.0f}, plaster);
  PhNode3d *const left =
      stage.add(cube, {-3.0f, 0.0f, 3.0f}, {5.0f, 3.0f, 0.1f}, plaster);
  stage.add(cube, {3.0f, 0.0f, 3.0f}, {5.0f, 3.0f, 0.1f}, plaster);
  const auto small = ball(true);
  std::vector<PhNode3d *> balls;
  for (int i = 0; i < 48; ++i)
    balls.push_back(stage.add(
        small, {float(i % 8) * 0.8f - 2.8f, -0.8f, 1.0f + float(i / 8)},
        {0.5f, 0.5f, 0.5f},
        PhColor(0.1f * float(i % 8), 0.2f * float(i % 5), 0.6f,
                i % 3 ? 1.0f : 0.5f),
        i % 3 == 0));

  auto *settings = PhSettingsServer::section<PhGpuSettings>();
  const PhVector3f eyes[] = {
      {0.0f, 0.0f, -2.0f}, {-1.5f, 0.2f, 0.5f}, {1.0f, 1.2f, -4.0f}};
  for (const PhVector3f &from : eyes) {
    stage.eye->transform().setPosition(from);
    stage.eye->transform().lookAt({0.0f, -0.5f, 5.0f});
    settings->occlusionCulling = true;
    const auto culled = stage.picture();
    if (culled.empty())
      GTEST_SKIP() << "offscreen render unavailable";
    settings->occlusionCulling = false;
    EXPECT_TRUE(culled == stage.picture());
  }

  // It is the walls of this very picture that count.
  settings->occlusionCulling = true;
  stage.eye->transform().setPosition({-2.5f, 0.0f, -1.0f});
  stage.eye->transform().lookAt({-2.5f, 0.0f, 5.0f});
  const auto before = stage.picture();
  left->setActive(false);
  const auto open = stage.picture();
  settings->occlusionCulling = false;
  EXPECT_TRUE(open == stage.picture());
  EXPECT_FALSE(open == before);
}

// While a thing is moved in a scene that cannot keep up, an editor view is
// coarser; and once it rests the same as ever. What goes out never is.
TEST_F(PhMeshDetail, AViewThatIsLateIsCoarserWhileSomethingMoves) {
  using namespace std::chrono_literals;
  auto scene = std::make_shared<PhScene3d>();
  scene->setAutoStart(false);
  scene->setAmbientLight(PhColor(0.2f, 0.2f, 0.2f, 1.0f));
  auto *thing = scene->rootNode()->createChild("Thing");
  auto shape = std::make_shared<PhMeshComponent3d>();
  const auto mesh = ball(true);
  shape->setMesh(PhRef<PhMesh3dResource>(mesh));
  thing->addComponent(shape);
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  auto look = std::make_shared<PhMeshRendererComponent3d>();
  look->setMaterialAt(0, material);
  thing->addComponent(look);
  auto *eye = scene->rootNode()->createChild("Eye");
  eye->transform().setPosition({0.0f, 0.5f, -1.5f});
  eye->transform().lookAt(PhVector3f::Zero());
  auto camera = std::make_shared<PhCameraComponent3d>();
  camera->setPerspective(45.0f, 0.1f, 100.0f);
  camera->setResolution({256, 256});
  eye->addComponent(camera);

  PhSceneRuntime runtime(scene);
  const auto ask = [&](PhViewQuality quality) {
    for (uint64_t id : {1, 2}) {
      PhSceneRenderRequest request;
      request.viewportId = id;
      request.width = request.height = 256;
      request.cameraId = camera->id();
      request.editorView = id == 1;
      request.quality = quality;
      request.clearColor = PhColor(0.0f, 0.0f, 0.2f, 1.0f);
      runtime.setRenderRequest(request);
    }
  };
  ask(PhViewQuality::Auto);
  // Until no more comes.
  const auto settled = [&](uint64_t id) {
    for (int i = 0; i < 70; ++i) {
      runtime.update();
      std::this_thread::sleep_for(10ms);
    }
    const auto frame = runtime.latestFrame(id);
    return frame ? frame->rgba : std::vector<uint8_t>{};
  };
  if (settled(1).empty())
    GTEST_SKIP() << "offscreen render unavailable";
  waitForLevels();
  // Its levels are there now, and it is to be drawn with them.
  const auto moveTo = [&](float x, std::chrono::milliseconds takes) {
    runtime.postTask([=](PhScene &) {
      thing->transform().setPosition({x, 0.0f, 0.0f});
      std::this_thread::sleep_for(takes);
    });
    runtime.update();
  };
  moveTo(0.1f, 0ms);
  moveTo(0.0f, 0ms);
  const auto still = settled(1);
  const auto out = settled(2);

  // The last ones all show it in the same place.
  const auto moveAbout = [&](std::chrono::milliseconds takes) {
    for (int i = 0; i < 24; ++i)
      moveTo(i % 2 ? 0.0f : 0.1f, takes);
    moveTo(0.0f, takes);
    for (int i = 0; i < 4; ++i)
      runtime.update();
  };
  moveAbout(40ms);
  const auto moved = runtime.latestFrame(1);
  ASSERT_NE(moved, nullptr);
  EXPECT_TRUE(moved->rgba != still) << "as fine as ever";
  EXPECT_TRUE(runtime.latestFrame(2)->rgba == out) << "what goes out is not";
  EXPECT_TRUE(settled(1) == still) << "it is not drawn in full at rest";

  ask(PhViewQuality::High);
  moveAbout(40ms);
  EXPECT_TRUE(runtime.latestFrame(1)->rgba == still);

  // At rest as well, and without anything else to have it drawn again.
  ask(PhViewQuality::Fast);
  EXPECT_TRUE(settled(1) != still);
  EXPECT_TRUE(settled(2) == out);
  ask(PhViewQuality::Auto);
  EXPECT_TRUE(settled(1) == still);
}

// With fewer pixels the picture is the same but for how sharp it is; and the
// grid over it is as sharp as ever, and hidden by what is in front of it.
TEST_F(PhMeshDetail, FewerPixelsAreStretchedUnderWhatIsOnTop) {
  Stage stage;
  stage.add(ball(false), {1.2f, 0.8f, 0.0f}, {2.0f, 2.0f, 2.0f},
            PhColor(1.0f, 0.4f, 0.2f, 1.0f));
  auto *floor = stage.scene.rootNode()->createChild("Grid");
  floor->addComponent(std::make_shared<PhGridRendererComponent3d>());
  stage.eye->transform().setPosition({0.0f, 2.5f, -4.0f});
  stage.eye->transform().lookAt(PhVector3f::Zero());

  constexpr int kSize = Stage::kSize;
  const auto drawn = [&](float resolution) {
    stage.renderer.setDetail(1.0f, resolution);
    std::vector<uint8_t> pixels;
    if (stage.renderer.renderEditor(stage.scene, *stage.camera, {}) &&
        stage.renderer.image())
      pixels.assign(stage.renderer.image()->data(),
                    stage.renderer.image()->data() + size_t(kSize) * kSize * 4);
    return pixels;
  };
  const auto whole = drawn(1.0f);
  if (whole.empty())
    GTEST_SKIP() << "offscreen render unavailable";
  const auto half = drawn(0.5f);
  floor->setActive(false);
  const auto bare = drawn(1.0f);
  ASSERT_EQ(half.size(), whole.size());

  int lines = 0, blurred = 0, differ = 0, changed = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      const size_t at = (size_t(y) * kSize + x) * 4;
      const auto off = [&](const auto &a, const auto &b) {
        int most = 0;
        for (size_t i = 0; i < 3; ++i)
          most = std::max(most, std::abs(int(a[at + i]) - int(b[at + i])));
        return most;
      };
      changed += off(whole, half) > 0;
      differ += off(whole, half) > 40;
      if (x < kSize / 4) { // beside the ball
        lines += off(whole, bare) > 8;
        blurred += off(whole, half) > 2;
      }
    }
  EXPECT_GT(lines, 100) << "there is no grid";
  EXPECT_EQ(blurred, 0);
  EXPECT_GT(changed, 100) << "it has as many pixels as ever";
  EXPECT_LT(differ, kSize * kSize / 50);
}
