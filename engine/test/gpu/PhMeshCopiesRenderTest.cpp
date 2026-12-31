#include <PhEngine.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhAudioSource.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPointCloud.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPanelPainter.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhPointCloudResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhCopyEffectorComponent3d.hpp>
#include <scene/3d/components/PhFogComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhMeshModifierComponents3d.hpp>
#include <scene/3d/components/PhMeshRebuildComponents3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhMorphTargetsComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhPointCloudRendererComponent3d.hpp>
#include <scene/3d/components/PhSplineComponent3d.hpp>
#include <scene/3d/components/PhTextComponent3d.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// Copies of a mesh: all of them together have to come out as a node for each
// in its place would, shadows and all.
namespace {

using Layout = PhMeshCopyLayout;
using S = PhMeshCopySettings;

constexpr int kSize = 160;
// Along the edges, whose places are worked out in another order.
constexpr int kEdges = 40;

class PhMeshCopiesRender : public ::testing::Test {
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
  }
};

bool PhMeshCopiesRender::_engineReady = false;

std::shared_ptr<PhMesh3dResource> box(float x, float y, float z) {
  return std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(x, y, z));
}

std::shared_ptr<PhPbrMaterial3dResource> pbr(const PhColor &color) {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(color);
  return material;
}

std::shared_ptr<PhUnlitMaterial3dResource> unlit(const PhColor &color) {
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(color);
  return material;
}

// A floor under a sun, seen from the front and a little above.
struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhMeshCopiesComponent3d> copies;
  PhNode3d *node = nullptr;

  explicit Stage(bool tall = true) {
    scene.setAmbientLight(PhColor(0.1f, 0.1f, 0.1f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto *eye = add("Camera");
    eye->transform().setPosition({0.0f, 2.0f, -6.0f});
    eye->transform().lookAt(PhVector3f(0.0f, 0.5f, 0.0f));
    camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    camera->setResolution({kSize, kSize});
    camera->setPerspective(50.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
    auto *sun = add("Sun");
    sun->transform().setPosition({2.0f, 6.0f, -2.0f});
    sun->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(PhLightComponent3d::LightType::Directional);
    light->setIntensity(2.0f);
    light->setCastShadows(true);
    sun->addComponent(light);
    show(box(8.0f, 0.1f, 8.0f), pbr({0.8f, 0.8f, 0.8f, 1.0f}))
        ->transform()
        .setPosition({0.0f, -0.05f, 0.0f});
    // As fine a shadow map with mesh nodes as with copies.
    if (tall)
      show(box(0.01f, 0.01f, 0.01f), pbr({0.0f, 0.0f, 0.0f, 1.0f}))
          ->transform()
          .setPosition({3.9f, 3.9f, 3.9f});
    node = add("Copies");
    copies = std::make_shared<PhMeshCopiesComponent3d>();
    node->addComponent(copies);
    scene.load();
  }

  PhNode3d *add(const std::string &name, PhNode3d *parent = nullptr) {
    return (parent ? parent : scene.rootNode())
        ->addChild(std::make_unique<PhNode3d>(name));
  }

  PhNode3d *show(std::shared_ptr<PhMesh3dResource> mesh,
                 std::vector<std::shared_ptr<PhMaterial3dResource>> materials,
                 PhNode3d *parent = nullptr) {
    auto *shown = add("Mesh", parent);
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    shown->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials(std::move(materials));
    shown->addComponent(renderer);
    return shown;
  }
  PhNode3d *show(std::shared_ptr<PhMesh3dResource> mesh,
                 std::shared_ptr<PhMaterial3dResource> material,
                 PhNode3d *parent = nullptr) {
    return show(
        std::move(mesh),
        std::vector<std::shared_ptr<PhMaterial3dResource>>{std::move(material)},
        parent);
  }

  template <typename T> void set(T S::*member, T value) {
    copies->change(member, value, "layout");
  }
  void copy(std::shared_ptr<PhMesh3dResource> mesh,
            std::vector<std::shared_ptr<PhSurfaceMaterial3dResource>> made) {
    copies->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    copies->setMaterials(std::move(made));
  }
  PhNode3d *cloud(const std::vector<PhPointCloud::Point> &points) {
    auto *shown = add("Cloud");
    auto resource = std::make_shared<PhPointCloudResource>();
    PhPointCloud made;
    made.setPoints(points);
    resource->setPointCloud(std::move(made));
    auto renderer = std::make_shared<PhPointCloudRendererComponent3d>();
    renderer->setPointCloud(PhRef<PhPointCloudResource>(resource));
    shown->addComponent(renderer);
    return shown;
  }
  std::vector<PhMeshCopy> placed(double time = 0.0) {
    scene.advanceContent(time);
    return copies->readCopies();
  }
  // Again until what they fill is worked out.
  std::vector<PhMeshCopy> filled(size_t count) {
    auto copies = placed();
    for (int i = 0; i < 400 && copies.size() != count; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      copies = placed();
    }
    return copies;
  }
  // One that works everywhere, all of it at once.
  std::shared_ptr<PhCopyEffectorComponent3d>
  affect(PhCopyEffectorKind kind,
         PhFalloffArea area = PhFalloffArea::Everywhere) {
    auto effector = std::make_shared<PhCopyEffectorComponent3d>();
    effector->change(&PhCopyEffector::kind, kind, "kind");
    effector->change(&PhCopyEffector::area, area, "area");
    effector->change(&PhCopyEffector::falloff, 0.0f, "falloff");
    add("Effector")->addComponent(effector);
    return effector;
  }

  PhImage render() {
    scene.advanceContent(1.0 / 60.0);
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.setClearColor(scene.clearColor());
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(scene) || !renderer.image())
      return {};
    const PhImage &drawn = *renderer.image();
    PhImage image(drawn.width(), drawn.height(), PhPixelFormat::RGBA8);
    std::memcpy(image.data(), drawn.data(),
                static_cast<size_t>(drawn.width()) * drawn.height() * 4);
    return image;
  }
};

// How many pixels differ by more than rounding does.
int differing(const PhImage &a, const PhImage &b, int most = 2) {
  if (!a.isValid() || !b.isValid() || a.width() != b.width() ||
      a.height() != b.height())
    return -1;
  int count = 0;
  for (size_t i = 0; i < size_t(a.width()) * a.height(); ++i) {
    int worst = 0;
    for (int channel = 0; channel < 3; ++channel)
      worst = std::max(worst, std::abs(int(a.data()[i * 4 + channel]) -
                                       int(b.data()[i * 4 + channel])));
    count += worst > most;
  }
  return count;
}

void expectSame(const PhImage &expected, const PhImage &image,
                const std::string &what = {}) {
  const int count = differing(expected, image);
  EXPECT_GE(count, 0) << what;
  EXPECT_LE(count, kEdges) << what;
}

PhVector3f placeOf(const PhMeshCopy &copy) {
  return {copy.rows[3], copy.rows[7], copy.rows[11]};
}
PhVector3f axisOf(const PhMeshCopy &copy, int axis) {
  return {copy.rows[axis], copy.rows[4 + axis], copy.rows[8 + axis]};
}

PhVector3f through(const PhMatrix4f &matrix, const PhVector3f &p) {
  const auto at = matrix * PhVector4f(p.x(), p.y(), p.z(), 1.0f);
  return {at(0), at(1), at(2)};
}

// Half of it cut away.
std::shared_ptr<PhPbrMaterial3dResource> leaf() {
  PhImage half(2, 2, PhPixelFormat::RGBA8);
  const uint8_t texels[16] = {255, 255, 255, 255, 255, 255, 255, 0,
                              255, 255, 255, 255, 255, 255, 255, 0};
  std::memcpy(half.data(), texels, sizeof(texels));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(std::make_shared<PhImage>(std::move(half)));
  texture->prepareGpuResources();
  auto material = pbr({0.3f, 0.8f, 0.3f, 1.0f});
  material->setBaseColorMap(PhRef<PhTextureResource>(texture));
  material->setAlphaCutoff(0.5f);
  return material;
}

// The same by the second texture coordinates of a mesh.
std::shared_ptr<PhPbrMaterial3dResource> leafBySecond() {
  auto material = leaf();
  material->setUvSet(1);
  return material;
}

// A box whose first texture coordinates are of no use, and whose second are
// what they were.
std::shared_ptr<PhMesh3dResource> boxOfTwo(float x, float y, float z) {
  auto mesh = PhPrimitiveMesh3d::makeBoxGeometry(x, y, z);
  std::vector<PhMesh3d::Vertex> corners(mesh->vertices().begin(),
                                        mesh->vertices().end());
  std::vector<PhVector2f> second;
  for (PhMesh3d::Vertex &corner : corners) {
    second.push_back(corner.texCoord);
    corner.texCoord = {0.25f, 0.25f};
  }
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(corners.data()),
                  corners.size() * sizeof(corners[0])),
      static_cast<uint32_t>(corners.size()));
  mesh->setSecondTexCoords(std::move(second));
  return std::make_shared<PhMesh3dResource>(std::move(mesh));
}

} // namespace

TEST_F(PhMeshCopiesRender, AGridIsWhatANodeForEachIs) {
  struct Look {
    const char *name;
    std::shared_ptr<PhSurfaceMaterial3dResource> material;
  };
  std::map<float, PhImage> leaves;
  const Look looks[] = {{"pbr", pbr({0.9f, 0.3f, 0.2f, 1.0f})},
                        {"unlit", unlit({0.9f, 0.5f, 0.2f, 1.0f})},
                        {"leaf", leaf()},
                        {"leaf by second", leafBySecond()}};
  for (const Look &look : looks)
    for (const float mirror : {1.0f, -1.0f}) {
      const std::string what = look.name + std::to_string(mirror);
      Stage nodes, copied, empty;
      auto *parent = nodes.add("Parent");
      for (auto *each : {parent, copied.node}) {
        each->transform().setPosition({0.2f, 1.0f, 0.3f});
        each->transform().setRotation(
            PhQuaternionf::fromEulerYXZ(PhVector3f(0.2f, 0.5f, 0.1f)));
        each->transform().setScale({mirror, 1.2f, 0.8f});
      }
      const bool bySecond = &look == std::end(looks) - 1;
      const auto mesh =
          bySecond ? boxOfTwo(0.4f, 0.6f, 0.3f) : box(0.4f, 0.6f, 0.3f);
      for (int y = 0; y < 2; ++y)
        for (int z = 0; z < 2; ++z)
          for (int x = 0; x < 3; ++x)
            nodes.show(mesh, look.material, parent)
                ->transform()
                .setPosition({float(x) - 1.0f, float(y) - 0.5f,
                              float(z) * 1.5f - 0.75f});
      copied.copy(mesh, {look.material});
      copied.set(&S::gridCount, PhVector3i(3, 2, 2));
      copied.set(&S::spacing, PhVector3f(1.0f, 1.0f, 1.5f));
      PhImage expected = nodes.render();
      expectSame(expected, copied.render(), what);
      // As the leaf is, holes, shadows and all.
      if (bySecond)
        expectSame(leaves.at(mirror), expected, what);
      EXPECT_EQ(copied.copies->copyCount(), 12);
      EXPECT_GT(differing(expected, empty.render()), 1500) << what;

      copied.copies->setCastShadows(false);
      EXPECT_GT(differing(expected, copied.render()), 200) << what;
      if (std::string_view(look.name) == "leaf")
        leaves.emplace(mirror, std::move(expected));
    }
}

namespace {

// Three to choose from under a node that is switched off: a box, one that is
// turned and sized, and one of two meshes. `under` for a place in the scene.
struct Shapes {
  std::shared_ptr<PhMesh3dResource> cube = box(0.6f, 0.6f, 0.6f),
                                    slab = box(0.4f, 0.8f, 0.2f),
                                    foot = box(0.7f, 0.2f, 0.7f),
                                    post = box(0.2f, 0.8f, 0.2f);
  std::shared_ptr<PhPbrMaterial3dResource> red = pbr({0.9f, 0.1f, 0.1f, 1.0f}),
                                           green = pbr({0.1f, 0.8f, 0.2f, 1}),
                                           blue = pbr({0.1f, 0.2f, 0.9f, 1});

  static void turn(PhNode3d &node) {
    node.transform().setRotation(PhQuaternionf(
        PhVector3f(0.0f, 0.0f, 1.0f), std::numbers::pi_v<float> / 5.0f));
    node.transform().setScale({1.5f, 1.0f, 2.0f});
  }
  PhNode3d *show(Stage &stage, int which, PhNode3d *under) const {
    if (which == 0)
      return stage.show(cube, red, under);
    if (which == 1) {
      auto *node = stage.show(slab, green, under);
      turn(*node);
      return node;
    }
    auto *model = stage.add("Model", under);
    stage.show(foot, blue, model);
    stage.show(post, red, model)->transform().setPosition({0.1f, 0.5f, 0.0f});
    return model;
  }
  PhNode3d *group(Stage &stage) const {
    auto *all = stage.add("Shapes");
    for (int which = 0; which < 3; ++which)
      // Side by side, to be seen: no matter to the copies.
      show(stage, which, all)
          ->transform()
          .setPosition({float(which) * 3.0f, 9.0f, 0.0f});
    all->setActive(false);
    return all;
  }
};

} // namespace

// In turn, each in its own materials, with all the meshes it is made of.
TEST_F(PhMeshCopiesRender, SeveralShapesAreWhatANodeForEachIs) {
  const Shapes shapes;
  Stage one, many;
  one.set(&S::gridCount, PhVector3i(3, 1, 3));
  one.set(&S::spacing, PhVector3f(1.3f, 1.0f, 1.3f));
  one.copies->setShapes(PhRef<PhNode3d>(shapes.group(one)));
  one.node->transform().setPosition({0.0f, 0.4f, 0.0f});
  const PhImage copied = one.render();
  EXPECT_EQ(one.copies->copyCount(), 9);
  EXPECT_EQ(one.copies->status().severity, PhSeverity::Ok)
      << one.copies->status().message;
  for (int i = 0; i < 9; ++i) {
    auto *place = many.add("Place");
    place->transform().setPosition(
        {float(i % 3 - 1) * 1.3f, 0.4f, float(i / 3 - 1) * 1.3f});
    shapes.show(many, i % 3, place);
  }
  expectSame(many.render(), copied);
  // They reach as far as the shapes there do: a box to the left, the one of two
  // meshes to the right.
  const PhAABB bounds = one.copies->worldBounds();
  EXPECT_NEAR(bounds.min.x(), -1.3f - 0.3f, 1e-4f);
  EXPECT_NEAR(bounds.max.x(), 1.3f + 0.35f, 1e-4f);
  EXPECT_GT(bounds.max.y(), 0.4f + 0.9f - 1e-3f);

  // One switched off is none of them; without any the node's own mesh is.
  auto *group = one.copies->shapes().get();
  for (int i = 1; i < 3; ++i)
    group->getChild(i)->setActive(false);
  Stage alone;
  alone.set(&S::gridCount, PhVector3i(3, 1, 3));
  alone.set(&S::spacing, PhVector3f(1.3f, 1.0f, 1.3f));
  alone.node->transform().setPosition({0.0f, 0.4f, 0.0f});
  alone.copy(shapes.cube, {shapes.red});
  expectSame(alone.render(), one.render());
  group->getChild(0)->setActive(false);
  one.scene.advanceContent(0.1);
  EXPECT_EQ(one.copies->copyCount(), 0);
  EXPECT_EQ(one.copies->status().severity, PhSeverity::Warning);
}

// Which shape one is changes nothing about where it is and what it is given.
TEST_F(PhMeshCopiesRender, EveryShapeStandsWhereItsNumberDoes) {
  const Shapes shapes;
  for (const Layout layout : {Layout::Grid, Layout::Surface, Layout::Points}) {
    Stage one, several;
    for (Stage *stage : {&one, &several}) {
      stage->copy(shapes.cube, {shapes.red});
      stage->set(&S::layout, layout);
      stage->set(&S::count, 200);
      stage->set(&S::gridCount, PhVector3i(10, 1, 20));
      stage->set(&S::randomRotation, PhVector3f(90.0f, 90.0f, 90.0f));
      stage->set(&S::choice, PhMeshCopyChoice::Random);
      if (layout == Layout::Surface)
        stage->copies->setSource(
            PhRef<PhNode3d>(stage->show(box(2.0f, 1.0f, 2.0f), shapes.green)));
      if (layout == Layout::Points) {
        std::vector<PhPointCloud::Point> points;
        for (int i = 0; i < 150; ++i)
          points.push_back({{float(i) * 0.1f, 0.0f, 0.0f},
                            PhColor(1.0f, float(i) / 150.0f, 0.0f, 1.0f),
                            0.0f});
        stage->copies->setSource(PhRef<PhNode3d>(stage->cloud(points)));
      }
      auto random = stage->affect(PhCopyEffectorKind::Random);
      random->change(&PhCopyEffector::offset, PhVector3f(1.0f, 1.0f, 1.0f),
                     "offset");
    }
    // As many of each as one mesh is, without its own turn.
    auto *all = several.add("Shapes");
    for (int i = 0; i < 4; ++i)
      several.show(shapes.cube, shapes.red, all);
    several.copies->setShapes(PhRef<PhNode3d>(all));
    const auto expected = one.placed(), placed = several.placed();
    ASSERT_EQ(expected.size(), layout == Layout::Points ? 150u : 200u);
    ASSERT_EQ(placed.size(), expected.size());
    EXPECT_EQ(several.copies->copyCount(), one.copies->copyCount());
    for (size_t i = 0; i < placed.size(); ++i)
      ASSERT_EQ(std::memcmp(&placed[i], &expected[i], sizeof(PhMeshCopy)), 0)
          << int(layout) << " " << i;
  }
}

TEST_F(PhMeshCopiesRender, AClickFindsWhichOfTheShapesItIs) {
  const Shapes shapes;
  Stage stage;
  stage.set(&S::layout, Layout::Line);
  stage.set(&S::count, 6);
  stage.set(&S::align, false);
  stage.set(&S::lineEnd, PhVector3f(10.0f, 0.0f, 0.0f));
  stage.copies->setShapes(PhRef<PhNode3d>(shapes.group(stage)));
  stage.scene.advanceContent(0.0);
  const auto from = [&](float x, float y) {
    return stage.copies->touch({{x, y, -5.0f}, {0.0f, 0.0f, 1.0f}});
  };
  for (int i = 0; i < 6; ++i) {
    const PhTouch3d hit = from(float(i) * 2.0f, 0.0f);
    EXPECT_EQ(hit.copy, i);
    const float front = i % 3 == 0 ? 0.3f : i % 3 == 1 ? 0.2f : 0.35f;
    EXPECT_NEAR(hit.t, 5.0f - front, 1e-4f) << i;
  }
  // The post of those of two meshes, where the others have nothing.
  EXPECT_EQ(from(4.1f, 0.8f).copy, 2);
  EXPECT_LT(from(0.1f, 0.8f).t, 0.0f);
}

// Moved, turned, sized, coloured and hidden, each by its own.
TEST_F(PhMeshCopiesRender, DataDoesWhatANodesTransformDoes) {
  const PhColor colors[] = {{1.0f, 0.5f, 0.2f, 1.0f}, {0.2f, 0.6f, 1.0f, 1.0f}};
  auto data = std::make_shared<PhMeshCopyData>();
  data->positions = {
      {-1.0f, 1.0f, 0.0f}, {1.0f, 1.2f, 0.5f}, {0.0f, 1.0f, 0.0f}};
  data->rotations = {PhQuaternionf::fromEulerYXZ(PhVector3f(0.3f, 0.7f, 0.0f)),
                     PhQuaternionf::fromEulerYXZ(PhVector3f(0.0f, -0.4f, 0.6f)),
                     PhQuaternionf()};
  data->scales = {{1.0f, 2.0f, 1.0f}, {1.5f, 1.5f, 1.5f}, {1.0f, 1.0f, 1.0f}};
  data->colors = {colors[0], colors[1], colors[0]};
  data->shown = {1, 1, 0};
  const auto light = [](float shown) { return std::pow(shown, 2.2f); };
  for (const bool lit : {true, false}) {
    Stage nodes, copied;
    const auto mesh = box(0.6f, 0.5f, 0.4f);
    for (int i = 0; i < 2; ++i) {
      // The colour is the one the display shows, whether the material works in
      // that or in light.
      const PhColor &c = colors[i];
      std::shared_ptr<PhMaterial3dResource> made = unlit(c);
      if (lit)
        made = pbr({light(c.r), light(c.g), light(c.b), 1.0f});
      auto *node = nodes.show(mesh, made);
      node->transform().setPosition(data->positions[i]);
      node->transform().setRotation(data->rotations[i]);
      node->transform().setScale(data->scales[i]);
    }
    copied.copy(mesh, {});
    if (!lit)
      copied.copy(mesh, {unlit({1.0f, 1.0f, 1.0f, 1.0f})});
    copied.set(&S::layout, Layout::Given);
    copied.copies->setData(data);
    expectSame(nodes.render(), copied.render(), lit ? "lit" : "unlit");
  }
}

// A part of the mesh each, and all layers of one that has none.
TEST_F(PhMeshCopiesRender, EverySlotIsDrawnWithItsMaterial) {
  auto parts = PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f);
  const uint32_t third = parts->indexCount() / 3;
  parts->clearSubMeshes();
  for (uint32_t slot = 0; slot < 3; ++slot)
    parts->addSubMesh({slot * third, third, 0, slot});
  const auto mesh = std::make_shared<PhMesh3dResource>(parts);
  auto glass = pbr({0.2f, 0.6f, 0.9f, 0.5f});
  glass->setTransparent(true);
  const auto red = pbr({0.9f, 0.1f, 0.1f, 1.0f});
  const auto blue = pbr({0.1f, 0.1f, 0.9f, 1.0f});
  Stage nodes, copied;
  for (auto *each : {nodes.show(mesh, {red, blue, glass}), copied.node}) {
    each->transform().setPosition({0.0f, 1.0f, 0.0f});
    each->transform().setRotation(
        PhQuaternionf::fromEulerYXZ(PhVector3f(0.4f, 0.6f, 0.0f)));
  }
  copied.copy(mesh, {red, blue, glass});
  copied.set(&S::gridCount, PhVector3i(1, 1, 1));
  const PhImage expected = nodes.render();
  expectSame(expected, copied.render());
  // One without takes the first's.
  Stage first, less;
  for (auto *each : {first.show(mesh, {red, red, red}), less.node})
    each->transform().setPosition({0.0f, 1.0f, 0.0f});
  less.copy(mesh, {red});
  less.set(&S::gridCount, PhVector3i(1, 1, 1));
  expectSame(first.render(), less.render());

  // One not in parts is drawn whole with each of them.
  auto bare = PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f);
  bare->clearSubMeshes();
  const auto whole = std::make_shared<PhMesh3dResource>(bare);
  Stage layers, layered;
  for (auto *each : {layers.show(whole, {red, glass}), layered.node})
    each->transform().setPosition({0.0f, 1.0f, 0.0f});
  layered.copy(whole, {red, glass});
  layered.set(&S::gridCount, PhVector3i(1, 1, 1));
  expectSame(layers.render(), layered.render());
}

TEST_F(PhMeshCopiesRender, OnesOverEverythingCastTheirShadow) {
  Stage nodes(false), copied(false);
  const auto mesh = box(0.7f, 0.7f, 0.7f);
  for (int x = 0; x < 3; ++x)
    nodes.show(mesh, pbr({1.0f, 1.0f, 1.0f, 1.0f}))
        ->transform()
        .setPosition({float(x) * 1.5f - 1.5f, 3.5f, 0.0f});
  copied.copy(mesh, {pbr({1.0f, 1.0f, 1.0f, 1.0f})});
  copied.set(&S::gridCount, PhVector3i(3, 1, 1));
  copied.node->transform().setPosition({0.0f, 3.5f, 0.0f});
  expectSame(nodes.render(), copied.render());
}

TEST_F(PhMeshCopiesRender, TheNearCoverTheFarWhereTheyBlend) {
  auto material = unlit({1.0f, 1.0f, 1.0f, 1.0f});
  material->setTransparent(true);
  Stage stage;
  stage.camera->node()->transform().setPosition({0.0f, 1.0f, -6.0f});
  stage.camera->node()->transform().lookAt(PhVector3f(0.0f, 1.0f, 0.0f));
  stage.node->transform().setPosition({0.0f, 1.0f, 0.0f});
  stage.copy(box(1.0f, 1.0f, 0.001f), {material});
  stage.set(&S::layout, Layout::Given);
  // Neither from the front nor from the back.
  const int kMany = 97;
  auto data = std::make_shared<PhMeshCopyData>();
  for (int i = 0; i < kMany; ++i) {
    const float z = float(i * 31 % kMany) / float(kMany);
    data->positions.push_back({0.0f, 0.0f, z * 4.0f - 2.0f});
    data->colors.push_back({1.0f - z, z, 0.0f, 1.0f});
  }
  stage.copies->setData(data);
  const PhColor front = stage.render().getPixel(kSize / 2, kSize / 2);
  EXPECT_NEAR(front.r, 1.0f, 0.03f);
  EXPECT_NEAR(front.g, 0.0f, 0.03f);
  // And from the other side.
  stage.camera->node()->transform().setPosition({0.0f, 1.0f, 6.0f});
  stage.camera->node()->transform().lookAt(PhVector3f(0.0f, 1.0f, 0.0f));
  const PhColor back = stage.render().getPixel(kSize / 2, kSize / 2);
  EXPECT_NEAR(back.r, 1.0f / kMany, 0.03f);
  EXPECT_NEAR(back.g, 1.0f, 0.03f);
}

// What blends fogs itself, by how far away each is.
TEST_F(PhMeshCopiesRender, FogHidesThemAsItHidesANodeForEach) {
  auto material = unlit({1.0f, 0.4f, 0.2f, 1.0f});
  material->setTransparent(true);
  const auto mesh = box(0.5f, 0.5f, 0.5f);
  Stage nodes, copied, clear;
  for (Stage *stage : {&nodes, &copied}) {
    auto fog = std::make_shared<PhFogComponent3d>();
    fog->setDensity(0.2f);
    stage->add("Fog")->addComponent(fog);
  }
  for (Stage *stage : {&copied, &clear}) {
    stage->node->transform().setPosition({0.0f, 1.0f, 0.0f});
    stage->copy(mesh, {material});
    stage->set(&S::layout, Layout::Line);
    stage->set(&S::count, 4);
    stage->set(&S::lineEnd, PhVector3f(3.0f, 0.0f, 6.0f));
    stage->set(&S::align, false);
  }
  for (const PhMeshCopy &copy : copied.placed()) {
    const PhVector3f at = placeOf(copy);
    nodes.show(mesh, material)->transform().setPosition(at);
  }
  const PhImage expected = nodes.render();
  expectSame(expected, copied.render());
  EXPECT_GT(differing(expected, clear.render()), 1500);
}

// On the source as it is placed and stretched, upright on it, and as large as
// their own node says.
TEST_F(PhMeshCopiesRender, OnASurfaceTheyStandAllOverIt) {
  Stage stage;
  const PhVector3f size(1.0f, 2.0f, 3.0f);
  auto *ground = stage.show(box(size.x(), size.y(), size.z()),
                            pbr({0.5f, 0.5f, 0.5f, 1.0f}));
  ground->transform().setPosition({1.0f, 2.0f, 3.0f});
  ground->transform().setRotation(
      PhQuaternionf::fromEulerYXZ(PhVector3f(0.3f, 0.8f, 0.2f)));
  ground->transform().setScale({2.0f, 1.0f, 0.5f});
  // Where the node is makes no difference, only how large.
  stage.node->transform().setPosition({5.0f, 5.0f, 5.0f});
  stage.node->transform().setScale({0.5f, 0.5f, 0.5f});
  stage.copy(box(0.1f, 0.1f, 0.1f), {});
  stage.set(&S::layout, Layout::Surface);
  stage.set(&S::count, 3000);
  stage.copies->setSource(PhRef<PhNode3d>(ground));
  const auto copies = stage.placed();
  ASSERT_EQ(copies.size(), 3000u);
  const PhMatrix4f back = ground->worldMatrix().inverse();
  const PhQuaternionf turned = ground->transform().rotation();
  int sides[3] = {};
  for (const PhMeshCopy &copy : copies) {
    const PhVector3f at = through(back, placeOf(copy));
    int side = -1;
    for (int axis = 0; axis < 3; ++axis) {
      EXPECT_LE(std::abs(at[axis]), size[axis] * 0.5f + 1e-4f);
      if (std::abs(std::abs(at[axis]) - size[axis] * 0.5f) < 1e-4f)
        side = axis;
    }
    ASSERT_GE(side, 0);
    ++sides[side];
    PhVector3f normal(0.0f, 0.0f, 0.0f);
    normal[side] = at[side] > 0.0f ? 1.0f : -1.0f;
    const PhVector3f up = axisOf(copy, 1);
    EXPECT_NEAR(up.norm(), 0.5f, 1e-4f);
    // Within an edge of two sides either is right.
    int edges = 0;
    for (int axis = 0; axis < 3; ++axis)
      edges += std::abs(std::abs(at[axis]) - size[axis] * 0.5f) < 1e-3f;
    if (edges == 1)
      EXPECT_LT((up - turned * normal * 0.5f).norm(), 1e-3f);
    EXPECT_GT(axisOf(copy, 0).cross(up).dot(axisOf(copy, 2)), 0.0f);
  }
  // As often on each side as it is large: 6, 3 and 2 of 11.
  EXPECT_NEAR(sides[0] / 3000.0, 6.0 / 11.0, 0.04);
  EXPECT_NEAR(sides[1] / 3000.0, 3.0 / 11.0, 0.04);
  EXPECT_NEAR(sides[2] / 3000.0, 2.0 / 11.0, 0.04);

  // Not turned with it when they are not to.
  stage.set(&S::align, false);
  for (const PhMeshCopy &copy : stage.placed())
    ASSERT_LT((axisOf(copy, 1) - PhVector3f(0.0f, 0.5f, 0.0f)).norm(), 1e-4f);
  // They go with the source, each in its place on it.
  const auto before = stage.placed();
  ground->transform().setPosition({1.0f, 3.0f, 3.0f});
  const auto after = stage.placed();
  ASSERT_EQ(after.size(), before.size());
  for (size_t i = 0; i < after.size(); ++i)
    ASSERT_LT(
        (placeOf(after[i]) - placeOf(before[i]) - PhVector3f(0.0f, 1.0f, 0.0f))
            .norm(),
        1e-3f);
  // More of them leave those there are where they were; another seed does not.
  stage.set(&S::count, 4000);
  const auto more = stage.placed();
  ASSERT_EQ(more.size(), 4000u);
  EXPECT_EQ(placeOf(more[7]), placeOf(after[7]));
  stage.set(&S::seed, 5);
  EXPECT_NE(placeOf(stage.placed()[7]), placeOf(after[7]));
}

// Bent every frame, it carries them along.
TEST_F(PhMeshCopiesRender, OnABentSurfaceTheyStandWhereItIsNow) {
  auto geometry = PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f);
  PhMesh3d::MorphTarget wide;
  wide.name = "wide";
  for (const auto &vertex : geometry->vertices())
    wide.positions.push_back({vertex.position.x(), 0.0f, 0.0f});
  geometry->setMorphTargets({wide});
  Stage stage;
  auto *ground = stage.show(std::make_shared<PhMesh3dResource>(geometry),
                            pbr({0.5f, 0.5f, 0.5f, 1.0f}));
  auto morphs = std::make_shared<PhMorphTargetsComponent3d>();
  ground->addComponent(morphs);
  stage.copy(box(0.1f, 0.1f, 0.1f), {});
  stage.set(&S::layout, Layout::Surface);
  stage.set(&S::count, 200);
  stage.copies->setSource(PhRef<PhNode3d>(ground));
  const auto rest = stage.placed();
  ASSERT_EQ(rest.size(), 200u);
  for (const double weight : {0.5, 1.0, 0.0}) {
    morphs->setWeight("wide", weight);
    // It is bent after they are placed when it comes later in the tree.
    stage.placed();
    const auto bent = stage.placed();
    ASSERT_EQ(bent.size(), rest.size());
    for (size_t i = 0; i < bent.size(); ++i) {
      PhVector3f expected = placeOf(rest[i]);
      expected.x() *= 1.0f + float(weight);
      ASSERT_LT((placeOf(bent[i]) - expected).norm(), 1e-4f) << weight;
    }
  }
}

TEST_F(PhMeshCopiesRender, OnACloudThereIsOneOnEachPoint) {
  Stage stage;
  std::vector<PhPointCloud::Point> points(1000);
  for (int i = 0; i < 1000; ++i) {
    points[i].position =
        PhVector3f(float(i % 10), float(i / 10 % 10), float(i / 100));
    points[i].color = PhColor(i % 2 ? 1.0f : 0.0f, 1.0f, 0.0f, 1.0f);
  }
  auto *cloud = stage.cloud(points);
  cloud->transform().setPosition({0.0f, 0.0f, 2.0f});
  cloud->transform().setScale({0.1f, 0.1f, 0.1f});
  stage.copy(box(0.1f, 0.1f, 0.1f), {});
  stage.set(&S::layout, Layout::Points);
  stage.copies->setSource(PhRef<PhNode3d>(cloud));
  const auto expect = [&](size_t count, int stride) {
    const auto copies = stage.placed();
    ASSERT_EQ(copies.size(), count);
    for (size_t i = 0; i < count; ++i) {
      const auto &point = points[i * size_t(stride)];
      ASSERT_LT(
          (placeOf(copies[i]) - through(cloud->worldMatrix(), point.position))
              .norm(),
          1e-4f)
          << i;
      ASSERT_NEAR(axisOf(copies[i], 0).norm(), 1.0f, 1e-5f);
      ASSERT_NEAR(copies[i].color[0], point.color.r, 1e-3f) << i;
    }
  };
  expect(1000, 1);
  EXPECT_EQ(stage.copies->status().severity, PhSeverity::Ok);
  stage.set(&S::maxCopies, 300);
  expect(250, 4);
  stage.set(&S::maxCopies, 10000);

  // A live one: more points, then fewer.
  auto *resource = cloud->getComponent<PhPointCloudRendererComponent3d>()
                       ->pointCloud()
                       .get();
  const auto all = points;
  points.insert(points.end(), all.begin(), all.end());
  PhPointCloud more, fewer;
  more.setPoints(points);
  resource->setPointCloud(std::move(more));
  expect(2000, 1);
  points.resize(10);
  points[3].position = PhVector3f(50.0f, 0.0f, 0.0f);
  fewer.setPoints(points);
  resource->setPointCloud(std::move(fewer));
  expect(10, 1);
  stage.copies->setSourceColor(false);
  for (const PhMeshCopy &copy : stage.placed())
    EXPECT_NEAR(copy.color[0], 1.0f, 1e-5f);
}

namespace {

// Out of a box and up, turning, of two colours; before the copies in the tree,
// for these to stand where they are now.
std::shared_ptr<PhParticleComponent3d> emit(Stage &stage,
                                            PhParticleSettings settings) {
  auto asset = std::make_shared<PhParticleResource>();
  asset->setSettings(settings);
  auto emitter = std::make_shared<PhParticleComponent3d>();
  emitter->setParticles(PhRef<PhParticleResource>(asset));
  emitter->setPlayOnStart(false);
  auto *node = stage.scene.rootNode()->insertChild(
      std::make_unique<PhNode3d>("Particles"), 0);
  node->transform().setPosition({0.0f, 0.2f, 0.0f});
  node->addComponent(emitter);
  stage.set(&S::layout, Layout::Particles);
  stage.copies->setSource(PhRef<PhNode3d>(node));
  return emitter;
}

PhParticleSettings rising() {
  PhParticleSettings s;
  s.rate = 40.0f;
  s.lifetime = {1.0f, 1.0f};
  s.maxParticles = 64;
  s.shape = PhParticleShape::Box;
  s.shapeSize = {4.0f, 0.2f, 2.0f};
  s.speed = {0.5f, 2.0f};
  s.size = {0.2f, 0.5f};
  s.rotation = {-180.0f, 180.0f};
  s.color = PhColor(1.0f, 0.5f, 0.2f, 1.0f);
  s.colorTo = PhColor(0.2f, 0.6f, 1.0f, 1.0f);
  return s;
}

} // namespace

// As the particles draw a mesh themselves.
TEST_F(PhMeshCopiesRender, OnParticlesTheyAreAsThoseAre) {
  for (const auto facing :
       {PhParticleFacing::Billboard, PhParticleFacing::Stretched}) {
    Stage own, copied;
    auto settings = rising();
    settings.facing = facing;
    settings.stretch = 0.2f;
    const auto cube = box(1.0f, 0.5f, 0.8f);
    const auto white = pbr({1.0f, 1.0f, 1.0f, 1.0f});
    auto drawn = emit(own, settings);
    drawn->particles()->setMesh(PhRef<PhMesh3dResource>(cube));
    drawn->particles()->setMaterial(PhRef<PhSurfaceMaterial3dResource>(white));
    auto hidden = emit(copied, settings);
    hidden->setDrawn(false);
    copied.copy(cube, {white});
    for (auto &each : {drawn, hidden})
      each->seek(1.7);
    const PhImage expected = own.render();
    expectSame(expected, copied.render());
    EXPECT_EQ(copied.copies->status().severity, PhSeverity::Ok)
        << copied.copies->status().message;
    // All those alive and no more, though there is room for others.
    EXPECT_EQ(copied.copies->copyCount(), hidden->liveCount());
    EXPECT_LT(copied.copies->copyCount(), 64);
    EXPECT_GT(copied.copies->copyCount(), 30);
    // And something is to be seen: without them it is another picture.
    copied.copies->setSource({});
    EXPECT_GT(differing(expected, copied.render()), 200);
  }
}

// What a particle has of its own stays with it while others die and are born,
// whichever of the shapes it is.
TEST_F(PhMeshCopiesRender, AParticleKeepsItsCopyForLife) {
  const Shapes shapes;
  for (const int most : {10000, 20}) {
    Stage stage;
    auto settings = rising();
    settings.speed = {0.0f, 0.0f};
    auto emitter = emit(stage, settings);
    emitter->setDrawn(false);
    stage.set(&S::maxCopies, most);
    stage.set(&S::align, false);
    stage.copies->setSourceColor(false);
    auto *all = stage.add("Shapes");
    for (int i = 0; i < 3; ++i)
      stage.show(shapes.cube, shapes.red, all);
    stage.copies->setShapes(PhRef<PhNode3d>(all));
    // Told apart by their colour: its light is the slot.
    auto data = std::make_shared<PhMeshCopyData>();
    for (int i = 0; i < 64; ++i)
      data->colors.push_back(
          PhColor(std::pow(float(i + 1) / 64.0f, 1.0f / 2.2f), 0, 0, 1));
    stage.copies->setData(data);
    const int stride = most < 64 ? 4 : 1;
    for (const double at : {0.5, 1.5, 1.61, 3.0, 4.9}) {
      emitter->seek(at);
      const auto placed = stage.placed();
      const auto alive = emitter->system().read();
      const uint32_t oldest = emitter->system().slots().oldest;
      ASSERT_EQ(emitter->system().slots().count, 64u);
      size_t expected = 0;
      for (size_t i = 0; i < alive.size(); ++i) {
        const uint32_t slot = (oldest + uint32_t(i)) % 64u;
        // The moment shown is a little after the last step, where it may have
        // died.
        const double since =
            at - std::floor(at / PhParticleSystem::Step + 1e-6) *
                     PhParticleSystem::Step;
        if (slot % stride != 0 || alive[i].age + since >= alive[i].life)
          continue;
        ++expected;
        const auto of = std::ranges::find_if(placed, [&](const auto &copy) {
          return std::abs(copy.color[0] * 64.0f - float(slot / stride + 1)) <
                 0.1f;
        });
        ASSERT_NE(of, placed.end()) << at << " " << slot;
        for (int axis = 0; axis < 3; ++axis)
          EXPECT_NEAR(placeOf(*of)[axis], alive[i].position[axis], 1e-4f)
              << at << " " << slot;
        EXPECT_NEAR(axisOf(*of, 0).x(), alive[i].size, 1e-4f);
      }
      EXPECT_EQ(std::ranges::count_if(placed,
                                      [](const auto &copy) {
                                        return axisOf(copy, 0).norm() > 0.0f;
                                      }),
                expected)
          << at;
    }
  }
}

TEST_F(PhMeshCopiesRender, WithoutParticlesThereAreNone) {
  Stage stage;
  stage.copy(box(1.0f, 1.0f, 1.0f), {});
  auto emitter = emit(stage, rising());
  // Before the first is born.
  stage.scene.advanceContent(0.0);
  EXPECT_EQ(stage.copies->copyCount(), 0);
  EXPECT_EQ(stage.copies->status().severity, PhSeverity::Ok)
      << stage.copies->status().message;
  emitter->seek(1.0);
  stage.scene.advanceContent(0.0);
  EXPECT_GT(stage.copies->copyCount(), 0);
  // Not shown, they have nothing on them either.
  emitter->node()->setActive(false);
  stage.scene.advanceContent(0.0);
  EXPECT_EQ(stage.copies->copyCount(), 0);
  EXPECT_EQ(stage.copies->status().severity, PhSeverity::Warning);
  stage.copies->setSource(
      PhRef<PhNode3d>(stage.show(box(1, 1, 1), pbr({1.0f, 1.0f, 1.0f, 1.0f}))));
  stage.scene.advanceContent(0.0);
  EXPECT_EQ(stage.copies->status().severity, PhSeverity::Warning);
}

TEST_F(PhMeshCopiesRender, FillingABoxTheyAreAGrid) {
  // Mirrored too: neither is to be turned inside out.
  for (const float mirror : {1.0f, -1.0f}) {
    Stage grid, filling;
    const auto brick = box(0.4f, 0.3f, 0.6f);
    const auto red = pbr({0.9f, 0.3f, 0.2f, 1.0f});
    auto *block = filling.add("Block");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(box(1.5f, 1.0f, 2.0f)));
    block->addComponent(shape);
    for (auto *each : {grid.node, block}) {
      each->transform().setPosition({0.2f, 1.0f, 0.3f});
      each->transform().setRotation(
          PhQuaternionf::fromEulerYXZ(PhVector3f(0.2f, 0.5f, 0.1f)));
      each->transform().setScale({mirror, 1.0f, 1.0f});
    }
    grid.copy(brick, {red});
    grid.set(&S::gridCount, PhVector3i(3, 2, 2));
    grid.set(&S::spacing, PhVector3f(0.5f, 0.5f, 1.0f));
    filling.copy(brick, {red});
    filling.set(&S::layout, Layout::Volume);
    filling.set(&S::spacing, PhVector3f(0.5f, 0.5f, 1.0f));
    filling.copies->setSource(PhRef<PhNode3d>(block));
    // Where the node itself is does not matter.
    filling.node->transform().setPosition({30.0f, 0.0f, 0.0f});
    EXPECT_TRUE(filling.placed().empty());
    EXPECT_TRUE(filling.copies->hasLiveContent());
    const auto copies = filling.filled(12);
    EXPECT_FALSE(filling.copies->hasLiveContent());
    const auto expected = grid.placed();
    ASSERT_EQ(copies.size(), expected.size());
    for (size_t i = 0; i < copies.size(); ++i)
      for (int k = 0; k < 12; ++k)
        ASSERT_NEAR(copies[i].rows[k], expected[i].rows[k], 1e-4f) << i;
    expectSame(grid.render(), filling.render(), std::to_string(mirror));
    const PhAABB a = grid.copies->worldBounds();
    const PhAABB b = filling.copies->worldBounds();
    EXPECT_LT((a.min - b.min).norm() + (a.max - b.max).norm(), 1e-3f);
    // A click finds them, unlike those only the GPU knows.
    const PhPictureRay3d ray{{0.2f, 1.25f, -5.0f}, {0.0f, 0.0f, 1.0f}};
    EXPECT_GE(filling.copies->touch(ray).copy, 0);
    EXPECT_EQ(filling.copies->touch(ray).copy, grid.copies->touch(ray).copy);
  }
}

TEST_F(PhMeshCopiesRender, LetterByLetterItIsTheText) {
  if (!PhPanelPainter::systemFace())
    GTEST_SKIP() << "no font on this machine";
  const auto write = [](Stage &stage, bool isDrawn) {
    auto *node = stage.add("Text");
    auto text = std::make_shared<PhTextComponent3d>();
    text->setText("Hello\nworld");
    text->setSize(0.8f);
    text->setDepth(0.2f);
    node->addComponent(std::make_shared<PhMeshComponent3d>());
    node->addComponent(text);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials(std::vector<std::shared_ptr<PhMaterial3dResource>>{
        pbr({0.9f, 0.3f, 0.2f, 1.0f}), pbr({0.2f, 0.4f, 0.9f, 1.0f})});
    renderer->setEnabled(isDrawn);
    node->addComponent(renderer);
    node->transform().setPosition({0.1f, 1.0f, 0.2f});
    node->transform().setRotation(
        PhQuaternionf::fromEulerYXZ(PhVector3f(0.1f, 0.3f, 0.05f)));
    return node;
  };
  // Mirrored too: neither is to be turned inside out.
  for (const float mirror : {1.0f, -1.0f}) {
    SCOPED_TRACE(mirror);
    Stage whole, apart;
    write(whole, true)->transform().setScale({mirror, 1.0f, 1.0f});
    // The copies are asked for before the text has been at it.
    auto *node = write(apart, false);
    node->transform().setScale({mirror, 1.0f, 1.0f});
    apart.set(&S::layout, Layout::Pieces);
    EXPECT_TRUE(apart.placed().empty());
    EXPECT_EQ(apart.copies->status().severity, PhSeverity::Warning);
    apart.copies->setSource(PhRef<PhNode3d>(node));
    // Where the node itself is does not matter.
    apart.node->transform().setPosition({30.0f, 0.0f, 0.0f});
    EXPECT_EQ(apart.placed().size(), 10u);
    EXPECT_EQ(apart.copies->status().severity, PhSeverity::Ok);
    ASSERT_EQ(apart.copies->copiedShapes().size(), 7u); // Helowrd
    whole.placed();
    expectSame(whole.render(), apart.render(), std::to_string(mirror));

    // Beside the text it needs no source.
    if (mirror > 0.0f) {
      auto beside = std::make_shared<PhMeshCopiesComponent3d>();
      beside->change(&S::layout, Layout::Pieces, "layout");
      apart.node->setActive(false);
      node->addComponent(beside);
      expectSame(whole.render(), apart.render(), "beside");
    }
  }
}

TEST_F(PhMeshCopiesRender, WhatIsBrokenLooksWholeUntilItIsMoved) {
  std::array<PhImage, 3> drawn;
  for (int as = 0; as < 3; ++as) {
    Stage stage;
    auto *node =
        stage.show(std::make_shared<PhMesh3dResource>(
                       PhPrimitiveMesh3d::makeBoxGeometry(1.6f, 1.2f, 0.8f)),
                   pbr({0.9f, 0.3f, 0.2f, 1.0f}));
    node->transform().setPosition({0.1f, 1.0f, 0.2f});
    node->transform().setRotation(
        PhQuaternionf::fromEulerYXZ(PhVector3f(0.1f, 0.6f, 0.05f)));
    if (as > 0)
      node->addComponent(std::make_shared<PhMeshFractureComponent3d>());
    if (as == 2) {
      node->getComponent<PhMeshRendererComponent3d>()->setEnabled(false);
      stage.set(&S::layout, Layout::Pieces);
      stage.copies->setSource(PhRef<PhNode3d>(node));
      EXPECT_GE(stage.placed().size(), 25u);
      EXPECT_EQ(stage.copies->status().severity, PhSeverity::Ok);
    }
    drawn[as] = stage.render();
  }
  expectSame(drawn[0], drawn[1], "in one mesh");
  expectSame(drawn[0], drawn[2], "piece by piece");
}

TEST_F(PhMeshCopiesRender, AnEffectorMovesTheLettersNearIt) {
  if (!PhPanelPainter::systemFace())
    GTEST_SKIP() << "no font on this machine";
  Stage stage;
  auto text = std::make_shared<PhTextComponent3d>();
  text->setText("HHHHH");
  text->setSize(1.0f); // some 0.7 m from one to the next
  stage.node->addComponent(std::make_shared<PhMeshComponent3d>());
  stage.node->addComponent(text);
  stage.set(&S::layout, Layout::Pieces);
  const auto before = stage.placed();
  ASSERT_EQ(before.size(), 5u);
  auto effector = stage.affect(PhCopyEffectorKind::Move, PhFalloffArea::Sphere);
  effector->node()->transform().setScale({0.2f, 0.2f, 0.2f});
  effector->node()->transform().setPosition(placeOf(before[1]));
  const auto after = stage.placed();
  ASSERT_EQ(after.size(), 5u);
  for (size_t i = 0; i < 5; ++i) {
    const float gone = (placeOf(after[i]) - placeOf(before[i])).norm();
    if (i == 1)
      EXPECT_GT(gone, 0.1f);
    else
      EXPECT_LT(gone, 1e-4f) << i;
  }
  // Another text of as many letters is in their place at once.
  text->setText("IIIII");
  EXPECT_NE(stage.placed()[4].rows[3], before[4].rows[3]);
}

TEST_F(PhMeshCopiesRender, StepByStepTheyGoWithTheNode) {
  Stage stage;
  stage.copy(box(0.1f, 0.1f, 0.1f), {});
  stage.set(&S::layout, Layout::Steps);
  stage.set(&S::count, 3);
  stage.set(&S::stepMove, PhVector3f(0.0f, 0.0f, 1.0f));
  stage.set(&S::stepRotation, PhVector3f(0.0f, 90.0f, 0.0f));
  stage.node->transform().setPosition({5.0f, 0.0f, 0.0f});
  stage.node->transform().setScale({2.0f, 2.0f, 2.0f});
  EXPECT_EQ(stage.placed().size(), 3u);
  EXPECT_EQ(stage.copies->status().severity, PhSeverity::Ok);
  const auto &places = stage.copies->places();
  ASSERT_EQ(places.copies.size(), 3u);
  EXPECT_LT((placeOf(places.copies[2]) - PhVector3f(7.0f, 0.0f, 2.0f)).norm(),
            1e-4f);
  const PhAABB bounds = stage.copies->worldBounds();
  EXPECT_LE(bounds.min.x(), 4.9f);
  EXPECT_GE(bounds.max.x(), 7.1f);
  EXPECT_GE(bounds.max.z(), 2.1f);

  // It says so where they end before they are as many as asked for.
  stage.set(&S::count, 100);
  stage.set(&S::stepScale, 0.5f);
  EXPECT_EQ(stage.placed().size(), 20u);
  EXPECT_EQ(stage.copies->status().severity, PhSeverity::Warning);
}

TEST_F(PhMeshCopiesRender, WhatTheyFillTakesThemAlong) {
  Stage stage;
  auto *block = stage.add("Block");
  auto shape = std::make_shared<PhMeshComponent3d>();
  shape->setMesh(PhRef<PhMesh3dResource>(box(1.0f, 1.0f, 1.0f)));
  block->addComponent(shape);
  stage.copy(box(0.1f, 0.1f, 0.1f), {});
  stage.set(&S::layout, Layout::Volume);
  stage.set(&S::spacing, PhVector3f(0.5f, 0.5f, 0.5f));
  EXPECT_TRUE(stage.placed().empty());
  EXPECT_EQ(stage.copies->status().severity, PhSeverity::Info);
  stage.copies->setSource(PhRef<PhNode3d>(stage.add("Empty")));
  EXPECT_TRUE(stage.placed().empty());
  EXPECT_EQ(stage.copies->status().severity, PhSeverity::Warning);
  stage.copies->setSource(PhRef<PhNode3d>(block));
  ASSERT_EQ(stage.filled(8).size(), 8u);

  // As far apart as before in one that is larger: there are more.
  block->transform().setScale({2.0f, 1.0f, 1.0f});
  auto copies = stage.placed();
  ASSERT_EQ(copies.size(), 16u);
  EXPECT_LT((placeOf(copies[0]) - PhVector3f(-0.75f, -0.25f, -0.25f)).norm(),
            1e-4f);
  EXPECT_LT((placeOf(copies[1]) - PhVector3f(-0.25f, -0.25f, -0.25f)).norm(),
            1e-4f);
  EXPECT_NEAR(axisOf(copies[0], 0).norm(), 1.0f, 1e-4f); // no larger

  // Turned with it, or their places alone, by the node's own size.
  block->transform().setPosition({3.0f, 0.0f, 0.0f});
  block->transform().setRotation(PhQuaternionf::fromEulerYXZ(
      PhVector3f(0.0f, std::numbers::pi_v<float> / 2.0f, 0.0f)));
  stage.node->transform().setScale({1.0f, 1.0f, 2.0f});
  copies = stage.placed();
  ASSERT_EQ(copies.size(), 16u);
  EXPECT_LT((placeOf(copies[0]) - PhVector3f(2.75f, -0.25f, 0.75f)).norm(),
            1e-4f);
  EXPECT_LT((axisOf(copies[0], 2) - PhVector3f(2.0f, 0.0f, 0.0f)).norm(),
            1e-4f);
  stage.set(&S::align, false);
  copies = stage.placed();
  EXPECT_LT((placeOf(copies[0]) - PhVector3f(2.75f, -0.25f, 0.75f)).norm(),
            1e-4f);
  EXPECT_LT((axisOf(copies[0], 2) - PhVector3f(0.0f, 0.0f, 2.0f)).norm(),
            1e-4f);

  // No more than there may be.
  stage.set(&S::maxCopies, 5);
  copies = stage.placed();
  EXPECT_LE(copies.size(), 5u);
  EXPECT_GE(copies.size(), 1u);
  EXPECT_NE(stage.copies->status().message.find("as far apart"),
            std::string::npos);

  // Nothing for one of no size, and all of them again after it.
  block->transform().setScale({0.0f, 1.0f, 1.0f});
  EXPECT_TRUE(stage.placed().empty());
  stage.set(&S::maxCopies, 100);
  block->transform().setScale({1.0f, 1.0f, 1.0f});
  EXPECT_EQ(stage.placed().size(), 8u);
  stage.set(&S::layout, Layout::Grid);
  EXPECT_EQ(stage.placed().size(), 25u);
}

TEST_F(PhMeshCopiesRender, HeldStillTheyAreNotWorkedOutAgain) {
  Stage stage;
  stage.copy(box(0.5f, 0.5f, 0.5f), {});
  stage.render();
  const uint64_t before = stage.copies->depthSignature();
  EXPECT_NE(before, 0u);
  stage.render();
  EXPECT_EQ(stage.copies->depthSignature(), before);
  stage.node->transform().setPosition({0.0f, 1.0f, 0.0f});
  stage.render();
  EXPECT_NE(stage.copies->depthSignature(), before);
}

TEST_F(PhMeshCopiesRender, SaysWhatItIsMissing) {
  Stage stage;
  const auto says = [&] {
    stage.scene.advanceContent(0.0);
    return stage.copies->status();
  };
  EXPECT_EQ(says().severity, PhSeverity::Info);
  EXPECT_EQ(stage.copies->copyCount(), 0);
  stage.copy(box(1.0f, 1.0f, 1.0f), {});
  EXPECT_EQ(says().severity, PhSeverity::Ok);
  EXPECT_EQ(stage.copies->copyCount(), 25);
  stage.set(&S::layout, Layout::Given);
  EXPECT_EQ(says().severity, PhSeverity::Info);
  stage.set(&S::layout, Layout::Surface);
  EXPECT_EQ(says().severity, PhSeverity::Info);
  stage.copies->setSource(PhRef<PhNode3d>(stage.camera->node()));
  EXPECT_EQ(says().severity, PhSeverity::Warning);
  stage.set(&S::layout, Layout::Points);
  EXPECT_EQ(says().severity, PhSeverity::Warning);
  EXPECT_EQ(stage.copies->copyCount(), 0);
  EXPECT_GT(differing(stage.render(), Stage().render()), -1);
}

TEST_F(PhMeshCopiesRender, WithNoMeshChosenTheOneBesideItIsCopied) {
  const auto red = pbr({0.9f, 0.1f, 0.1f, 1.0f});
  Stage chosen, beside, twisted;
  chosen.copy(box(0.5f, 0.5f, 0.5f), {red});
  for (Stage *stage : {&beside, &twisted}) {
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(box(0.5f, 0.5f, 0.5f)));
    stage->node->addComponent(shape);
    stage->copies->setMaterials({red});
  }
  const PhImage expected = chosen.render();
  EXPECT_GT(differing(expected, Stage().render()), kEdges);
  expectSame(expected, beside.render());
  EXPECT_EQ(beside.copies->copyCount(), 25);
  EXPECT_EQ(beside.copies->worldBounds().max, chosen.copies->worldBounds().max);
  // As it is after what is done to it.
  auto deform = std::make_shared<PhMeshDeformComponent3d>();
  deform->setAngle(90.0f);
  twisted.node->addComponent(deform);
  twisted.scene.advanceContent(0.0);
  EXPECT_GT(differing(expected, twisted.render()), kEdges);
}

TEST_F(PhMeshCopiesRender, WhatAGraphSaidIsGoneWhenTheSceneStops) {
  Stage stage;
  stage.copy(box(0.5f, 0.5f, 0.5f), {});
  stage.set(&S::layout, Layout::Given);
  stage.scene.start();
  auto data = std::make_shared<PhMeshCopyData>();
  data->positions.resize(7, PhVector3f(0.0f, 1.0f, 0.0f));
  stage.copies->setData(data);
  EXPECT_EQ(stage.placed().size(), 7u);
  stage.scene.stop();
  EXPECT_EQ(stage.placed().size(), 0u);
  // And a layout that needs none is drawn all the same.
  stage.set(&S::layout, Layout::Grid);
  EXPECT_EQ(stage.placed().size(), 25u);
}

TEST_F(PhMeshCopiesRender, AClickFindsACopyAndNotTheGapBetween) {
  Stage stage;
  stage.copy(box(0.5f, 0.5f, 0.5f), {});
  stage.set(&S::gridCount, PhVector3i(3, 1, 1));
  stage.set(&S::spacing, PhVector3f(2.0f, 1.0f, 1.0f));
  stage.node->transform().setPosition({0.0f, 10.0f, 0.0f});
  stage.node->transform().setScale({2.0f, 2.0f, 2.0f});
  auto data = std::make_shared<PhMeshCopyData>();
  data->shown = {1, 1, 0};
  stage.copies->setData(data);
  stage.scene.advanceContent(0.0);
  const auto at = [&](float x) {
    PhPickContext ray;
    ray.rayOrigin = PhVector3f(x, 10.0f, -20.0f);
    ray.rayDirection = PhVector3f(0.0f, 0.0f, 1.0f);
    return stage.copies->pick(ray);
  };
  EXPECT_NEAR(at(0.0f), 19.5f, 1e-3f);
  EXPECT_NEAR(at(-4.0f), 19.5f, 1e-3f);
  EXPECT_NEAR(at(-3.6f), 19.5f, 1e-3f);
  EXPECT_LT(at(-2.0f), 0.0f);
  // Not where one is not shown.
  EXPECT_LT(at(4.0f), 0.0f);

  // A pointer on the show finds which it is, and how its side faces.
  const auto touched = [&](float x) {
    return stage.copies->touch(
        {PhVector3f(x, 10.0f, -20.0f), PhVector3f(0.0f, 0.0f, 1.0f)});
  };
  EXPECT_EQ(touched(0.0f).copy, 1);
  EXPECT_EQ(touched(-4.0f).copy, 0);
  EXPECT_NEAR(touched(-4.0f).t, 19.5f, 1e-3f);
  EXPECT_NEAR(std::abs(touched(-4.0f).normal.z()), 1.0f, 1e-4f);
  EXPECT_LT(touched(-2.0f).t, 0.0f);

  // A marquee, over a view that looks straight at them ten units a side.
  PhRectPickContext rect;
  rect.viewportWidth = rect.viewportHeight = 100.0f;
  Eigen::Matrix4f flat = Eigen::Matrix4f::Identity();
  flat(0, 0) = 0.2f;
  flat(1, 1) = 0.2f;
  flat(1, 3) = -2.0f;
  flat(2, 2) = 0.01f;
  flat(2, 3) = 0.5f;
  rect.viewProjection = PhMatrix4f(flat);
  const auto within = [&](float left, float right) {
    rect.min = PhVector2f(left, 0.0f);
    rect.max = PhVector2f(right, 100.0f);
    return stage.copies->pickRect(rect);
  };
  EXPECT_TRUE(within(45.0f, 55.0f));
  EXPECT_TRUE(within(0.0f, 20.0f));
  EXPECT_FALSE(within(20.0f, 40.0f));
  EXPECT_FALSE(within(80.0f, 100.0f));
}

// ── Effectors ────────────────────────────────────────────────────────────────

namespace {

using E = PhCopyEffector;
using Kind = PhCopyEffectorKind;
using Area = PhFalloffArea;

// A row of boxes a metre apart along X, `count` of them about the middle.
void row(Stage &stage, int count) {
  stage.copy(box(0.4f, 0.4f, 0.4f), {});
  stage.set(&S::gridCount, PhVector3i(count, 1, 1));
  stage.set(&S::spacing, PhVector3f(1.0f, 1.0f, 1.0f));
}

template <typename T, typename Of>
void put(PhCopyEffectorComponent3d &effector, T Of::*member, T value) {
  effector.change(member, value, "strength");
}

bool same(const PhMeshCopy &a, const PhMeshCopy &b) {
  return std::memcmp(&a, &b, sizeof(a)) == 0;
}
bool isShown(const PhMeshCopy &copy) {
  return axisOf(copy, 0).norm() + axisOf(copy, 1).norm() +
             axisOf(copy, 2).norm() >
         0.0f;
}
float apart(const PhVector3f &a, const PhVector3f &b) { return (a - b).norm(); }

} // namespace

// Along its own axes, whatever its scale, which stretches its area.
TEST_F(PhMeshCopiesRender, AnEffectorMovesThoseInItsArea) {
  Stage stage;
  row(stage, 9);
  const auto before = stage.placed();
  auto effector = stage.affect(Kind::Move, Area::Sphere);
  effector->setRadius(1.5f);
  put(*effector, &E::offset, PhVector3f(0.0f, 0.0f, 2.0f));
  auto &frame = effector->node()->transform();
  frame.setRotation(PhQuaternionf::fromEulerYXZ(
      PhVector3f(0.0f, std::numbers::pi_v<float> / 2.0f, 0.0f)));
  auto after = stage.placed();
  ASSERT_EQ(after.size(), 9u);
  for (int i = 0; i < 9; ++i) {
    // The others not at all, to the bit.
    if (std::abs(i - 4) > 1)
      EXPECT_TRUE(same(after[i], before[i])) << i;
    else
      EXPECT_LT(apart(placeOf(after[i]),
                      placeOf(before[i]) + PhVector3f(2.0f, 0.0f, 0.0f)),
                1e-4f)
          << i;
  }
  frame.setScale({1.0f, 1.0f, 2.2f});
  after = stage.placed();
  EXPECT_LT(apart(placeOf(after[1]), {-1.0f, 0.0f, 0.0f}), 1e-4f);
  EXPECT_TRUE(same(after[0], before[0]));

  // Round it in place of in it, and in a box.
  put(*effector, &E::outside, true);
  after = stage.placed();
  EXPECT_LT(apart(placeOf(after[0]), {-2.0f, 0.0f, 0.0f}), 1e-4f);
  EXPECT_TRUE(same(after[1], before[1]));
  put(*effector, &E::outside, false);
  put(*effector, &E::area, Area::Box);
  effector->setBoxSize(PhVector3f(0.1f, 0.1f, 1.5f));
  after = stage.placed();
  EXPECT_LT(apart(placeOf(after[3]), {1.0f, 0.0f, 0.0f}), 1e-4f);
  EXPECT_TRUE(same(after[2], before[2]));

  // Softly from the edge: a metre in from three it has a third of the way.
  put(*effector, &E::area, Area::Sphere);
  put(*effector, &E::falloff, 1.0f);
  put(*effector, &E::strength, -0.5f);
  frame.setScale({1.0f, 1.0f, 1.0f});
  effector->setRadius(3.0f);
  after = stage.placed();
  const float third = 1.0f / 3.0f;
  const float share = third * third * (3.0f - 2.0f * third);
  EXPECT_LT(apart(placeOf(after[6]), {2.0f - share, 0.0f, 0.0f}), 1e-4f);
  EXPECT_LT(apart(placeOf(after[4]), {-1.0f, 0.0f, 0.0f}), 1e-4f);
}

// As a node's own turn and scale would, however the copies stand.
TEST_F(PhMeshCopiesRender, AnEffectorTurnsAndSizesEachByItsOwnAxes) {
  const float degree = std::numbers::pi_v<float> / 180.0f;
  Stage stage;
  stage.copy(box(0.4f, 0.4f, 0.4f), {});
  stage.set(&S::layout, Layout::Circle);
  stage.set(&S::count, 5);
  stage.node->transform().setPosition({0.3f, 1.0f, 0.2f});
  stage.node->transform().setRotation(
      PhQuaternionf::fromEulerYXZ(PhVector3f(0.3f, 0.4f, 0.5f)));
  stage.node->transform().setScale({2.0f, 2.0f, 2.0f});
  auto data = std::make_shared<PhMeshCopyData>();
  data->scales = {{1.0f, 2.0f, 0.5f}};
  stage.copies->setData(data);
  const auto before = stage.placed();
  auto effector = stage.affect(Kind::Move);
  put(*effector, &E::offset, PhVector3f(0.0f, 0.0f, 0.0f));
  put(*effector, &E::rotation, PhVector3f(20.0f, 50.0f, -70.0f));
  put(*effector, &E::scale, PhVector3f(3.0f, 1.0f, 0.5f));
  const auto after = stage.placed();
  const PhQuaternionf turn = PhQuaternionf::fromEulerYXZ(
      PhVector3f(20.0f * degree, 50.0f * degree, -70.0f * degree));
  const PhVector3f size(2.0f * 3.0f, 4.0f, 0.5f);
  ASSERT_EQ(after.size(), 5u);
  for (int i = 0; i < 5; ++i) {
    EXPECT_LT(apart(placeOf(after[i]), placeOf(before[i])), 1e-4f);
    PhVector3f own[3];
    for (int axis = 0; axis < 3; ++axis)
      own[axis] = axisOf(before[i], axis) / axisOf(before[i], axis).norm();
    for (int axis = 0; axis < 3; ++axis) {
      PhVector3f unit(0.0f, 0.0f, 0.0f);
      unit[axis] = 1.0f;
      const PhVector3f way = turn * unit;
      const PhVector3f expected =
          (own[0] * way.x() + own[1] * way.y() + own[2] * way.z()) * size[axis];
      EXPECT_LT(apart(axisOf(after[i], axis), expected), 1e-3f)
          << i << " " << axis;
    }
  }
}

TEST_F(PhMeshCopiesRender, AnEffectorAtRandomGivesEachItsOwn) {
  Stage stage;
  row(stage, 500);
  const auto before = stage.placed();
  auto effector = stage.affect(Kind::Random);
  put(*effector, &E::offset, PhVector3f(0.0f, 2.0f, 0.0f));
  put(*effector, &E::scale, PhVector3f(1.5f, 1.5f, 1.5f));
  const auto after = stage.placed();
  ASSERT_EQ(after.size(), 500u);
  float least = 9.0f, most = -9.0f, small = 9.0f, large = 0.0f;
  for (size_t i = 0; i < after.size(); ++i) {
    const PhVector3f moved = placeOf(after[i]) - placeOf(before[i]);
    EXPECT_NEAR(moved.x(), 0.0f, 1e-3f);
    least = std::min(least, moved.y());
    most = std::max(most, moved.y());
    const float size = axisOf(after[i], 0).norm();
    EXPECT_NEAR(axisOf(after[i], 2).norm(), size, 1e-4f);
    small = std::min(small, size);
    large = std::max(large, size);
  }
  EXPECT_NEAR(least, -2.0f, 0.05f);
  EXPECT_NEAR(most, 2.0f, 0.05f);
  EXPECT_NEAR(small, 0.5f, 0.02f);
  EXPECT_NEAR(large, 1.5f, 0.02f);
  // Whenever it is looked at, and another with another seed.
  EXPECT_TRUE(same(stage.placed(5.0)[7], after[7]));
  put(*effector, &E::seed, 1);
  EXPECT_FALSE(same(stage.placed()[7], after[7]));
}

TEST_F(PhMeshCopiesRender, AnEffectorsNoiseMovesTheNearNearlyAlike) {
  Stage stage;
  row(stage, 400);
  auto effector = stage.affect(Kind::Noise);
  put(*effector, &E::offset, PhVector3f(0.0f, 1.0f, 0.0f));
  put(*effector, &E::size, 20.0f);
  const auto heights = [&](double time) {
    std::vector<float> all;
    for (const PhMeshCopy &copy : stage.placed(time))
      all.push_back(placeOf(copy).y());
    return all;
  };
  const auto first = heights(0.0);
  ASSERT_EQ(first.size(), 400u);
  float most = 0.0f;
  for (size_t i = 0; i < first.size(); ++i) {
    most = std::max(most, std::abs(first[i]));
    if (i > 0)
      EXPECT_LT(std::abs(first[i] - first[i - 1]), 0.2f) << i;
  }
  EXPECT_GT(most, 0.2f);
  EXPECT_LE(most, effector->effector().farthest());
  // As far apart as it is large they do not all stand where it is 0.
  put(*effector, &E::size, 1.0f);
  const auto apiece = heights(0.0);
  EXPECT_GT(*std::ranges::max_element(apiece) -
                *std::ranges::min_element(apiece),
            0.3f);

  // It goes on by the scene's time, the same at the same moment.
  EXPECT_TRUE(effector->hasLiveContent());
  EXPECT_NE(heights(3.0), apiece);
  EXPECT_EQ(heights(0.0), apiece);
  put(*effector, &E::speed, 0.0f);
  EXPECT_FALSE(effector->hasLiveContent());
  EXPECT_EQ(heights(3.0), apiece);
}

TEST_F(PhMeshCopiesRender, AnEffectorsWavesGoOutFromItOrAlongIt) {
  Stage stage;
  row(stage, 21);
  auto effector = stage.affect(Kind::Wave);
  put(*effector, &E::offset, PhVector3f(0.0f, 0.5f, 0.0f));
  put(*effector, &E::size, 7.0f);
  put(*effector, &E::speed, 0.25f);
  effector->node()->transform().setRotation(PhQuaternionf::fromEulerYXZ(
      PhVector3f(0.0f, std::numbers::pi_v<float> / 2.0f, 0.0f)));
  for (const bool rings : {true, false}) {
    put(*effector, &E::rings, rings);
    // An hour in, too.
    for (const double time : {0.0, 1.0, 3601.0}) {
      const auto copies = stage.placed(time);
      ASSERT_EQ(copies.size(), 21u);
      for (int i = 0; i < 21; ++i) {
        const double x = i - 10.0;
        const double far = rings ? std::abs(x) : x;
        const double wave = std::sin(2.0 * std::numbers::pi *
                                     (far / 7.0 - std::fmod(time * 0.25, 1.0)));
        EXPECT_NEAR(placeOf(copies[i]).y(), 0.5 * wave, 1e-3)
            << rings << " " << time << " " << i;
      }
    }
  }
}

TEST_F(PhMeshCopiesRender, AnEffectorThatAimsTurnsTheirFrontToIt) {
  for (const float mirror : {1.0f, -1.0f}) {
    Stage stage;
    row(stage, 5);
    stage.set(&S::randomRotation, PhVector3f(40.0f, 180.0f, 20.0f));
    stage.node->transform().setScale({mirror, 1.0f, 1.0f});
    const auto before = stage.placed();
    auto effector = stage.affect(Kind::Aim);
    const PhVector3f target(0.3f, 2.0f, -3.0f);
    effector->node()->transform().setPosition(target);
    const auto front = [&](const PhMeshCopy &copy) {
      const PhVector3f way = target - placeOf(copy);
      return axisOf(copy, 2).dot(way) / way.norm();
    };
    const auto full = stage.placed();
    ASSERT_EQ(full.size(), 5u);
    for (int i = 0; i < 5; ++i) {
      EXPECT_NEAR(front(full[i]), 1.0f, 1e-4f) << mirror << i;
      // Upright, as large as it was, and inside out only where it was.
      EXPECT_NEAR(axisOf(full[i], 0).y(), 0.0f, 1e-3f);
      EXPECT_GT(axisOf(full[i], 1).y(), 0.0f);
      EXPECT_NEAR(axisOf(full[i], 0).norm(), 1.0f, 1e-4f);
      EXPECT_NEAR(
          axisOf(full[i], 0).cross(axisOf(full[i], 1)).dot(axisOf(full[i], 2)),
          mirror, 1e-3f);
      EXPECT_LT(apart(placeOf(full[i]), placeOf(before[i])), 1e-5f);
    }
    // Half of the way there is as far from either end.
    put(*effector, &E::strength, 0.5f);
    const auto half = stage.placed();
    for (int i = 0; i < 5; ++i)
      for (int axis = 0; axis < 3; ++axis)
        EXPECT_NEAR(axisOf(half[i], axis).dot(axisOf(before[i], axis)),
                    axisOf(half[i], axis).dot(axisOf(full[i], axis)), 2e-3f);
    put(*effector, &E::strength, -1.0f);
    for (const PhMeshCopy &copy : stage.placed())
      EXPECT_NEAR(front(copy), -1.0f, 1e-4f);
  }
}

TEST_F(PhMeshCopiesRender, AnEffectorThatHidesShrinksThemToNothing) {
  Stage stage;
  row(stage, 9);
  const auto before = stage.placed();
  auto effector = stage.affect(Kind::Hide, Area::Sphere);
  effector->setRadius(1.5f);
  auto after = stage.placed();
  for (int i = 0; i < 9; ++i) {
    EXPECT_EQ(isShown(after[i]), std::abs(i - 4) > 1) << i;
    if (isShown(after[i]))
      EXPECT_TRUE(same(after[i], before[i]));
  }
  put(*effector, &E::strength, 0.25f);
  EXPECT_NEAR(axisOf(stage.placed()[4], 1).norm(), 0.75f, 1e-4f);
}

// The first moves them into the second's area; the other way round it finds
// none there.
TEST_F(PhMeshCopiesRender, EffectorsWorkInTheOrderOfTheTree) {
  Stage stage;
  row(stage, 3);
  auto lift = stage.affect(Kind::Move);
  put(*lift, &E::offset, PhVector3f(0.0f, 5.0f, 0.0f));
  auto hide = stage.affect(Kind::Hide, Area::Sphere);
  hide->node()->transform().setPosition({0.0f, 5.0f, 0.0f});
  hide->setRadius(0.5f);
  EXPECT_FALSE(isShown(stage.placed()[1]));
  EXPECT_TRUE(isShown(stage.placed()[0]));
  hide->node()->moveTo(*stage.scene.rootNode(), 0);
  EXPECT_TRUE(isShown(stage.placed()[1]));
}

TEST_F(PhMeshCopiesRender, EffectorsWorkOnThoseOfTheirGroup) {
  Stage stage;
  row(stage, 1);
  auto effector = stage.affect(Kind::Move);
  const auto height = [&] { return placeOf(stage.placed()[0]).y(); };
  EXPECT_NEAR(height(), 1.0f, 1e-5f);
  effector->setGroup(2);
  EXPECT_NEAR(height(), 1.0f, 1e-5f);
  stage.copies->setEffectorMask(~2u);
  EXPECT_NEAR(height(), 0.0f, 1e-5f);
  stage.copies->setEffectorMask(0);
  EXPECT_NEAR(height(), 0.0f, 1e-5f);
  stage.copies->setEffectorMask(2);
  EXPECT_NEAR(height(), 1.0f, 1e-5f);
  effector->setEnabled(false);
  EXPECT_NEAR(height(), 0.0f, 1e-5f);
  effector->setEnabled(true);
  effector->node()->setActive(false);
  EXPECT_NEAR(height(), 0.0f, 1e-5f);
  effector->node()->setActive(true);
  EXPECT_NEAR(height(), 1.0f, 1e-5f);

  // No more than there is room for.
  for (size_t i = 0; i < PhMeshCopies::MaxEffectors + 5; ++i)
    stage.affect(Kind::Move)->setGroup(2);
  EXPECT_NEAR(height(), float(PhMeshCopies::MaxEffectors), 1e-3f);
}

TEST_F(PhMeshCopiesRender, AnEffectorThatIsNowhereLeavesThemBe) {
  Stage stage;
  row(stage, 3);
  const auto before = stage.placed();
  auto effector = stage.affect(Kind::Move);
  const auto untouched = [&] {
    const auto after = stage.placed();
    return after.size() == 3 && same(after[0], before[0]) &&
           same(after[1], before[1]) && same(after[2], before[2]);
  };
  EXPECT_FALSE(untouched());
  const float none = std::numeric_limits<float>::quiet_NaN();
  put(*effector, &E::strength, none);
  EXPECT_TRUE(untouched());
  put(*effector, &E::strength, 0.0f);
  EXPECT_TRUE(untouched());
  put(*effector, &E::strength, 1.0f);
  put(*effector, &E::area, Area::Sphere);
  EXPECT_FALSE(untouched());
  effector->setRadius(none);
  EXPECT_TRUE(untouched());
  effector->setRadius(2.0f);
  EXPECT_FALSE(untouched());
  effector->node()->transform().setScale({1.0f, 0.0f, 1.0f});
  EXPECT_TRUE(untouched());
}

TEST_F(PhMeshCopiesRender, AnEffectorGivesItsColour) {
  Stage stage;
  row(stage, 1);
  stage.set(&S::tint, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  auto effector = stage.affect(Kind::Move);
  put(*effector, &E::color, PhColor(0.0f, 0.5f, 1.0f, 0.5f));
  EXPECT_NEAR(stage.placed()[0].color[0], 1.0f, 1e-5f);
  put(*effector, &E::colorAmount, 0.5f);
  const PhMeshCopy half = stage.placed()[0];
  EXPECT_NEAR(half.color[0], 0.5f, 1e-4f);
  EXPECT_NEAR(half.color[1], 0.5f * std::pow(0.5f, 2.2f), 1e-4f);
  EXPECT_NEAR(half.color[2], 0.5f, 1e-4f);
  EXPECT_NEAR(half.color[3], 0.75f, 1e-4f);
}

TEST_F(PhMeshCopiesRender, EffectorsWorkOnThoseOnASurfaceAndOnACloud) {
  Stage stage;
  stage.copy(box(0.1f, 0.1f, 0.1f), {});
  auto *ground =
      stage.show(box(2.0f, 1.0f, 2.0f), pbr({0.5f, 0.5f, 0.5f, 1.0f}));
  auto *cloud = stage.cloud(std::vector<PhPointCloud::Point>(20));
  stage.set(&S::count, 50);
  auto effector = stage.affect(Kind::Move);
  for (auto [layout, source, count] :
       {std::tuple(Layout::Surface, ground, 50u),
        std::tuple(Layout::Points, cloud, 20u)}) {
    stage.set(&S::layout, layout);
    stage.copies->setSource(PhRef<PhNode3d>(source));
    put(*effector, &E::strength, 0.0f);
    const auto before = stage.placed();
    put(*effector, &E::strength, 1.0f);
    const auto after = stage.placed();
    ASSERT_EQ(before.size(), count);
    ASSERT_EQ(after.size(), count);
    for (size_t i = 0; i < after.size(); ++i)
      EXPECT_LT(apart(placeOf(after[i]),
                      placeOf(before[i]) + PhVector3f(0.0f, 1.0f, 0.0f)),
                1e-4f);
  }
}

// A sun's shadows reach as far as these say.
TEST_F(PhMeshCopiesRender, TheBoundsHoldWhatEffectorsMakeOfThem) {
  Stage stage;
  const PhVector3f size(0.2f, 0.9f, 0.4f);
  stage.copy(box(size.x(), size.y(), size.z()), {});
  stage.set(&S::gridCount, PhVector3i(6, 2, 6));
  // With the node's scale their axes are askew.
  stage.set(&S::randomRotation, PhVector3f(180.0f, 180.0f, 180.0f));
  stage.node->transform().setPosition({1.0f, 2.0f, 0.0f});
  stage.node->transform().setScale({0.5f, 2.0f, 1.0f});
  auto *ground =
      stage.show(box(2.0f, 1.0f, 2.0f), pbr({0.5f, 0.5f, 0.5f, 1.0f}));
  stage.copies->setSource(PhRef<PhNode3d>(ground));
  std::vector<std::shared_ptr<PhCopyEffectorComponent3d>> effectors;
  for (const Kind kind :
       {Kind::Move, Kind::Random, Kind::Noise, Kind::Wave, Kind::Aim}) {
    effectors.push_back(stage.affect(kind));
    put(*effectors.back(), &E::offset, PhVector3f(0.5f, 1.0f, -0.7f));
    put(*effectors.back(), &E::rotation, PhVector3f(30.0f, 60.0f, 90.0f));
    put(*effectors.back(), &E::scale, PhVector3f(1.5f, 0.5f, 2.0f));
  }
  for (const Layout layout : {Layout::Grid, Layout::Surface}) {
    stage.set(&S::layout, layout);
    const auto copies = stage.placed(0.3);
    const PhAABB bounds = stage.copies->worldBounds();
    ASSERT_TRUE(bounds.isValid());
    ASSERT_FALSE(copies.empty());
    for (const PhMeshCopy &copy : copies)
      for (int corner = 0; corner < 8; ++corner) {
        PhVector3f at = placeOf(copy);
        for (int axis = 0; axis < 3; ++axis)
          at = at + axisOf(copy, axis) *
                        (size[axis] * (corner >> axis & 1 ? 0.5f : -0.5f));
        for (int axis = 0; axis < 3; ++axis) {
          ASSERT_GE(at[axis], bounds.min[axis] - 1e-4f);
          ASSERT_LE(at[axis], bounds.max[axis] + 1e-4f);
        }
      }
  }
}

TEST_F(PhMeshCopiesRender, WhatAnEffectorMovedIsDrawnAndShadedThere) {
  Stage nodes(false), copied(false);
  const auto mesh = box(0.7f, 0.7f, 0.7f);
  for (int x = 0; x < 3; ++x)
    nodes.show(mesh, pbr({1.0f, 1.0f, 1.0f, 1.0f}))
        ->transform()
        .setPosition({float(x) * 1.5f - 1.5f, 3.0f, 0.0f});
  copied.copy(mesh, {pbr({1.0f, 1.0f, 1.0f, 1.0f})});
  copied.set(&S::gridCount, PhVector3i(3, 1, 1));
  auto effector = copied.affect(Kind::Move);
  put(*effector, &E::offset, PhVector3f(0.0f, 3.0f, 0.0f));
  const PhImage expected = nodes.render(), drawn = copied.render();
  // The shadow map is a little coarser: it holds all they could be moved to.
  const int count = differing(expected, drawn, 24);
  EXPECT_GE(count, 0);
  EXPECT_LE(count, 250);
  EXPECT_GT(differing(expected, Stage(false).render(), 24), 1500);
}

TEST_F(PhMeshCopiesRender, HeldStillEffectorsAreNotWorkedOutAgain) {
  Stage stage;
  row(stage, 3);
  auto effector = stage.affect(Kind::Wave);
  put(*effector, &E::speed, 0.0f);
  stage.placed(0.0);
  const uint64_t before = stage.copies->depthSignature();
  stage.placed(1.0);
  EXPECT_EQ(stage.copies->depthSignature(), before);
  put(*effector, &E::speed, 0.3f);
  stage.placed(2.0);
  const uint64_t moving = stage.copies->depthSignature();
  EXPECT_NE(moving, before);
  stage.placed(3.0);
  EXPECT_NE(stage.copies->depthSignature(), moving);
}

// ── Along a spline ───────────────────────────────────────────────────────────

TEST_F(PhMeshCopiesRender, AlongASplineTheyFollowItAndNotTheirNode) {
  Stage stage;
  stage.copy(box(0.5f, 0.5f, 0.5f), {});
  stage.set(&S::layout, Layout::Spline);
  stage.set(&S::count, 3);
  EXPECT_TRUE(stage.placed().empty());
  PhNode3d *line = stage.add("Spline");
  stage.copies->setSource(PhRef<PhNode3d>(line));
  EXPECT_TRUE(stage.placed().empty());
  EXPECT_EQ(stage.copies->status().severity, PhSeverity::Warning);
  line->addComponent(std::make_shared<PhSplineComponent3d>());
  PhNode3d *last = nullptr;
  for (const PhVector3f &at :
       {PhVector3f(0.0f, 0.0f, 0.0f), PhVector3f(4.0f, 0.0f, 0.0f)}) {
    last = line->createChild("Point");
    last->transform().setPosition(at);
    last->addComponent(std::make_shared<PhSplinePointComponent3d>());
  }
  auto &frame = stage.node->transform();
  frame.setPosition({50.0f, 0.0f, 0.0f});
  frame.setScale({1.0f, 3.0f, 1.0f});
  auto copies = stage.placed();
  ASSERT_EQ(copies.size(), 3u);
  for (int i = 0; i < 3; ++i) {
    EXPECT_LT(apart(placeOf(copies[i]), {2.0f * i, 0.0f, 0.0f}), 1e-3f) << i;
    EXPECT_LT(apart(axisOf(copies[i], 1), {0.0f, 3.0f, 0.0f}), 1e-3f) << i;
    EXPECT_LT(apart(axisOf(copies[i], 2), {1.0f, 0.0f, 0.0f}), 1e-3f) << i;
  }
  const PhAABB bounds = stage.copies->worldBounds();
  EXPECT_LT(apart(bounds.min, {-0.25f, -0.75f, -0.25f}), 1e-3f);
  EXPECT_LT(apart(bounds.max, {4.25f, 0.75f, 0.25f}), 1e-3f);

  // Nothing is done again for a node that only moves.
  const uint64_t before = stage.copies->depthSignature();
  frame.setPosition({60.0f, 0.0f, 0.0f});
  stage.placed();
  EXPECT_EQ(stage.copies->depthSignature(), before);
  last->transform().setPosition({8.0f, 0.0f, 0.0f});
  EXPECT_LT(apart(placeOf(stage.placed()[1]), {4.0f, 0.0f, 0.0f}), 1e-3f);

  // An effector works on them there.
  auto effector = stage.affect(Kind::Move, Area::Sphere);
  effector->node()->transform().setPosition({8.0f, 0.0f, 0.0f});
  effector->setRadius(1.0f);
  copies = stage.placed();
  EXPECT_LT(apart(placeOf(copies[1]), {4.0f, 0.0f, 0.0f}), 1e-3f);
  EXPECT_LT(apart(placeOf(copies[2]), {8.0f, 1.0f, 0.0f}), 1e-3f);
}

// ── By a sound ───────────────────────────────────────────────────────────────

namespace {

class Sine : public PhAudioSource {
public:
  Sine(double hertz, float level) : _hertz(hertz), _level(level) {}
  int read(float *output, int frames, int channels) override {
    for (int f = 0; f < frames; ++f, ++_frame)
      for (int c = 0; c < channels; ++c)
        output[f * channels + c] =
            _level *
            static_cast<float>(std::sin(2.0 * std::numbers::pi * _hertz *
                                        static_cast<double>(_frame) / rate));
    return frames;
  }
  double rate = 48000.0;

private:
  double _hertz;
  float _level;
  int64_t _frame = 0;
};

// A mix that goes on only as it is told to, and a sine in it.
struct Playing {
  PhAudioServer *server;
  PhNullAudioDevice *device = nullptr;
  Sine sine;

  Playing(double hertz, float level)
      : server(PhEngine::instance().findSubsystem<PhAudioServer>()),
        sine(hertz, level) {
    server->registerBackend(std::make_shared<PhNullAudioBackend>());
    server->setOutputDeviceId(
        PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
    device = static_cast<PhNullAudioDevice *>(server->outputDevice());
    sine.rate = server->sampleRate();
    server->addSource(&sine);
  }
  ~Playing() { server->removeSource(&sine); }
  std::vector<PhMeshCopy> heard(Stage &stage) {
    stage.placed(); // it listens from here on
    for (int i = 0; i < 10; ++i) {
      device->pump(2048);
      stage.scene.advanceContent(0.0);
    }
    return stage.placed();
  }
};

using Hearing = PhCopyEffectorHearing;

// Eight bands, an octave each, from 100 Hz up; -46 dB to 4 is 0 to 1.
void octaves(PhCopyEffectorComponent3d &effector) {
  effector.hear(&Hearing::bands, 8, "bands");
  effector.hear(&Hearing::lowest, 100.0f, "lowest");
  effector.hear(&Hearing::highest, 25600.0f, "highest");
  effector.hear(&Hearing::quietest, -46.0f, "quietest");
  effector.hear(&Hearing::loudest, 4.0f, "loudest");
}

} // namespace

TEST_F(PhMeshCopiesRender, ASoundMovesEachAsLoudAsItsBand) {
  // In the middle of the fourth octave, at -6 dB: 0.8 of the way.
  Playing playing(100.0 * std::pow(2.0, 3.5), 0.5f);
  ASSERT_NE(playing.device, nullptr);
  Stage stage;
  row(stage, 21);
  auto effector = stage.affect(Kind::Sound);
  octaves(*effector);
  put(*effector, &E::offset, PhVector3f(0.0f, 1.0f, 0.0f));
  put(*effector, &E::size, 7.0f);
  // Another beside it, with half as many bands: each finds its own.
  auto beside = stage.affect(Kind::Sound);
  octaves(*beside);
  beside->hear(&Hearing::bands, 4, "bands");
  put(*beside, &E::offset, PhVector3f(0.0f, 0.0f, 1.0f));
  EXPECT_TRUE(effector->hasLiveContent());

  auto copies = playing.heard(stage);
  ASSERT_EQ(copies.size(), 21u);
  EXPECT_EQ(effector->status().severity, PhSeverity::Ok);
  ASSERT_EQ(effector->levels().size(), 8u);
  for (int i = 0; i < 21; ++i) {
    EXPECT_NEAR(placeOf(copies[i]).y(), i % 8 == 3 ? 0.8f : 0.0f, 0.03f) << i;
    EXPECT_NEAR(placeOf(copies[i]).z(), i % 4 == 1 ? 0.8f : 0.0f, 0.03f) << i;
  }
  beside->setEnabled(false);

  // From its middle out, or along its front, turned to +X here.
  effector->node()->transform().setRotation(PhQuaternionf::fromEulerYXZ(
      PhVector3f(0.0f, std::numbers::pi_v<float> / 2.0f, 0.0f)));
  for (const auto along :
       {PhCopyEffectorAlong::Distance, PhCopyEffectorAlong::Direction}) {
    put(*effector, &E::along, along);
    copies = playing.heard(stage);
    for (int i = 0; i < 21; ++i) {
      const int x = i - 10;
      const bool isThere =
          x == 3 || (x == -3 && along == PhCopyEffectorAlong::Distance);
      EXPECT_NEAR(placeOf(copies[i]).y(), isThere ? 0.8f : 0.0f, 0.03f)
          << int(along) << " " << x;
    }
  }
  // Within its bounds.
  EXPECT_LE(effector->effector().farthest(), 1.0f);

  // It goes down again once there is nothing.
  playing.sine = Sine(1000.0, 0.0f);
  effector->hear(&Hearing::falls, 1000.0f, "falls");
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (effector->levels()[3] > 0.0f) {
    playing.heard(stage);
    ASSERT_LT(std::chrono::steady_clock::now(), end);
  }
  EXPECT_NEAR(placeOf(stage.placed()[13]).y(), 0.0f, 1e-5f);
}

TEST_F(PhMeshCopiesRender, ASoundsWaveMovesThemToAndFro) {
  Playing playing(100.0, 0.5f);
  Stage stage;
  row(stage, 64);
  auto effector = stage.affect(Kind::Sound);
  effector->hear(&Hearing::sound, PhCopyEffectorSound::Wave, "sound");
  effector->hear(&Hearing::bands, 64, "bands");
  effector->hear(&Hearing::seconds, 0.02f, "seconds"); // two of its waves
  put(*effector, &E::offset, PhVector3f(0.0f, 1.0f, 0.0f));
  const auto copies = playing.heard(stage);
  ASSERT_EQ(copies.size(), 64u);
  for (int i = 0; i < 64; ++i) {
    const double at = (i + 0.5) / 64.0 * 2.0;
    EXPECT_NEAR(placeOf(copies[i]).y(),
                0.5 * std::sin(2.0 * std::numbers::pi * at), 0.06)
        << i;
  }

  // Which bus it is, and whether there is one.
  effector->hear(&Hearing::bus, std::string("Nowhere"), "bus");
  stage.placed();
  EXPECT_EQ(effector->status().severity, PhSeverity::Warning);
  effector->hear(&Hearing::bus, std::string(), "bus");
  EXPECT_NEAR(placeOf(stage.placed()[8]).y(), 0.0f, 1e-5f);
  EXPECT_EQ(effector->status().severity, PhSeverity::Info);
  EXPECT_FALSE(effector->hasLiveContent());
  put(*effector, &E::kind, Kind::Move);
  EXPECT_NEAR(placeOf(stage.placed()[8]).y(), 1.0f, 1e-5f);
  EXPECT_TRUE(effector->levels().empty());
}

// ── By a picture ─────────────────────────────────────────────────────────────

namespace {

std::shared_ptr<PhImage>
pixels(int width, int height,
       const std::vector<std::array<uint8_t, 4>> &colors) {
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  std::memcpy(image->data(), colors.data(), colors.size() * 4);
  return image;
}

std::shared_ptr<PhImageTextureResource>
picture(int width, int height,
        const std::vector<std::array<uint8_t, 4>> &colors) {
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(pixels(width, height, colors));
  return texture;
}

float asLight(int value) { return std::pow(float(value) / 255.0f, 2.2f); }

} // namespace

TEST_F(PhMeshCopiesRender, APictureMovesEachAsBrightAsItIsThere) {
  Stage stage;
  row(stage, 6);
  auto effector = stage.affect(Kind::Picture);
  put(*effector, &E::offset, PhVector3f(0.0f, 1.0f, 0.0f));
  put(*effector, &E::pictureSize, PhVector2f(4.0f, 1.0f));
  const auto before = stage.placed();
  EXPECT_EQ(effector->status().severity, PhSeverity::Info);
  for (const PhMeshCopy &copy : before)
    EXPECT_NEAR(placeOf(copy).y(), 0.0f, 1e-6f);

  // The way round a quad shows it that faces as the effector does; a copy
  // stands in the middle of each pixel, and one past it on either side.
  const auto quad = PhPrimitiveMesh3d::makeQuadGeometry(4.0f, 1.0f);
  for (const auto &corner : quad->vertices())
    ASSERT_EQ(corner.texCoord[0], corner.position[0] < 0.0f ? 1.0f : 0.0f);
  effector->setPicture(
      PhRef<PhTextureResource>(picture(4, 1,
                                       {{0, 0, 0, 255},
                                        {128, 128, 128, 255},
                                        {255, 255, 255, 255}, //
                                        {255, 0, 0, 128}})));
  put(*effector, &E::colorAmount, 1.0f);
  put(*effector, &E::color, PhColor(1.0f, 1.0f, 0.5f, 1.0f));
  auto copies = stage.placed();
  EXPECT_EQ(effector->status().severity, PhSeverity::Ok);
  ASSERT_EQ(copies.size(), 6u);
  const float red = std::pow(0.2126f, 1.0f / 2.2f) * 128.0f / 255.0f;
  const float heights[] = {0.0f, red, 1.0f, 128.0f / 255.0f, 0.0f, 0.0f};
  for (int i = 0; i < 6; ++i)
    EXPECT_NEAR(placeOf(copies[i]).y(), heights[i], 2e-3f) << i;
  // In its colours, as much as is there of them.
  EXPECT_NEAR(copies[0].color[0], 1.0f, 1e-5f);
  EXPECT_NEAR(copies[4].color[0], 0.0f, 1e-3f);
  EXPECT_NEAR(copies[3].color[0], asLight(128), 2e-3f);
  EXPECT_NEAR(copies[3].color[2], asLight(128) * std::pow(0.5f, 2.2f), 2e-3f);
  EXPECT_NEAR(copies[1].color[0], 1.0f, 2e-3f);
  EXPECT_NEAR(copies[1].color[1], 127.0f / 255.0f, 3e-3f);

  // On its very edge there is nothing of the other side's.
  row(stage, 5);
  copies = stage.placed();
  EXPECT_NEAR(placeOf(copies[0]).y(), red, 2e-3f);
  EXPECT_NEAR(placeOf(copies[4]).y(), 0.0f, 2e-3f);

  // Upright.
  put(*effector, &E::pictureSize, PhVector2f(100.0f, 2.0f));
  effector->setPicture(PhRef<PhTextureResource>(
      picture(1, 2, {{255, 255, 255, 255}, {0, 0, 0, 255}})));
  stage.node->transform().setPosition({0.0f, 0.5f, 0.0f});
  EXPECT_NEAR(placeOf(stage.placed()[0]).y(), 1.5f, 2e-3f);
  stage.node->transform().setPosition({0.0f, -0.5f, 0.0f});
  EXPECT_NEAR(placeOf(stage.placed()[0]).y(), -0.5f, 2e-3f);
  // Laid on the floor its upper edge is the far one, seen from above.
  effector->node()->transform().setRotation(PhQuaternionf::fromEulerYXZ(
      PhVector3f(-std::numbers::pi_v<float> / 2.0f, 0.0f, 0.0f)));
  put(*effector, &E::offset, PhVector3f(0.0f, 0.0f, 1.0f));
  stage.node->transform().setPosition({0.0f, 0.0f, -0.5f});
  EXPECT_NEAR(placeOf(stage.placed()[0]).y(), 1.0f, 2e-3f);
  stage.node->transform().setPosition({0.0f, 0.0f, 0.5f});
  EXPECT_NEAR(placeOf(stage.placed()[0]).y(), 0.0f, 2e-3f);
}

TEST_F(PhMeshCopiesRender, APictureThatChangesMovesThemAgain) {
  Stage stage;
  row(stage, 3);
  auto live = std::make_shared<PhImageTextureResource>();
  auto effector = stage.affect(Kind::Picture);
  put(*effector, &E::pictureSize, PhVector2f(100.0f, 100.0f));
  effector->setPicture(PhRef<PhTextureResource>(live));
  for (const int value : {255, 0, 51, 204}) {
    const auto grey = static_cast<uint8_t>(value);
    live->pushImage(pixels(1, 1, {{grey, grey, grey, 255}}));
    EXPECT_NEAR(placeOf(stage.placed()[1]).y(), float(value) / 255.0f, 3e-3f);
  }
  EXPECT_TRUE(effector->hasLiveContent());
  effector->setPicture(PhRef<PhTextureResource>(picture(1, 1, {{9, 9, 9, 9}})));
  EXPECT_FALSE(effector->hasLiveContent());
}

// Whatever they stand on: white all over it does what Move does.
TEST_F(PhMeshCopiesRender, APictureWorksOnEverySource) {
  const auto white = picture(1, 1, {{255, 255, 255, 255}});
  for (const Layout layout :
       {Layout::Grid, Layout::Surface, Layout::Points, Layout::Particles}) {
    std::vector<PhMeshCopy> all[2];
    for (const bool looks : {false, true}) {
      Stage stage;
      stage.copy(box(0.1f, 0.1f, 0.1f), {});
      if (layout == Layout::Particles)
        emit(stage, rising())->seek(1.7);
      stage.set(&S::layout, layout);
      stage.set(&S::count, 100);
      if (layout == Layout::Surface)
        stage.copies->setSource(PhRef<PhNode3d>(
            stage.show(box(2.0f, 1.0f, 2.0f), pbr({1.0f, 1.0f, 1.0f, 1.0f}))));
      if (layout == Layout::Points)
        stage.copies->setSource(PhRef<PhNode3d>(
            stage.cloud({{{1.0f, 0.0f, 0.0f}, PhColor::White, 0.0f},
                         {{2.0f, 0.0f, 0.0f}, PhColor::White, 0.0f}})));
      auto effector = stage.affect(looks ? Kind::Picture : Kind::Move);
      put(*effector, &E::pictureSize, PhVector2f(100.0f, 100.0f));
      put(*effector, &E::offset, PhVector3f(0.5f, 2.0f, 0.0f));
      put(*effector, &E::rotation, PhVector3f(10.0f, 40.0f, 0.0f));
      put(*effector, &E::scale, PhVector3f(2.0f, 1.0f, 0.5f));
      effector->setPicture(PhRef<PhTextureResource>(white));
      all[looks ? 1 : 0] = stage.placed();
    }
    ASSERT_FALSE(all[0].empty()) << int(layout);
    ASSERT_EQ(all[0].size(), all[1].size()) << int(layout);
    for (size_t i = 0; i < all[0].size(); ++i)
      for (int n = 0; n < 12; ++n)
        ASSERT_NEAR(all[0][i].rows[n], all[1][i].rows[n], 1e-4f)
            << int(layout) << " " << i;
  }
}

TEST_F(PhMeshCopiesRender, OnlySoManyPicturesWorkAndItSaysSo) {
  Stage stage;
  row(stage, 1);
  std::shared_ptr<PhCopyEffectorComponent3d> last;
  // Each a brightness of its own: none looks at another's.
  for (const uint8_t value : {51, 102, 153, 204, 255}) {
    last = stage.affect(Kind::Picture);
    put(*last, &E::pictureSize, PhVector2f(100.0f, 100.0f));
    last->setPicture(
        PhRef<PhTextureResource>(picture(1, 1, {{value, value, value, 255}})));
  }
  EXPECT_NEAR(placeOf(stage.placed()[0]).y(), 2.0f, 5e-3f);
  EXPECT_EQ(stage.copies->status().severity, PhSeverity::Warning);
  last->setEnabled(false);
  EXPECT_NEAR(placeOf(stage.placed()[0]).y(), 2.0f, 5e-3f);
  EXPECT_EQ(stage.copies->status().severity, PhSeverity::Ok);
}

// ── What was done before ─────────────────────────────────────────────────────

TEST_F(PhMeshCopiesRender, QuantisedTheyStandOnSteps) {
  Stage stage;
  row(stage, 40);
  stage.set(&S::spacing, PhVector3f(0.13f, 1.0f, 1.0f));
  auto noise = stage.affect(Kind::Random);
  put(*noise, &E::offset, PhVector3f(0.0f, 2.0f, 2.0f));
  put(*noise, &E::rotation, PhVector3f(0.0f, 170.0f, 0.0f));
  put(*noise, &E::scale, PhVector3f(1.8f, 1.8f, 1.8f));
  const auto before = stage.placed();
  auto effector = stage.affect(Kind::Quantise);
  put(*effector, &E::moveStep, PhVector3f(0.5f, 0.0f, 0.25f));
  put(*effector, &E::turnStep, PhVector3f(0.0f, 45.0f, 0.0f));
  put(*effector, &E::sizeStep, 0.5f);
  const auto after = stage.placed();
  const auto isOn = [](float x, float step) {
    return std::abs(x / step - std::round(x / step)) < 1e-3f;
  };
  int gone = 0;
  for (size_t i = 0; i < after.size(); ++i) {
    const float size = axisOf(before[i], 0).norm();
    if (!isShown(after[i])) {
      EXPECT_LT(size, 0.2501f) << i;
      ++gone;
      continue;
    }
    const PhVector3f at = placeOf(after[i]), was = placeOf(before[i]);
    EXPECT_TRUE(isOn(at.x(), 0.5f) && isOn(at.z(), 0.25f)) << i;
    EXPECT_NEAR(at.y(), was.y(), 1e-4f);
    EXPECT_LE(std::abs(at.x() - was.x()), 0.2501f);
    EXPECT_NEAR(axisOf(after[i], 0).norm(), std::round(size / 0.5f) * 0.5f,
                1e-3f);
    const auto turn = [](const PhMeshCopy &copy) {
      const PhVector3f front = axisOf(copy, 2);
      return std::atan2(front.x(), front.z()) * 180.0f /
             std::numbers::pi_v<float>;
    };
    EXPECT_TRUE(isOn(turn(after[i]), 45.0f)) << i << " " << turn(after[i]);
    const float way = std::remainder(turn(after[i]) - turn(before[i]), 360.0f);
    EXPECT_LE(std::abs(way), 22.51f) << i;
  }
  EXPECT_LT(gone, 20);

  // By the effector's own axes, and as much of the way as it is strong.
  noise->setEnabled(false);
  put(*effector, &E::sizeStep, 0.0f);
  put(*effector, &E::turnStep, PhVector3f(0.0f, 0.0f, 0.0f));
  put(*effector, &E::moveStep, PhVector3f(1.0f, 0.0f, 0.0f));
  effector->node()->transform().setPosition({0.4f, 0.0f, 0.0f});
  for (const PhMeshCopy &copy : stage.placed())
    EXPECT_TRUE(isOn(placeOf(copy).x() - 0.4f, 1.0f));
  stage.set(&S::gridCount, PhVector3i(1, 1, 1));
  put(*effector, &E::strength, 0.25f);
  EXPECT_NEAR(placeOf(stage.placed()[0]).x(), 0.1f, 1e-4f);
}

namespace {

// Where something at rest at 0 is `t` after it is drawn to 1.
double swung(double strength, double damping, double t) {
  const double w = std::sqrt(strength), a = damping * w;
  if (damping >= 1.0)
    return 1.0 - std::exp(-w * t) * (1.0 + w * t);
  const double wd = w * std::sqrt(1.0 - damping * damping);
  return 1.0 -
         std::exp(-a * t) * (std::cos(wd * t) + a / wd * std::sin(wd * t));
}

} // namespace

TEST_F(PhMeshCopiesRender, OnSpringsTheyGoAfterWhereTheyShouldBe) {
  for (const float damping : {0.2f, 1.0f, 0.0f}) {
    Stage stage;
    row(stage, 3);
    auto push = stage.affect(Kind::Move);
    put(*push, &E::offset, PhVector3f(0.0f, 0.0f, 0.0f));
    auto spring = stage.affect(Kind::Spring);
    put(*spring, &E::springStrength, 50.0f);
    put(*spring, &E::springDamping, damping);
    // They begin where they are.
    EXPECT_NEAR(placeOf(stage.placed(1.0)[1]).y(), 0.0f, 1e-6f);
    EXPECT_NEAR(placeOf(stage.placed(1.5)[1]).y(), 0.0f, 1e-6f);
    EXPECT_FALSE(stage.copies->hasLiveContent());
    // All at once: a thousandth of a second is no way at all.
    put(*push, &E::offset, PhVector3f(0.0f, 1.0f, 0.0f));
    put(*push, &E::scale, PhVector3f(2.0f, 2.0f, 2.0f));
    put(*push, &E::rotation, PhVector3f(0.0f, 60.0f, 0.0f));
    EXPECT_NEAR(placeOf(stage.placed(1.501)[1]).y(), 0.0f, 1e-3f);
    EXPECT_TRUE(stage.copies->hasLiveContent());
    double time = 1.501;
    // However the time is cut up.
    for (const double step : {0.02, 0.05, 0.001, 0.3, 0.1, 0.033}) {
      time += step;
      const auto copies = stage.placed(time);
      const double at = swung(50.0, damping, time - 1.5005);
      EXPECT_NEAR(placeOf(copies[1]).y(), at, 6e-3) << damping << " " << time;
      EXPECT_NEAR(axisOf(copies[1], 0).norm(), 1.0 + at, 1e-2);
      const PhVector3f front = axisOf(copies[1], 2);
      EXPECT_NEAR(std::atan2(front.x(), front.z()), at * std::numbers::pi / 3.0,
                  1e-2);
      // Looked at again it is where it was.
      EXPECT_TRUE(same(stage.placed(time)[1], copies[1]));
      const PhAABB bounds = stage.copies->worldBounds();
      EXPECT_LE(bounds.min.y(), placeOf(copies[1]).y());
      EXPECT_GE(bounds.max.y(), placeOf(copies[1]).y());
    }
    // At rest it is left alone.
    if (damping > 0.0f) {
      for (int i = 0; i < 40; ++i)
        stage.placed(time += 0.5);
      EXPECT_FALSE(stage.copies->hasLiveContent());
      EXPECT_NEAR(placeOf(stage.placed(time)[1]).y(), 1.0f, 1e-3f);
    } else {
      stage.placed(time += 100.0);
      EXPECT_TRUE(stage.copies->hasLiveContent());
    }
    // Back in time it begins anew.
    EXPECT_NEAR(placeOf(stage.placed(0.0)[1]).y(), 1.0f, 1e-5f);
  }
}

// Behind the node, too, and as far whatever the frame rate.
TEST_F(PhMeshCopiesRender, SpringsTrailAlikeAtEveryFrameRate) {
  std::vector<float> places;
  for (const int rate : {24, 60, 240}) {
    Stage stage;
    row(stage, 1);
    auto spring = stage.affect(Kind::Spring);
    put(*spring, &E::springDamping, 0.5f);
    float at = 0.0f;
    for (int i = 0; i <= rate; ++i) {
      const float x = 3.0f * float(i) / float(rate);
      stage.node->transform().setPosition({x, 0.0f, 0.0f});
      at = placeOf(stage.placed(double(i) / rate)[0]).x();
    }
    places.push_back(at);
  }
  // Two damping over the root of the strength, times 3 m/s.
  EXPECT_NEAR(places[0], 3.0f - 3.0f / std::sqrt(60.0f), 0.05f);
  EXPECT_NEAR(places[1], places[0], 2e-3f);
  EXPECT_NEAR(places[2], places[0], 2e-3f);
}

TEST_F(PhMeshCopiesRender, AParticleTakesNothingOverFromTheLastInItsSlot) {
  Stage stage;
  auto settings = rising();
  settings.maxParticles = 20; // a slot goes to another at once
  settings.speed = {0.0f, 0.0f};
  auto emitter = emit(stage, settings);
  stage.copy(box(0.1f, 0.1f, 0.1f), {});
  auto spring = stage.affect(Kind::Spring);
  put(*spring, &E::springStrength, 5.0f);
  // They stand still, so on springs each is where it is without them.
  for (int i = 0; i < 60; ++i) {
    emitter->seek(0.5 + i / 60.0);
    const auto on = stage.placed(i / 60.0);
    ASSERT_FALSE(on.empty());
    std::vector<PhVector3f> all;
    for (const PhMeshCopy &copy : on)
      all.push_back(placeOf(copy));
    if (i % 10 != 9)
      continue;
    spring->setEnabled(false);
    const auto off = stage.placed(i / 60.0);
    spring->setEnabled(true);
    ASSERT_EQ(off.size(), all.size());
    for (size_t n = 0; n < off.size(); ++n)
      EXPECT_LT(apart(placeOf(off[n]), all[n]), 1e-3f) << i << " " << n;
  }
}

TEST_F(PhMeshCopiesRender, SmoothedEachIsMoreLikeThoseNextToIt) {
  Stage stage;
  stage.copy(box(0.1f, 0.1f, 0.1f), {});
  stage.set(&S::gridCount, PhVector3i(10, 1, 30));
  stage.set(&S::spacing, PhVector3f(1.0f, 1.0f, 1.0f));
  const auto rest = stage.placed();
  auto random = stage.affect(Kind::Random);
  put(*random, &E::offset, PhVector3f(0.3f, 1.0f, 0.0f));
  put(*random, &E::rotation, PhVector3f(0.0f, 60.0f, 0.0f));
  put(*random, &E::scale, PhVector3f(1.5f, 1.5f, 1.5f));
  const auto rough = stage.placed();
  auto smooth = stage.affect(Kind::Smooth);
  put(*smooth, &E::neighbors, 3);
  const auto even = stage.placed();
  ASSERT_EQ(even.size(), 300u);
  const auto turn = [](const PhMeshCopy &copy) {
    return std::atan2(axisOf(copy, 2).x(), axisOf(copy, 2).z());
  };
  for (int i = 0; i < 300; ++i) {
    // The near count more; what was done, and not where they stand.
    PhVector3f move(0.0f, 0.0f, 0.0f);
    float size = 0.0f, turned = 0.0f, all = 0.0f;
    for (int k = -3; k <= 3; ++k)
      if (const int j = i + k; j >= 0 && j < 300) {
        const float weight = 1.0f - std::abs(float(k)) / 4.0f;
        move += (placeOf(rough[j]) - placeOf(rest[j])) * weight;
        size += axisOf(rough[j], 0).norm() * weight;
        turned += turn(rough[j]) * weight;
        all += weight;
      }
    EXPECT_LT(apart(placeOf(even[i]), placeOf(rest[i]) + move / all), 1e-3f)
        << i;
    EXPECT_NEAR(axisOf(even[i], 0).norm(), size / all, 1e-3f) << i;
    EXPECT_NEAR(turn(even[i]), turned / all, 0.05f) << i;
  }

  // Those after it go on from there, and a second one from them; the mesh is
  // where a part of a shape is, once.
  auto lift = stage.affect(Kind::Move);
  put(*lift, &E::offset, PhVector3f(0.0f, 5.0f, 0.0f));
  const auto lifted = stage.placed();
  EXPECT_LT(apart(placeOf(lifted[77]),
                  placeOf(even[77]) + PhVector3f(0.0f, 5.0f, 0.0f)),
            1e-4f);
  for (int more = 0; more < 2; ++more)
    put(*stage.affect(Kind::Smooth), &E::neighbors, 0);
  const auto again = stage.placed();
  for (int i = 0; i < 300; ++i)
    EXPECT_LT(apart(placeOf(again[i]), placeOf(lifted[i])), 1e-3f) << i;

  // None of it does nothing.
  lift->setEnabled(false);
  put(*smooth, &E::strength, 0.0f);
  const auto none = stage.placed();
  for (int i = 0; i < 300; ++i)
    EXPECT_LT(apart(placeOf(none[i]), placeOf(rough[i])), 1e-3f) << i;
}

// Whatever they stand on, a shape of several meshes, and inside out.
TEST_F(PhMeshCopiesRender, WhatIsDoneAlikeStaysSoWhenItIsEvenedOut) {
  const Shapes shapes;
  for (const Layout layout :
       {Layout::Grid, Layout::Surface, Layout::Points, Layout::Particles})
    for (const bool several : {false, true}) {
      std::vector<PhMeshCopy> all[2];
      for (const bool evens : {false, true}) {
        Stage stage;
        stage.copy(shapes.cube, {shapes.red});
        if (layout == Layout::Particles)
          emit(stage, rising())->seek(1.7);
        stage.set(&S::layout, layout);
        stage.set(&S::count, 100);
        stage.node->transform().setScale({-1.0f, 1.0f, 1.0f});
        if (several)
          stage.copies->setShapes(PhRef<PhNode3d>(shapes.group(stage)));
        if (layout == Layout::Surface)
          stage.copies->setSource(
              PhRef<PhNode3d>(stage.show(box(2.0f, 1.0f, 2.0f), shapes.green)));
        if (layout == Layout::Points)
          stage.copies->setSource(PhRef<PhNode3d>(
              stage.cloud({{{1.0f, 0.0f, 0.0f}, PhColor::White, 0.0f},
                           {{2.0f, 0.0f, 0.0f}, PhColor::White, 0.0f},
                           {{3.0f, 0.0f, 0.0f}, PhColor::White, 0.0f},
                           {{4.0f, 0.0f, 0.0f}, PhColor::White, 0.0f}})));
        put(*stage.affect(Kind::Move), &E::offset,
            PhVector3f(0.5f, 2.0f, 0.0f));
        if (evens)
          stage.affect(Kind::Smooth);
        all[evens ? 1 : 0] = stage.placed();
      }
      ASSERT_FALSE(all[0].empty()) << int(layout);
      ASSERT_EQ(all[0].size(), all[1].size()) << int(layout);
      for (size_t i = 0; i < all[0].size(); ++i)
        for (int n = 0; n < 12; ++n)
          ASSERT_NEAR(all[0][i].rows[n], all[1][i].rows[n], 2e-3f)
              << int(layout) << several << " " << i;
    }
}

TEST_F(PhMeshCopiesRender, AnEffectorGrowsAlongAnAxisAndByItsCurve) {
  Stage stage;
  row(stage, 13);
  const auto rest = stage.placed();
  auto effector = stage.affect(Kind::Move, Area::Linear);
  put(*effector, &E::falloff, 1.0f);
  effector->setLength(4.0f);
  effector->node()->transform().setPosition({1.0f, 0.0f, 0.0f});
  // `share` of how much of the way each has behind it, 0 to 1, along the row.
  const auto expect = [&](const char *what, float half, auto share) {
    const auto copies = stage.placed();
    ASSERT_EQ(copies.size(), rest.size());
    for (size_t i = 0; i < copies.size(); ++i) {
      const float x = placeOf(rest[i]).x();
      const float way = std::clamp((x - 1.0f) / half * 0.5f + 0.5f, 0.0f, 1.0f);
      EXPECT_NEAR(placeOf(copies[i]).y(), share(way), 1e-3f) << what << x;
    }
  };
  const auto softly = [](float t) { return t * t * (3.0f - 2.0f * t); };
  expect("softly ", 2.0f, softly);
  effector->node()->transform().setScale({2.0f, 1.0f, 1.0f});
  expect("stretched ", 4.0f, softly);
  effector->node()->transform().setScale({1.0f, 1.0f, 1.0f});
  put(*effector, &E::outside, true);
  expect("outside ", 2.0f, [&](float t) { return 1.0f - softly(t); });
  put(*effector, &E::outside, false);

  // By a curve, also one that is changed with all else held still.
  PhAnimationChannel curve;
  curve.insertKey({0.0, 0.0, PhKeyInterp::Linear});
  curve.insertKey({1.0, 1.0, PhKeyInterp::Linear});
  effector->setFalloffCurve(curve);
  expect("evenly ", 2.0f, [](float t) { return t; });
  curve.insertKey({1.0, 0.0, PhKeyInterp::Linear});
  curve.insertKey({1.0 / 3.0, 5.0, PhKeyInterp::Linear}); // no more than all
  effector->setFalloffCurve(curve);
  const auto band = stage.placed();
  EXPECT_NEAR(placeOf(band[6]).y(), 1.0f, 1e-3f);  // a quarter of the way
  EXPECT_NEAR(placeOf(band[1]).y(), 0.0f, 1e-3f);  // before it
  EXPECT_NEAR(placeOf(band[11]).y(), 0.0f, 1e-3f); // behind it
  effector->setFalloffCurve({});

  // Turned, its Z lies along the row.
  put(*effector, &E::direction, PhFalloffAxis::Z);
  effector->node()->transform().setRotation(PhQuaternionf::fromEulerYXZ(
      PhVector3f(0.0f, std::numbers::pi_v<float> / 2.0f, 0.0f)));
  expect("turned ", 2.0f, softly);
}

// Side by side, where no copy is before another: each as a node that is drawn
// twice.
TEST_F(PhMeshCopiesRender, SeenThroughTheyLieOverThemselvesAsNodesDo) {
  using Faces = PhSurfaceMaterial3dResource::TransparentFaces;
  PhImage all;
  for (const Faces faces : {Faces::All, Faces::Nearest, Faces::BackThenFront}) {
    auto material = pbr({0.9f, 0.3f, 0.2f, 0.5f});
    material->setTransparent(true);
    material->setTransparentFaces(faces);
    const auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeTorusGeometry(0.4f, 0.15f, 32, 16));
    Stage nodes, copied;
    for (auto *each : {&nodes, &copied})
      each->node->transform().setPosition({0.0f, 1.0f, 0.0f});
    for (int x = 0; x < 3; ++x)
      nodes.show(mesh, material, nodes.node)
          ->transform()
          .setPosition({1.4f * static_cast<float>(x - 1), 0.0f, 0.0f});
    copied.copy(mesh, {material});
    copied.set(&S::gridCount, PhVector3i(3, 1, 1));
    copied.set(&S::spacing, PhVector3f(1.4f, 1.0f, 1.0f));
    PhImage expected = nodes.render();
    if (!expected.isValid())
      GTEST_SKIP() << "offscreen render unavailable";
    expectSame(expected, copied.render(),
               std::to_string(static_cast<int>(faces)));
    if (faces == Faces::All)
      all = std::move(expected);
    else
      EXPECT_GT(differing(all, expected), kEdges);
  }
}
