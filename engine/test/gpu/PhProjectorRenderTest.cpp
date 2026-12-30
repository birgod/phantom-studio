#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <chrono>
#include <cmath>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

// Projectors are shaded one batch per pass rather than one additive draw each,
// so the pass folds the whole batch into a single premultiplied composite.
// These render a plane on the GPU and read the result back to pin that fold to
// what the chained per-projector passes produced.
namespace {

constexpr PhColor kClearColor = PhColor(0.0f, 0.0f, 1.0f, 1.0f);

std::shared_ptr<PhImageTextureResource> makeSolidTexture(const PhColor &color) {
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(PhImage::createSolid(8, 8, color));
  texture->prepareGpuResources();
  return texture;
}

// A projector aimed straight down at the plane's center, offset so its view
// matrix is not degenerate.
PhProjectorComponent3d *
addProjector(PhScene3d &scene, const PhColor &textureColor, float opacity,
             std::shared_ptr<PhImageTextureResource> &keepAlive) {
  auto *node =
      scene.rootNode()->addChild(std::make_unique<PhNode3d>("Projector"));
  node->transform().setPosition({0.0f, 3.0f, 0.5f});
  node->transform().lookAt(PhVector3f::Zero());

  auto projector = std::make_shared<PhProjectorComponent3d>();
  // These are the decal path's tests: compositing an image over the surface,
  // in order, ignoring the lighting. A projector defaults to lighting the
  // scene instead, which is a different pass entirely.
  projector->setShadingMode(PhProjectorComponent3d::ShadingMode::Decal);
  projector->setPerspective(60.0f, 0.1f, 100.0f);
  projector->setOpacity(opacity);
  keepAlive = makeSolidTexture(textureColor);
  projector->setTexture(PhRef<PhTextureResource>(keepAlive));
  node->addComponent(projector);
  return projector.get();
}

// Meshes the shared_ptr-scene fixture builds; a scene refers to its meshes
// without owning them. Released before the engine goes down: dropped at
// process exit instead, they release GPU buffers into a device that is already
// gone, and the test binary crashed on the way out after every test passed.
std::vector<std::shared_ptr<void>> &builtMeshes() {
  static std::vector<std::shared_ptr<void>> meshes;
  return meshes;
}

class PhProjectorRender : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }

  static void TearDownTestSuite() {
    builtMeshes().clear();
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};

bool PhProjectorRender::_engineReady = false;

struct ProjectorSceneFixture {
  PhScene3d scene;
  std::shared_ptr<PhMesh3dResource> plane;
  std::vector<std::shared_ptr<PhImageTextureResource>> textures;

  // Same content as the instance fixture, for tests that need to own the scene
  // as a shared_ptr (PhSceneRuntime takes one).
  static void build(PhScene3d &target) {
    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(10.0f, 10.0f));
    builtMeshes().push_back(mesh);
    auto *planeNode =
        target.rootNode()->addChild(std::make_unique<PhNode3d>("Plane"));
    auto mc = std::make_shared<PhMeshComponent3d>();
    mc->setMesh(PhRef<PhMesh3dResource>(mesh));
    planeNode->addComponent(std::move(mc));
    planeNode->addComponent(std::make_shared<PhMeshRendererComponent3d>());

    auto *cameraNode =
        target.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 4.0f, 2.0f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    target.setRuntimeCamera(camera.get());
  }

  ProjectorSceneFixture() {
    plane = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(10.0f, 10.0f));
    auto *planeNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Plane"));
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(plane));
    planeNode->addComponent(std::move(meshComp));
    // No material: the base pass draws nothing, so the read-back pixel is the
    // projector composite over the clear color and nothing else.
    planeNode->addComponent(std::make_shared<PhMeshRendererComponent3d>());

    auto *cameraNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 4.0f, 2.0f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
  }

  void addProjectorTo(const PhColor &color, float opacity) {
    textures.emplace_back();
    addProjector(scene, color, opacity, textures.back());
  }

  // A small plate between the projector at (0,3,0.5) and the plane's center, so
  // it lands in the occlusion map. The camera at (0,4,2) looks past it, so the
  // center pixel still shows the plane itself.
  PhNode3d *addOccluder() {
    occluder = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
    auto *node =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Occluder"));
    node->transform().setPosition({0.0f, 1.5f, 0.0f});
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(occluder));
    node->addComponent(std::move(meshComp));
    node->addComponent(std::make_shared<PhMeshRendererComponent3d>());
    return node;
  }

  std::shared_ptr<PhMesh3dResource> occluder;
};

PhSceneRenderRequest makeViewportRequest(PhScene3d &scene,
                                         uint64_t viewportId) {
  PhSceneRenderRequest request;
  request.viewportId = viewportId;
  request.width = 64;
  request.height = 64;
  request.cameraId = scene.runtimeCamera()->id();
  request.editorView = true;
  request.enabled = true;
  return request;
}

} // namespace

// One projector at full opacity replaces the clear color with its own.
TEST_F(PhProjectorRender, SingleProjectorCoversSurface) {
  {
    ProjectorSceneFixture fixture;
    fixture.addProjectorTo(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1.0f);

    PhScene3dRenderer renderer;
    renderer.setSize(128, 128);
    renderer.setClearColor(kClearColor);
    // Compositing arithmetic, not a look: read the image ungraded.
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(fixture.scene))
      GTEST_SKIP() << "offscreen render unavailable";

    const PhImage *image = renderer.image();
    ASSERT_NE(image, nullptr);
    const PhColor center = image->getPixel(64, 64);
    EXPECT_NEAR(center.r, 1.0f, 0.05f);
    EXPECT_NEAR(center.g, 0.0f, 0.05f);
    EXPECT_NEAR(center.b, 0.0f, 0.05f);
  }
}

// Two opaque projectors in one batch: the later one wins, proving the folded
// pass still composites in submission order.
TEST_F(PhProjectorRender, LaterOpaqueProjectorWinsInBatch) {
  {
    ProjectorSceneFixture fixture;
    fixture.addProjectorTo(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1.0f);
    fixture.addProjectorTo(PhColor(0.0f, 1.0f, 0.0f, 1.0f), 1.0f);

    PhScene3dRenderer renderer;
    renderer.setSize(128, 128);
    renderer.setClearColor(kClearColor);
    // Compositing arithmetic, not a look: read the image ungraded.
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(fixture.scene))
      GTEST_SKIP() << "offscreen render unavailable";

    const PhImage *image = renderer.image();
    ASSERT_NE(image, nullptr);
    const PhColor center = image->getPixel(64, 64);
    EXPECT_NEAR(center.r, 0.0f, 0.05f);
    EXPECT_NEAR(center.g, 1.0f, 0.05f);
    EXPECT_NEAR(center.b, 0.0f, 0.05f);
  }
}

// Opaque red then half-opacity green must land halfway between them, which is
// what the chained per-projector src-alpha passes produced.
//
// Halfway is measured in light, not in display values. The blend now happens in
// the linear scene target rather than in display colour, so half the red and
// half the green encode to ~0.73 each, not 0.5 -- the same reason a 50% grey
// card reads 0.73 in sRGB. The batch and the chained passes still agree; what
// changed is where the arithmetic happens, and linear is the correct place.
TEST_F(PhProjectorRender, BatchReproducesChainedAlphaBlend) {
  {
    ProjectorSceneFixture fixture;
    fixture.addProjectorTo(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1.0f);
    fixture.addProjectorTo(PhColor(0.0f, 1.0f, 0.0f, 1.0f), 0.5f);

    PhScene3dRenderer renderer;
    renderer.setSize(128, 128);
    renderer.setClearColor(kClearColor);
    // Compositing arithmetic, not a look: read the image ungraded.
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(fixture.scene))
      GTEST_SKIP() << "offscreen render unavailable";

    const PhImage *image = renderer.image();
    ASSERT_NE(image, nullptr);
    const PhColor center = image->getPixel(64, 64);
    // 0.5 of the light each, encoded for display.
    EXPECT_NEAR(center.r, std::pow(0.5f, 1.0f / 2.2f), 0.05f);
    EXPECT_NEAR(center.g, std::pow(0.5f, 1.0f / 2.2f), 0.05f);
    EXPECT_NEAR(center.b, 0.0f, 0.05f);
  }
}

// Occlusion maps are cached against a signature of their inputs rather than
// re-rendered every frame, so moving the geometry that casts into a map has to
// invalidate it. A stale map would keep the plane's center shadowed here.
TEST_F(PhProjectorRender, OcclusionMapFollowsMovedGeometry) {
  ProjectorSceneFixture fixture;
  fixture.addProjectorTo(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1.0f);
  PhNode3d *occluder = fixture.addOccluder();

  PhScene3dRenderer renderer;
  renderer.setSize(128, 128);
  renderer.setClearColor(kClearColor);
  // Compositing arithmetic, not a look: read the image ungraded.
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);

  if (!renderer.render(fixture.scene))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_NE(renderer.image(), nullptr);
  const PhColor shadowed = renderer.image()->getPixel(64, 64);
  ASSERT_NEAR(shadowed.r, 0.0f, 0.05f) << "occluder should block the projector";
  ASSERT_NEAR(shadowed.b, 1.0f, 0.05f) << "center should be the clear color";

  // Same scene, no edits: the cached map must still produce the same image.
  ASSERT_TRUE(renderer.render(fixture.scene));
  const PhColor cached = renderer.image()->getPixel(64, 64);
  EXPECT_NEAR(cached.r, shadowed.r, 0.02f);
  EXPECT_NEAR(cached.b, shadowed.b, 0.02f);

  // Move the occluder out of the way: the map must be re-rendered.
  occluder->transform().setPosition({5.0f, 1.5f, 0.0f});
  ASSERT_TRUE(renderer.render(fixture.scene));
  const PhColor lit = renderer.image()->getPixel(64, 64);
  EXPECT_NEAR(lit.r, 1.0f, 0.05f) << "moved occluder must un-shadow the center";
  EXPECT_NEAR(lit.g, 0.0f, 0.05f);
  EXPECT_NEAR(lit.b, 0.0f, 0.05f);
}

// The runtime renders while holding a pointer into its render-state map without
// the render lock, so retiring a viewport is deferred to its own thread. These
// pin both halves of that: a retired viewport stops producing, and one that
// re-requests before the retire lands keeps producing.
TEST_F(PhProjectorRender, RetiredViewportStopsRendering) {
  auto scene = std::make_shared<PhScene3d>();
  ProjectorSceneFixture::build(*scene);

  PhSceneRuntime runtime(scene);
  runtime.setRenderRequest(makeViewportRequest(*scene, 1));
  runtime.update();
  if (!runtime.latestFrame(1))
    GTEST_SKIP() << "offscreen render unavailable";

  runtime.removeRenderRequest(1);
  runtime.update();
  EXPECT_EQ(runtime.latestFrame(1), nullptr) << "retired viewport must be gone";
}

TEST_F(PhProjectorRender,
       ViewportRequestedAgainBeforeRetireLandsKeepsRendering) {
  auto scene = std::make_shared<PhScene3d>();
  ProjectorSceneFixture::build(*scene);

  PhSceneRuntime runtime(scene);
  runtime.setRenderRequest(makeViewportRequest(*scene, 1));
  runtime.update();
  if (!runtime.latestFrame(1))
    GTEST_SKIP() << "offscreen render unavailable";

  // A view that clears its scene and immediately sets a new one does both
  // before the runtime steps again.
  runtime.removeRenderRequest(1);
  runtime.setRenderRequest(makeViewportRequest(*scene, 1));
  runtime.update();
  EXPECT_NE(runtime.latestFrame(1), nullptr)
      << "re-requested viewport must survive the pending retire";
}

TEST_F(PhProjectorRender,
       StoppedViewportResizePublishesTheNewFrameImmediately) {
  auto scene = std::make_shared<PhScene3d>();
  ProjectorSceneFixture::build(*scene);

  PhSceneRuntime runtime(scene);
  auto request = makeViewportRequest(*scene, 1);
  request.clearColor = PhColor(0.0f, 0.0f, 1.0f, 1.0f);
  runtime.setRenderRequest(request);
  runtime.update();
  if (!runtime.latestFrame(1))
    GTEST_SKIP() << "offscreen render unavailable";

  request.width = 80;
  request.height = 48;
  request.clearColor = PhColor(1.0f, 0.0f, 0.0f, 1.0f);
  runtime.setRenderRequest(request);
  runtime.update();

  const auto frame = runtime.latestFrame(1);
  ASSERT_NE(frame, nullptr);
  ASSERT_TRUE(frame->isValid());
  EXPECT_EQ(frame->width, 80);
  EXPECT_EQ(frame->height, 48);
  ASSERT_GE(frame->rgba.size(), 4u);
  // The viewport renders at the default tone curve, which pulls a saturated
  // clear colour off the top of the range. What this test is about is that the
  // resize published a frame of the new size carrying the new clear colour, so
  // it asks for red and not-green-or-blue rather than for an exact value.
  EXPECT_GT(frame->rgba[0], 200);
  EXPECT_LT(frame->rgba[1], 15);
  EXPECT_LT(frame->rgba[2], 15);
}

// An editor view re-rendering the same request because the scene changed reads
// back without waiting, so its picture lands a step later. It must still land
// when nothing else happens after the change -- a view that renders only on
// change would otherwise keep showing the picture from before it.
TEST_F(PhProjectorRender, StoppedViewportShowsChangeWithoutAnotherChange) {
  auto scene = std::make_shared<PhScene3d>();
  ProjectorSceneFixture::build(*scene);

  PhSceneRuntime runtime(scene);
  runtime.setRenderRequest(makeViewportRequest(*scene, 1));
  runtime.update();
  const auto first = runtime.latestFrame(1);
  if (!first)
    GTEST_SKIP() << "offscreen render unavailable";

  // A change inside the scene (a task) under the same request.
  runtime.postTask([](PhScene &) {});
  runtime.update();

  // No further changes: the read-back that change started is picked up.
  std::shared_ptr<const PhSceneRenderFrame> latest;
  for (int i = 0; i < 200; ++i) {
    runtime.update();
    latest = runtime.latestFrame(1);
    if (latest && latest->frameIndex != first->frameIndex)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ASSERT_NE(latest, nullptr);
  EXPECT_NE(latest->frameIndex, first->frameIndex)
      << "the change's picture never arrived";
}

// A material's file that changed on disk, a font that was installed: no task
// tells the scene.
TEST_F(PhProjectorRender, StoppedViewportShowsAResourceThatWasRebuilt) {
  auto scene = std::make_shared<PhScene3d>();
  ProjectorSceneFixture::build(*scene);

  PhSceneRuntime runtime(scene);
  runtime.setRenderRequest(makeViewportRequest(*scene, 1));
  const auto settle = [&] {
    for (int i = 0; i < 30; ++i) {
      runtime.update();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return runtime.latestFrame(1);
  };
  const auto first = settle();
  if (!first)
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_EQ(settle()->frameIndex, first->frameIndex) << "nothing changed";

  PhPbrMaterial3dResource material;
  material.load();
  material.edited();
  EXPECT_NE(settle()->frameIndex, first->frameIndex);
}

// A new selection changes what an editor view draws but not what it is a
// picture of, so it is read back without waiting too -- and the selected
// picture must still arrive with nothing else happening after the click.
TEST_F(PhProjectorRender,
       StoppedViewportShowsNewSelectionWithoutAnotherChange) {
  auto scene = std::make_shared<PhScene3d>();
  ProjectorSceneFixture::build(*scene);

  PhSceneRuntime runtime(scene);
  auto request = makeViewportRequest(*scene, 1);
  runtime.setRenderRequest(request);
  runtime.update();
  const auto first = runtime.latestFrame(1);
  if (!first)
    GTEST_SKIP() << "offscreen render unavailable";

  ASSERT_GT(scene->rootNode()->childCount(), 0u);
  request.selectedObjectIds = {scene->rootNode()->getChild(0)->id()};
  runtime.setRenderRequest(request);

  std::shared_ptr<const PhSceneRenderFrame> latest;
  for (int i = 0; i < 200; ++i) {
    runtime.update();
    latest = runtime.latestFrame(1);
    if (latest && latest->frameIndex != first->frameIndex)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ASSERT_NE(latest, nullptr);
  EXPECT_NE(latest->frameIndex, first->frameIndex)
      << "the selected picture never arrived";
}

TEST_F(PhProjectorRender, PipelinedReadbackWaitsForItsFirstCompletedFrame) {
  ProjectorSceneFixture fixture;
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  // Compositing arithmetic, not a look: read the image ungraded.
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  renderer.setPipelinedReadback(true);

  EXPECT_FALSE(renderer.render(fixture.scene));
  // The first picture comes when the GPU has finished it, which need not be
  // by the next render: one that finds it still on its way gives up its own
  // read-back rather than wait for it (PhGpuTexture::download), and Metal says
  // a frame is done from a thread of its own, a moment after it is.
  bool arrived = false;
  for (int attempt = 0; attempt < 500 && !arrived; ++attempt) {
    arrived = renderer.render(fixture.scene);
    if (!arrived)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_TRUE(arrived);
  ASSERT_NE(renderer.image(), nullptr);
  const PhColor pixel = renderer.image()->getPixel(0, 0);
  EXPECT_NEAR(pixel.r, kClearColor.r, 0.05f);
  EXPECT_NEAR(pixel.g, kClearColor.g, 0.05f);
  EXPECT_NEAR(pixel.b, kClearColor.b, 0.05f);
}

// The projector pipeline cache is shared by every mesh renderer and outlives
// the GPU server, so it must drop its pipelines when the device goes away
// rather than bind them against the next one.
TEST(PhProjectorRenderLifetime, SurvivesEngineRestart) {
  for (int cycle = 0; cycle < 2; ++cycle) {
    if (!PhEngine::instance().initialize())
      GTEST_SKIP() << "engine init failed (no display/GPU)";

    {
      ProjectorSceneFixture fixture;
      fixture.addProjectorTo(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1.0f);

      PhScene3dRenderer renderer;
      renderer.setSize(64, 64);
      renderer.setClearColor(kClearColor);
      // Compositing arithmetic, not a look: read the image ungraded.
      renderer.postProcess().setToneMapping(PhToneMapping::None);
      renderer.postProcess().setFxaaEnabled(false);
      if (!renderer.render(fixture.scene)) {
        PhEngine::instance().finalize();
        GTEST_SKIP() << "offscreen render unavailable";
      }

      const PhImage *image = renderer.image();
      ASSERT_NE(image, nullptr);
      const PhColor center = image->getPixel(32, 32);
      EXPECT_NEAR(center.r, 1.0f, 0.05f) << "cycle " << cycle;
      EXPECT_NEAR(center.g, 0.0f, 0.05f) << "cycle " << cycle;
    }

    PhEngine::instance().finalize();
  }
}

// More projectors than fit in one batch still composite as one chain across
// the batch boundary: five opaque projectors must leave only the last visible.
TEST_F(PhProjectorRender, MultipleBatchesCompositeInOrder) {
  {
    ProjectorSceneFixture fixture;
    for (int i = 0; i < 4; ++i)
      fixture.addProjectorTo(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1.0f);
    fixture.addProjectorTo(PhColor(0.0f, 1.0f, 0.0f, 1.0f), 1.0f);

    PhScene3dRenderer renderer;
    renderer.setSize(128, 128);
    renderer.setClearColor(kClearColor);
    // Compositing arithmetic, not a look: read the image ungraded.
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(fixture.scene))
      GTEST_SKIP() << "offscreen render unavailable";

    const PhImage *image = renderer.image();
    ASSERT_NE(image, nullptr);
    const PhColor center = image->getPixel(64, 64);
    EXPECT_NEAR(center.r, 0.0f, 0.05f);
    EXPECT_NEAR(center.g, 1.0f, 0.05f);
    EXPECT_NEAR(center.b, 0.0f, 0.05f);
  }
}

// Opaque PBR renderers sharing a mesh and material use the instanced path.
// Keep the first 32 instances on the left and the 33rd on the right. This
// covers both per-instance transforms and the uniform-block chunk boundary.
TEST_F(PhProjectorRender, SharedPbrMeshesRenderEveryInstance) {
  PhScene3d scene;
  auto mesh = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(0.7f, 0.7f, 0.7f));
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  material->setEmissionColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  material->setEmissionLuminance(2.0f);

  for (size_t instance = 0;
       instance < PhPbrMaterial3dResource::MaxInstancesPerDraw + 1;
       ++instance) {
    auto nodeOwned = std::make_unique<PhNode3d>("Instance");
    auto *node = nodeOwned.get();
    node->transform().setPosition(
        {instance < PhPbrMaterial3dResource::MaxInstancesPerDraw ? -0.75f
                                                                 : 0.75f,
         0.0f, 0.0f});
    auto meshComponent = std::make_shared<PhMeshComponent3d>();
    meshComponent->setMesh(PhRef<PhMesh3dResource>(mesh));
    node->addComponent(std::move(meshComponent));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials({material});
    node->addComponent(std::move(renderer));
    scene.rootNode()->addChild(std::move(nodeOwned));
  }

  auto cameraNodeOwned = std::make_unique<PhNode3d>("Camera");
  auto *cameraNode = cameraNodeOwned.get();
  auto camera = std::make_shared<PhCameraComponent3d>();
  cameraNode->addComponent(camera);
  cameraNode->transform().setPosition({0.0f, 1.5f, 4.0f});
  cameraNode->transform().lookAt(PhVector3f::Zero());
  camera->setResolution({512, 512});
  camera->setPerspective(45.0f, 0.1f, 100.0f);
  scene.rootNode()->addChild(std::move(cameraNodeOwned));
  scene.setRuntimeCamera(camera.get());

  PhScene3dRenderer renderer;
  renderer.setSize(128, 128);
  renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  // Compositing arithmetic, not a look: read the image ungraded.
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(scene))
    GTEST_SKIP() << "offscreen render unavailable";

  const PhImage *image = renderer.image();
  ASSERT_NE(image, nullptr);
  size_t redPixels[2]{};
  for (int y = 0; y < image->height(); ++y) {
    for (int x = 0; x < image->width(); ++x) {
      const PhColor pixel = image->getPixel(x, y);
      if (pixel.r > 0.25f && pixel.r > pixel.g * 2.0f &&
          pixel.r > pixel.b * 2.0f)
        ++redPixels[x < image->width() / 2 ? 0 : 1];
    }
  }
  EXPECT_GT(redPixels[0], 50u);
  EXPECT_GT(redPixels[1], 50u);
}

// ── Blend modes ──────────────────────────────────────────────────────────────

namespace {

// `count` decals of `color`, all in `mode`, over the clear colour. Batches are
// cut where the mode changes, so a run of the same mode also exercises that
// several of them fold into one draw correctly.
bool renderDecals(PhProjectorComponent3d::BlendMode mode, int count,
                  const PhColor &color, float opacity, PhColor &out) {
  ProjectorSceneFixture fixture;
  for (int i = 0; i < count; ++i) {
    fixture.textures.emplace_back();
    auto *projector =
        addProjector(fixture.scene, color, opacity, fixture.textures.back());
    projector->setBlendMode(mode);
  }

  PhScene3dRenderer renderer;
  renderer.setSize(128, 128);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(fixture.scene))
    return false;
  const PhImage *image = renderer.image();
  if (!image)
    return false;
  out = image->getPixel(64, 64);
  return true;
}

} // namespace

// Additive accumulates: a second decal on the same spot brightens rather than
// replaces, which is what "Normal" does not do.
TEST_F(PhProjectorRender, AdditiveDecalsAccumulate) {
  PhColor one;
  if (!renderDecals(PhProjectorComponent3d::BlendMode::Additive, 1,
                    PhColor(0.25f, 0.0f, 0.0f, 1.0f), 1.0f, one))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(one.r, 0.05f);
  ASSERT_LT(one.r, 0.85f) << "one decal already saturates; a sum cannot show";

  PhColor two;
  ASSERT_TRUE(renderDecals(PhProjectorComponent3d::BlendMode::Additive, 2,
                           PhColor(0.25f, 0.0f, 0.0f, 1.0f), 1.0f, two));
  EXPECT_GT(two.r, one.r * 1.15f) << "the second additive decal added nothing";
}

// Normal replaces instead: two opaque decals of the same colour read the same
// as one. This is the difference the mode is there to express.
TEST_F(PhProjectorRender, NormalDecalsDoNotAccumulate) {
  PhColor one;
  if (!renderDecals(PhProjectorComponent3d::BlendMode::Normal, 1,
                    PhColor(0.25f, 0.0f, 0.0f, 1.0f), 1.0f, one))
    GTEST_SKIP() << "offscreen render unavailable";

  PhColor two;
  ASSERT_TRUE(renderDecals(PhProjectorComponent3d::BlendMode::Normal, 2,
                           PhColor(0.25f, 0.0f, 0.0f, 1.0f), 1.0f, two));
  EXPECT_NEAR(two.r, one.r, 0.05f)
      << "an opaque decal over an identical one changed the result";
}

// Multiply darkens what is under it. The clear colour here is blue, so a white
// decal leaves it and a red one takes the blue out.
TEST_F(PhProjectorRender, MultiplyDecalDarkensWhatIsUnderIt) {
  PhColor plain;
  if (!renderDecals(PhProjectorComponent3d::BlendMode::Multiply, 1,
                    PhColor(1.0f, 1.0f, 1.0f, 1.0f), 1.0f, plain))
    GTEST_SKIP() << "offscreen render unavailable";
  // White multiplies by one: the surface is left as it was.
  EXPECT_NEAR(plain.b, kClearColor.b, 0.1f);

  PhColor red;
  ASSERT_TRUE(renderDecals(PhProjectorComponent3d::BlendMode::Multiply, 1,
                           PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1.0f, red));
  EXPECT_LT(red.b, plain.b * 0.5f)
      << "multiplying by a colour with no blue in it left the blue behind";
}
