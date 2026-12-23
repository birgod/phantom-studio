#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPointCloud.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhPointCloudResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhFogComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhMorphTargetsComponent3d.hpp>
#include <scene/3d/components/PhPointCloudRendererComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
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
  std::vector<PhMeshCopy> placed() {
    scene.advanceContent(0.0);
    return copies->readCopies();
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

} // namespace

TEST_F(PhMeshCopiesRender, AGridIsWhatANodeForEachIs) {
  struct Look {
    const char *name;
    std::shared_ptr<PhSurfaceMaterial3dResource> material;
  };
  const Look looks[] = {{"pbr", pbr({0.9f, 0.3f, 0.2f, 1.0f})},
                        {"unlit", unlit({0.9f, 0.5f, 0.2f, 1.0f})},
                        {"leaf", leaf()}};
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
      const auto mesh = box(0.4f, 0.6f, 0.3f);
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
      const PhImage expected = nodes.render();
      expectSame(expected, copied.render(), what);
      EXPECT_EQ(copied.copies->copyCount(), 12);
      EXPECT_GT(differing(expected, empty.render()), 1500) << what;

      copied.copies->setCastShadows(false);
      EXPECT_GT(differing(expected, copied.render()), 200) << what;
    }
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
