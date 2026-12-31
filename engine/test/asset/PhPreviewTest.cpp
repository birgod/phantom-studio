#include <PhEngine.hpp>
#include <ai/PhToolCatalog.hpp>
#include <asset/PhAsset.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/preview/PhPreviewProvider.hpp>
#include <asset/preview/PhPreviewServer.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <os/PhFilePath.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhMaterial3dPreview.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/PhScene3dPreview.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/PhSceneCompositeArchive.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

class PhPreviewTest : public ::testing::Test {
protected:
  fs::path _dir;
  PhPreviewServer _server;

  void SetUp() override {
    // Named for the case, which ctest runs as its own process: SetUp clears
    // this directory, so a path shared with another case meant that under -j
    // one of them wiped the thumbnails the other was in the middle of
    // counting. The name is unique by construction, where a clock-derived one
    // is only unique if the two did not start in the same millisecond.
    _dir =
        fs::temp_directory_path() /
        ("ph_thumbnail_test-" +
         std::string(
             ::testing::UnitTest::GetInstance()->current_test_info()->name()));
    fs::remove_all(_dir);
    fs::create_directories(_dir);
    PhFilePath::setCacheRoot(_dir / "cache");
    ASSERT_TRUE(_server.initialize());
  }

  void TearDown() override {
    _server.finalize();
    fs::remove_all(_dir);
  }

  PhAsset makeImageAsset(int width, int height) {
    const fs::path source = _dir / "source.png";
    auto image = PhImage::createSolid(width, height, PhColor(1.0f, 0.0f, 0.0f));
    EXPECT_TRUE(PhWriteImage(PhFilePath::toUtf8(source), *image));
    PhAsset asset;
    asset.id = "thumbnail-test-asset";
    asset.typeName = "ImageTextureResource";
    asset.mode = PhAssetMode::Copy;
    asset.source = PhFilePath::toUtf8(source);
    return asset;
  }

  std::string generate(const PhAsset &asset, int size) {
    std::promise<std::string> promise;
    auto future = promise.get_future();
    EXPECT_TRUE(_server
                    .requestThumbnail(asset, size,
                                      [&](const std::string &path) {
                                        promise.set_value(path);
                                      })
                    .empty());
    return future.get();
  }
};

} // namespace

TEST_F(PhPreviewTest, GeneratesAspectFitImageThumbnail) {
  const PhAsset asset = makeImageAsset(300, 200);
  EXPECT_TRUE(_server.supports(asset));
  EXPECT_TRUE(_server.cachedPath(asset, 128).empty());

  const std::string written = generate(asset, 128);
  ASSERT_FALSE(written.empty());

  PhImage thumbnail;
  PhReadImage(written, thumbnail);
  ASSERT_TRUE(thumbnail.isValid());
  EXPECT_EQ(thumbnail.width(), 128);
  EXPECT_EQ(thumbnail.height(), 200 * 128 / 300);
  EXPECT_NEAR(thumbnail.getPixel(64, 40).r, 1.0f, 0.02f);
  EXPECT_NEAR(thumbnail.getPixel(64, 40).g, 0.0f, 0.02f);
}

TEST_F(PhPreviewTest, CachesUntilSourceChanges) {
  const PhAsset asset = makeImageAsset(300, 200);
  const std::string written = generate(asset, 128);
  ASSERT_FALSE(written.empty());

  EXPECT_EQ(_server.cachedPath(asset, 128), written);
  EXPECT_EQ(_server.requestThumbnail(asset, 128), written);

  // Touch the source into the future: the cache is stale again.
  fs::last_write_time(PhFilePath::fromUtf8(asset.source),
                      fs::file_time_type::clock::now() +
                          std::chrono::seconds(5));
  EXPECT_TRUE(_server.cachedPath(asset, 128).empty());

  _server.invalidate(asset.id);
  EXPECT_FALSE(fs::exists(PhFilePath::fromUtf8(written)));
}

TEST_F(PhPreviewTest, SweepCacheRemovesOrphans) {
  const PhAsset asset = makeImageAsset(64, 64);
  const std::string keepPath = generate(asset, 128);
  ASSERT_FALSE(keepPath.empty());

  // A subresource thumbnail of the same owner, and an orphan of a gone asset.
  PhAsset sub = asset;
  sub.id = asset.id + "#mesh:m0";
  ASSERT_TRUE(_server.storeThumbnail(
      sub, 128, PhImage::createSolid(8, 8, PhColor(0.0f, 1.0f, 0.0f))));
  PhAsset gone = asset;
  gone.id = "deleted-asset-id";
  ASSERT_TRUE(_server.storeThumbnail(
      gone, 128, PhImage::createSolid(8, 8, PhColor(0.0f, 0.0f, 1.0f))));

  const std::string subPath = _server.cachedPath(sub, 128);
  const std::string gonePath = _server.cachedPath(gone, 128);
  ASSERT_FALSE(subPath.empty());
  ASSERT_FALSE(gonePath.empty());

  // Only `asset` is still valid; its own + subresource thumbnails survive, the
  // orphan is swept.
  const int removed = _server.sweepCache({asset.id});
  EXPECT_EQ(removed, 1);
  EXPECT_TRUE(fs::exists(PhFilePath::fromUtf8(keepPath)));
  EXPECT_TRUE(fs::exists(PhFilePath::fromUtf8(subPath)));
  EXPECT_FALSE(fs::exists(PhFilePath::fromUtf8(gonePath)));
}

TEST_F(PhPreviewTest, RejectsUnsupportedTypes) {
  PhAsset asset = makeImageAsset(32, 32);
  asset.typeName = "CollisionShapeResource"; // no provider handles this
  EXPECT_FALSE(_server.supports(asset));
  EXPECT_TRUE(_server.requestThumbnail(asset, 128).empty());
  EXPECT_TRUE(_server.cachedPath(asset, 128).empty());
}

namespace {

// Main-thread routing probe: bound to a type name, generates a solid frame.
class TestMainThreadProvider : public PhPreviewProvider {
public:
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &, const std::string &,
                                    int size) override {
    return PhImage::createSolid(size, size, PhColor(0.0f, 1.0f, 0.0f));
  }
};

} // namespace

TEST_F(PhPreviewTest, MainThreadJobsDrainInUpdate) {
  PhAsset asset = makeImageAsset(32, 32);
  asset.typeName = "TestMainThreadType";
  EXPECT_FALSE(_server.supports(asset));
  _server.registerProvider("TestMainThreadType",
                           std::make_shared<TestMainThreadProvider>());
  EXPECT_TRUE(_server.supports(asset));

  std::string written;
  EXPECT_TRUE(
      _server
          .requestThumbnail(asset, 64,
                            [&](const std::string &path) { written = path; })
          .empty());
  // The job waits for the engine-loop pump, not the worker.
  EXPECT_TRUE(written.empty());
  _server.update();
  ASSERT_FALSE(written.empty());
  PhImage thumbnail;
  PhReadImage(written, thumbnail);
  EXPECT_TRUE(thumbnail.isValid());
  EXPECT_EQ(_server.cachedPath(asset, 64), written);
}

// GPU smoke test: renders a unit cube .obj offscreen through the scene3d
// provider. Skips when no GPU/display (engine init or the render fails).
TEST(PhPreviewScene3d, RendersObjCube) {
  if (!PhEngine::instance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  const auto dir = fs::temp_directory_path() / "ph_thumbnail_3d_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  PhFilePath::setCacheRoot(dir / "cache");

  const fs::path objPath = dir / "cube.obj";
  {
    std::ofstream obj(objPath);
    obj << "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\n"
           "v -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\n"
           "f 1 2 3\nf 1 3 4\nf 5 7 6\nf 5 8 7\n"
           "f 1 5 6\nf 1 6 2\nf 2 6 7\nf 2 7 3\n"
           "f 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n";
  }

  PhAsset asset;
  asset.id = "thumbnail-3d-test-asset";
  asset.typeName = "SceneContainer3dResource";
  asset.mode = PhAssetMode::Copy;
  asset.source = PhFilePath::toUtf8(objPath);

  auto *server = PhEngine::instance().findSubsystem<PhPreviewServer>();
  ASSERT_NE(server, nullptr);
  ASSERT_TRUE(server->supports(asset));

  std::promise<std::string> promise;
  auto future = promise.get_future();
  server->requestThumbnail(
      asset, 128, [&](const std::string &path) { promise.set_value(path); });
  const std::string written = future.get();
  if (written.empty()) {
    fs::remove_all(dir);
    PhEngine::instance().finalize();
    GTEST_SKIP() << "offscreen render unavailable";
  }

  PhImage thumbnail;
  PhReadImage(written, thumbnail);
  EXPECT_TRUE(thumbnail.isValid());
  EXPECT_EQ(thumbnail.width(), 128);
  // The cube must cover the image center with opaque pixels.
  EXPECT_GT(thumbnail.getPixel(64, 64).a, 0.5f);

  fs::remove_all(dir);
  PhEngine::instance().finalize();
}

// GPU smoke test for container subresources: registers a cube .obj as an
// asset and requests a thumbnail for its first mesh subresource
// ("<id>#mesh:<localId>"), which routes through the main-thread sub-resource
// provider. Skips when no GPU/display.
TEST(PhPreviewSubResource, RendersContainerMesh) {
  if (!PhEngine::instance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  const auto dir = fs::temp_directory_path() / "ph_thumbnail_sub_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  PhFilePath::setCacheRoot(dir / "cache");

  const fs::path objPath = dir / "cube.obj";
  {
    std::ofstream obj(objPath);
    obj << "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\n"
           "v -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\n"
           "f 1 2 3\nf 1 3 4\nf 5 7 6\nf 5 8 7\n"
           "f 1 5 6\nf 1 6 2\nf 2 6 7\nf 2 7 3\n"
           "f 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n";
  }

  PhAsset owner;
  owner.id = "thumbnail-sub-test-asset";
  owner.typeName = "SceneContainer3dResource";
  owner.mode = PhAssetMode::Copy;
  owner.source = PhFilePath::toUtf8(objPath);
  const fs::path assetPath = dir / "cube.asset";
  ASSERT_TRUE(owner.save(PhFilePath::toUtf8(assetPath)));

  auto &engine = PhEngine::instance();
  auto *as = engine.findSubsystem<PhAssetServer>();
  auto *rs = engine.findSubsystem<PhResourceServer>();
  auto *server = engine.findSubsystem<PhPreviewServer>();
  ASSERT_TRUE(as && rs && server);
  ASSERT_TRUE(as->loadAsset(PhFilePath::toUtf8(assetPath)));
  ASSERT_NE(as->openAssetById(owner.id), nullptr);
  auto container = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      rs->findById(owner.id));
  ASSERT_TRUE(container && container->meshCount() > 0);

  PhAsset subAsset;
  subAsset.id = owner.id + "#mesh:" + container->meshes().front().id;
  subAsset.typeName = "Mesh3dResource";
  subAsset.mode = owner.mode;
  subAsset.source = owner.source;
  ASSERT_TRUE(server->supports(subAsset));

  // A subresource nothing renders (a model's skin) is not claimed: claimed,
  // the property footer waited on a picture that never came.
  PhAsset skinAsset = subAsset;
  skinAsset.id = owner.id + "#skin:skins/0";
  skinAsset.typeName = "Skin3dResource";
  EXPECT_FALSE(server->supports(skinAsset));

  // A model's clip plays on the model; a clip of its own names none.
  PhAsset clipAsset = subAsset;
  clipAsset.id = owner.id + "#anim:animations/0";
  clipAsset.typeName = "AnimationClipResource";
  EXPECT_TRUE(server->supports(clipAsset));
  EXPECT_EQ(server->previewSurfaceFor(clipAsset), "animation");
  clipAsset.id = "a-clip-of-its-own";
  EXPECT_FALSE(server->supports(clipAsset));

  std::string written;
  server->requestThumbnail(subAsset, 128,
                           [&](const std::string &path) { written = path; });
  server->update(); // drain the main-thread job
  if (written.empty()) {
    fs::remove_all(dir);
    PhEngine::instance().finalize();
    GTEST_SKIP() << "offscreen render unavailable";
  }

  PhImage thumbnail;
  PhReadImage(written, thumbnail);
  EXPECT_TRUE(thumbnail.isValid());
  EXPECT_GT(thumbnail.getPixel(64, 64).a, 0.5f);

  fs::remove_all(dir);
  PhEngine::instance().finalize();
}

// An asset nobody has opened is addressed by its id like any live object, and
// what the engine knows (its plugins, its physics backends) by naming the
// subsystem that holds it. No tool per question.
TEST(PhAssetObjectTool, ReadsAnUnopenedModelAndTheEnginesServices) {
  if (!PhEngine::instance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  const auto dir = fs::temp_directory_path() / "ph_asset_object_tool_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  const fs::path objPath = dir / "cube.obj";
  {
    std::ofstream obj(objPath);
    obj << "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\n"
           "v -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\n"
           "f 1 2 3\nf 1 3 4\nf 5 7 6\nf 5 8 7\n"
           "f 1 5 6\nf 1 6 2\nf 2 6 7\nf 2 7 3\n"
           "f 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n";
  }
  PhAsset model;
  model.id = "asset-object-tool-model";
  model.typeName = "SceneContainer3dResource";
  model.mode = PhAssetMode::Copy;
  model.source = PhFilePath::toUtf8(objPath);
  const fs::path assetPath = dir / "cube.asset";
  ASSERT_TRUE(model.save(PhFilePath::toUtf8(assetPath)));
  auto *as = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_TRUE(as && as->loadAsset(PhFilePath::toUtf8(assetPath)));

  PhToolCatalog catalog;
  catalog.installReflectionTools();

  // Not opened above: reading it opens it.
  const auto resources = catalog.call(
      "object_get",
      PhArchive::object({{"object", model.id}, {"property", "resources"}}));
  ASSERT_TRUE(resources.isArray()) << resources.toJson();
  std::string meshId;
  for (const auto &entry : resources.elements())
    if (entry.value("typeName", std::string()) == "Mesh3dResource")
      meshId = entry.value("id", std::string());
  // The id a mesh reference takes: the container's, then the local one.
  ASSERT_EQ(meshId.rfind(model.id + "#", 0), 0u) << resources.toJson();

  const auto bounds = catalog.call(
      "object_get",
      PhArchive::object({{"object", meshId}, {"property", "bounds"}}));
  EXPECT_FLOAT_EQ(bounds["size"]["x"].as<float>(), 2.0f) << bounds.toJson();
  EXPECT_FLOAT_EQ(bounds["size"]["z"].as<float>(), 2.0f);

  const auto plugins = catalog.call(
      "object_call", PhArchive::object({{"subsystem", "PluginServer"},
                                        {"method", "plugins"}}));
  ASSERT_TRUE(plugins.isArray()) << plugins.toJson();
  if (!plugins.empty()) {
    const std::string id = plugins[0].value("id", std::string());
    EXPECT_TRUE(plugins[0]["state"].isString()) << plugins[0].toJson();
    const auto info = catalog.call(
        "object_call", PhArchive::object({{"subsystem", "PluginServer"},
                                          {"method", "pluginInfo"},
                                          {"args", PhArchive::array({id})}}));
    EXPECT_EQ(info.value("id", std::string()), id) << info.toJson();
  }

  const auto providers = catalog.call(
      "engine_call_function",
      PhArchive::object({{"module", "Physics"}, {"function", "providers"}}));
  ASSERT_TRUE(providers.isArray()) << providers.toJson();
  for (const auto &provider : providers.elements()) {
    EXPECT_TRUE(provider["name"].isString()) << provider.toJson();
    EXPECT_TRUE(provider["features"].isArray()) << provider.toJson();
  }

  // Sound devices answer the same way: one record each, carrying the id the
  // output-device setting takes. Empty on a machine with no sound card.
  const auto outputs = catalog.call(
      "object_call", PhArchive::object({{"subsystem", "AudioServer"},
                                        {"method", "outputDevices"}}));
  ASSERT_TRUE(outputs.isArray()) << outputs.toJson();
  for (const auto &device : outputs.elements()) {
    EXPECT_FALSE(device.value("id", std::string()).empty()) << device.toJson();
    EXPECT_TRUE(device["name"].isString()) << device.toJson();
    EXPECT_TRUE(device["channels"].isNumber()) << device.toJson();
    EXPECT_TRUE(device["isDefault"].isBool()) << device.toJson();
  }

  fs::remove_all(dir);
  PhEngine::instance().finalize();
}

// GPU smoke test: saves a 3D scene with a cube mesh node and renders its
// thumbnail through the framing camera. Skips when no GPU/display.
TEST(PhPreviewScene, RendersSavedScene) {
  if (!PhEngine::instance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  const auto dir = fs::temp_directory_path() / "ph_thumbnail_scene_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  PhFilePath::setCacheRoot(dir / "cache");

  // The scene carries its own camera, so openScene renders from it (rather
  // than framing). Geometry rendering is covered by the mesh/container tests;
  // here we verify the .scene load → render → encode path end to end.
  const fs::path scenePath = dir / "test.scene";
  {
    PhScene3d scene;
    auto cameraNodeOwned = std::make_unique<PhNode3d>("Camera");
    auto *cameraNode = cameraNodeOwned.get();
    cameraNode->transform().setPosition(PhVector3f(0.0f, 0.0f, 3.0f));
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setResolution({512, 512});
    camera->setPerspective(45.0f, 0.1f, 100.0f);
    cameraNode->addComponent(camera);
    scene.rootNode()->addChild(std::move(cameraNodeOwned));
    scene.setRuntimeCamera(camera.get());
    ASSERT_TRUE(
        PhScene3dArchive::saveToFile(scene, PhFilePath::toUtf8(scenePath)));
  }

  PhAsset asset;
  asset.id = "thumbnail-scene-test-asset";
  asset.typeName = "Scene3d";
  asset.mode = PhAssetMode::Copy;
  asset.source = PhFilePath::toUtf8(scenePath);

  auto *server = PhEngine::instance().findSubsystem<PhPreviewServer>();
  ASSERT_TRUE(server && server->supports(asset));

  std::string written;
  server->requestThumbnail(asset, 128,
                           [&](const std::string &path) { written = path; });
  server->update(); // drain the main-thread job
  if (written.empty()) {
    fs::remove_all(dir);
    PhEngine::instance().finalize();
    GTEST_SKIP() << "offscreen render unavailable";
  }

  PhImage thumbnail;
  PhReadImage(written, thumbnail);
  EXPECT_TRUE(thumbnail.isValid());
  EXPECT_EQ(thumbnail.width(), 128);

  fs::remove_all(dir);
  PhEngine::instance().finalize();
}

// GPU smoke test: saves a 2D scene with a colored canvas and renders its
// thumbnail. Skips when no GPU/display.
TEST(PhPreviewSceneComposite, RendersSavedScene) {
  if (!PhEngine::instance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  const auto dir =
      fs::temp_directory_path() / "ph_thumbnail_sceneComposite_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  PhFilePath::setCacheRoot(dir / "cache");

  const fs::path scenePath = dir / "test2d.scene";
  {
    PhSceneComposite scene;
    auto canvasNodeOwned = std::make_unique<PhLayer>("Canvas");
    auto *canvasNode = canvasNodeOwned.get();
    canvasNode->setSize({1920.0f, 1080.0f});
    canvasNode->addComponent(std::make_shared<PhCanvasLayerComponent>());
    auto shape = std::make_shared<PhShapeLayerComponent>();
    shape->setFillColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
    auto *bar = canvasNode->addChild(std::make_unique<PhLayer>("Bar"));
    bar->setSize({960.0f, 540.0f});
    bar->addComponent(shape);
    bar->addComponent(std::make_shared<PhRendererLayerComponent>());
    scene.rootLayer()->addChild(std::move(canvasNodeOwned));
    ASSERT_TRUE(PhSceneCompositeArchive::saveToFile(
        scene, PhFilePath::toUtf8(scenePath)));
  }

  PhAsset asset;
  asset.id = "thumbnail-sceneComposite-test-asset";
  asset.typeName = "SceneComposite";
  asset.mode = PhAssetMode::Copy;
  asset.source = PhFilePath::toUtf8(scenePath);

  auto *server = PhEngine::instance().findSubsystem<PhPreviewServer>();
  ASSERT_TRUE(server && server->supports(asset));

  std::string written;
  server->requestThumbnail(asset, 128,
                           [&](const std::string &path) { written = path; });
  server->update(); // drain the main-thread job
  if (written.empty()) {
    fs::remove_all(dir);
    PhEngine::instance().finalize();
    GTEST_SKIP() << "offscreen render unavailable";
  }

  PhImage thumbnail;
  PhReadImage(written, thumbnail);
  EXPECT_TRUE(thumbnail.isValid());
  EXPECT_EQ(thumbnail.width(), 128);
  EXPECT_NEAR(thumbnail.getPixel(64, 64).r, 1.0f, 0.05f) << "the shape in it";
  EXPECT_NEAR(thumbnail.getPixel(16, 64).r, 0.0f, 0.05f);

  fs::remove_all(dir);
  PhEngine::instance().finalize();
}

// GPU smoke test: clears a render texture to a known color and reads it back
// through acquireImage(). Skips when no GPU/display.
TEST(PhRenderTextureReadback, AcquiresClearedColor) {
  if (!PhEngine::instance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device()) {
    PhEngine::instance().finalize();
    GTEST_SKIP() << "no GPU device";
  }

  auto texture = std::make_shared<PhRenderTextureResource>();
  texture->setSize(64, 64);
  texture->enable(); // self-enabled: creates the color target

  PhGpuTexture *color = texture->colorTarget();
  ASSERT_TRUE(color && color->isValid());

  // Clear the target to a known green via a render pass.
  {
    auto cb = gs->device()->acquireCommandBuffer();
    ASSERT_TRUE(cb && cb->isValid());
    PhGpuColorTargetInfo target;
    target.texture = color;
    target.clearColor = PhColor(0.0f, 1.0f, 0.0f, 1.0f);
    target.clear = true;
    target.store = true;
    ASSERT_TRUE(cb->beginRenderPass(&target, 1, nullptr));
    cb->endRenderPass();
    ASSERT_TRUE(cb->submit());
  }

  auto image = texture->acquireImage();
  ASSERT_TRUE(image && image->isValid());
  EXPECT_EQ(image->width(), 64);
  EXPECT_EQ(image->height(), 64);
  const PhColor center = image->getPixel(32, 32);
  EXPECT_NEAR(center.g, 1.0f, 0.05f);
  EXPECT_NEAR(center.r, 0.0f, 0.05f);

  texture->disable();
  PhEngine::instance().finalize();
}

// PreviewServer.thumbnail, called through object_call, renders an image asset
// and the tool sends it as an MCP image block (base64 PNG) beside the text.
// Skips when no GPU/display.
TEST(PhAssetThumbnailTool, ReturnsImageContent) {
  if (!PhEngine::instance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  const auto dir = fs::temp_directory_path() / "ph_asset_tool_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  PhFilePath::setCacheRoot(dir / "cache");

  const fs::path pngPath = dir / "tex.png";
  PhWriteImage(PhFilePath::toUtf8(pngPath),
               *PhImage::createSolid(48, 48, PhColor(1.0f, 0.0f, 0.0f)));

  PhAsset asset;
  asset.id = "asset-tool-test";
  asset.typeName = "ImageTextureResource";
  asset.mode = PhAssetMode::Copy;
  asset.source = PhFilePath::toUtf8(pngPath);
  asset.originalName = "tex";
  const fs::path assetPath = dir / "tex.asset";
  ASSERT_TRUE(asset.save(PhFilePath::toUtf8(assetPath)));

  auto *as = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_TRUE(as && as->loadAsset(PhFilePath::toUtf8(assetPath)));

  PhToolCatalog catalog;
  catalog.installReflectionTools();

  // The asset server lists the registered asset, reached by name.
  const auto list = catalog.call(
      "object_call", PhArchive::object({{"subsystem", "AssetServer"},
                                        {"method", "allAssets"}}));
  ASSERT_TRUE(list.isArray()) << list.toJson();
  bool found = false;
  for (const auto &a : list.elements())
    if (a.value("id", std::string()) == asset.id)
      found = true;
  EXPECT_TRUE(found) << list.toJson();

  // The preview by id → the JSON marks where the image stood, and the image
  // follows as its own block.
  const auto result = catalog.call(
      "object_call",
      PhArchive::object({{"subsystem", "PreviewServer"},
                         {"method", "thumbnail"},
                         {"kwargs", PhArchive::object({{"asset", asset.id},
                                                       {"size", 64}})}}));
  ASSERT_TRUE(result.has("content") && result["content"].isArray())
      << result.toJson();
  ASSERT_EQ(result["content"].size(), 2u);
  const auto text =
      PhArchive::fromJson(result["content"][0].value("text", "{}"));
  EXPECT_EQ(text["$image"]["attached"], 1) << text.toJson();
  EXPECT_GT(text["$image"].value("width", 0), 0) << text.toJson();
  const auto &block = result["content"][1];
  EXPECT_EQ(block.value("type", std::string()), "image");
  EXPECT_EQ(block.value("mimeType", std::string()), "image/png");
  EXPECT_FALSE(block.value("data", std::string()).empty());

  fs::remove_all(dir);
  PhEngine::instance().finalize();
}

// GPU smoke test: renders a red PBR material on the preview sphere. Skips
// when no GPU/display.
TEST(PhPreviewMaterial, RendersMaterialBall) {
  if (!PhEngine::instance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  bool rendered = false;
  {
    // The preview's renderer holds GPU pipelines and textures, so it has to go
    // before the device does: finalizing with it still alive handed them back
    // to a destroyed device -- a use-after-free that only corrupted the heap
    // badly enough to crash when the machine was busy.
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 0.0f, 0.0f));

    PhMaterial3dPreview preview;
    if (auto frame = preview.render(material, 128)) {
      rendered = true;
      EXPECT_EQ(frame->width(), 128);
      // The sphere must cover the image center with opaque, reddish pixels.
      const PhColor center = frame->getPixel(64, 64);
      EXPECT_GT(center.a, 0.5f);
      EXPECT_GT(center.r, center.b);
    }
  }

  PhEngine::instance().finalize();
  if (!rendered)
    GTEST_SKIP() << "offscreen render unavailable";
}

// An emitter is shown at the moment that says most, wherever its particles go
// by then, and an edit shows without opening it again.
TEST(PhPreviewParticles, TheStillShowsThemWhereverTheyGo) {
  if (!PhEngine::instance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  bool rendered = false;
  {
    auto particles = std::make_shared<PhParticleResource>();
    PhParticleSettings settings;
    settings.rate = 2000.0f;
    settings.lifetime = {2.0f, 6.0f}; // more steps than one frame takes
    settings.speed = {20.0f, 30.0f};  // far off in a view a metre wide
    settings.size = {4.0f, 4.0f};
    settings.color = settings.colorTo = PhColor(1.0f, 0.0f, 0.0f);
    particles->setSettings(settings);

    PhScene3dPreview preview;
    ASSERT_TRUE(preview.openParticles(particles));
    EXPECT_DOUBLE_EQ(preview.stillTime(), 6.0);
    EXPECT_DOUBLE_EQ(preview.duration(), 12.0);
    const auto brightness = [](const PhImage &image) {
      PhColor sum(0.0f, 0.0f, 0.0f, 0.0f);
      for (int y = 0; y < image.height(); y += 4)
        for (int x = 0; x < image.width(); x += 4) {
          const PhColor pixel = image.getPixel(x, y);
          sum.r += pixel.r;
          sum.g += pixel.g;
        }
      return sum;
    };
    if (auto frame = preview.render(128)) {
      rendered = true;
      const PhColor red = brightness(*frame);
      EXPECT_GT(red.r, 4.0f * red.g);
      EXPECT_GT(frame->getPixel(0, 0).a, 0.99f);

      settings.color = settings.colorTo = PhColor(0.0f, 1.0f, 0.0f);
      particles->setSettings(settings);
      preview.setTime(preview.stillTime());
      frame = preview.render(128);
      ASSERT_NE(frame, nullptr);
      const PhColor green = brightness(*frame);
      EXPECT_GT(green.g, 4.0f * green.r);

      // Before any is born there is only the ground.
      preview.setTime(0.0);
      frame = preview.render(128);
      ASSERT_NE(frame, nullptr);
      EXPECT_LT(brightness(*frame).g, 0.3f * green.g);
    }
  }

  PhEngine::instance().finalize();
  if (!rendered)
    GTEST_SKIP() << "offscreen render unavailable";
}

// ── Provider unification ────────────────────────────────────────────────────

namespace {

// One provider answers both questions: which viewer, and what the static image
// looks like. Registering it is the only step needed to make a type
// previewable.
class SurfaceProvider : public PhPreviewProvider {
public:
  uint32_t bumpedVersion = 1;

  std::string surface() const override { return "gauge"; }
  uint32_t version() const override { return bumpedVersion; }
  std::shared_ptr<PhImage> generate(const PhAsset &, const std::string &,
                                    int size) override {
    return PhImage::createSolid(size, size, PhColor(1.0f, 0.0f, 1.0f));
  }
};

// A live-only family: declares a viewer, renders nothing offline.
class LiveOnlyProvider : public PhPreviewProvider {
public:
  std::string surface() const override { return "gauge-live"; }
};

} // namespace

TEST_F(PhPreviewTest, ProviderAnswersSurfaceAndStaticRender) {
  PhAsset asset = makeImageAsset(32, 32);
  asset.typeName = "GaugeResource";
  // With no provider bound the surface falls back to the static image viewer.
  EXPECT_EQ(_server.previewSurfaceFor(asset), "image");

  _server.registerProvider("GaugeResource",
                           std::make_shared<SurfaceProvider>());
  EXPECT_EQ(_server.previewSurfaceFor(asset), "gauge");
  EXPECT_TRUE(_server.supports(asset));

  const std::string written = generate(asset, 64);
  ASSERT_FALSE(written.empty());
  PhImage thumbnail;
  PhReadImage(written, thumbnail);
  EXPECT_TRUE(thumbnail.isValid());
}

// A family with no offline render still declares its viewer.
TEST_F(PhPreviewTest, LiveOnlyProviderDeclaresSurfaceWithoutRendering) {
  PhAsset asset = makeImageAsset(32, 32);
  asset.typeName = "GaugeStreamResource";
  _server.registerProvider("GaugeStreamResource",
                           std::make_shared<LiveOnlyProvider>());

  EXPECT_EQ(_server.previewSurfaceFor(asset), "gauge-live");
  EXPECT_TRUE(_server.supports(asset));
  // generate() returns null, so nothing is cached.
  EXPECT_TRUE(generate(asset, 64).empty());
  EXPECT_TRUE(_server.cachedPath(asset, 64).empty());
}

// The built-in providers declare the surfaces the property footer switches on.
TEST_F(PhPreviewTest, BuiltInSurfaces) {
  PhAsset asset = makeImageAsset(8, 8);
  auto surfaceOf = [&](const char *typeName) {
    PhAsset a = asset;
    a.typeName = typeName;
    return _server.previewSurfaceFor(a);
  };
  EXPECT_EQ(surfaceOf("ImageTextureResource"), "image");
  EXPECT_EQ(surfaceOf("MovieResource"), "video");
  EXPECT_EQ(surfaceOf("AudioClipResource"), "audio");
  EXPECT_EQ(surfaceOf("FontResource"), "font");
  EXPECT_EQ(surfaceOf("Material3dResource"), "material");
  EXPECT_EQ(surfaceOf("LayerShaderResource"), "image");
  EXPECT_EQ(surfaceOf("ParticleResource"), "particles");
  EXPECT_EQ(surfaceOf("ParticleGraphResource"), "particles");
  EXPECT_EQ(surfaceOf("GeometryGraphResource"), "solid");
  EXPECT_EQ(surfaceOf("SceneContainer3dResource"), "scene3d");
  EXPECT_EQ(surfaceOf("MediaTextureResource"), "texture");
  // Types with no provider still get their declared surface from metadata.
  EXPECT_EQ(surfaceOf("WebCameraResource"), "media");
  EXPECT_EQ(surfaceOf("ScreenCaptureResource"), "media");
  EXPECT_EQ(surfaceOf("Mesh3dResource"), "mesh");
}

// Bumping a provider's version makes previously cached images unreachable, so a
// changed renderer never serves a stale picture.
TEST_F(PhPreviewTest, VersionBumpInvalidatesCachedImages) {
  auto provider = std::make_shared<SurfaceProvider>();
  _server.registerProvider("GaugeResource", provider);

  PhAsset asset = makeImageAsset(32, 32);
  asset.typeName = "GaugeResource";
  const std::string first = generate(asset, 64);
  ASSERT_FALSE(first.empty());
  EXPECT_EQ(_server.cachedPath(asset, 64), first);

  provider->bumpedVersion = 2;
  EXPECT_TRUE(_server.cachedPath(asset, 64).empty()); // v1 image unreachable

  const std::string second = generate(asset, 64);
  ASSERT_FALSE(second.empty());
  EXPECT_NE(second, first);
  EXPECT_EQ(_server.cachedPath(asset, 64), second);
}
