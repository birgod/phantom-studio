#include "scene/3d/PhFileImporter3d.hpp"
#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <asset/PhAssetServer.hpp>
#include <graph/PhGraphNode.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/3d/PhGaussianSplatResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPointCloudResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <resource/media/PhMovieResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <resource/vector/PhLottieResource.hpp>
#include <resource/vector/PhSvgResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhGaussianSplatRendererComponent3d.hpp>
#include <scene/3d/components/PhGeometryGraphComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhPointCloudRendererComponent3d.hpp>
#include <scene/3d/components/PhSolidComponent3d.hpp>
#include <scene/3d/components/PhSvgComponent3d.hpp>
#include <scene/PhDropServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhLottieLayerComponent.hpp>
#include <scene/composite/components/PhMediaPlayerLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSpriteLayerComponent.hpp>
#include <scene/composite/components/PhSvgLayerComponent.hpp>

#include <filesystem>
#include <fstream>
#include <memory>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

PhDropPayload assetPayload(const char *path, const char *typeName) {
  PhDropPayload payload;
  payload.kind = PhDropPayload::Kind::Asset;
  payload.path = path;
  payload.typeName = typeName;
  return payload;
}

class DropTestGraphNode : public PhGraphNode {};

} // namespace

PH_REGISTRATION {
  PhType<DropTestGraphNode>("DropTestGraphNode")
      .constructor<>()
      .base<PhGraphNode>();
}

// An empty payload is never acceptable, whatever the target.
TEST(PhDropServerTest, RejectsEmptyPayloads) {
  PhDropServer drops;
  drops.initialize();
  const PhDropPayload empty;
  for (auto target : {PhDropTarget::Scene3d, PhDropTarget::SceneComposite,
                      PhDropTarget::SceneGraph, PhDropTarget::PropertySlot})
    EXPECT_FALSE(drops.canAccept(target, empty)) << "target accepted nothing";
}

// A reference slot takes a payload whose type matches (or derives from) the
// slot's declared type, and refuses anything else -- the check the drop UI
// previously did not have at all.
TEST(PhDropServerTest, PropertySlotEnforcesItsType) {
  PhDropServer drops;
  drops.initialize();

  PhDropSlot textureSlot;
  textureSlot.acceptedTypeName = "TextureResource";

  // Exact type and a subclass both fit.
  EXPECT_TRUE(drops.canAccept(PhDropTarget::PropertySlot,
                              assetPayload("/p/a.asset", "TextureResource"),
                              textureSlot));
  EXPECT_TRUE(drops.canAccept(
      PhDropTarget::PropertySlot,
      assetPayload("/p/a.asset", "ImageTextureResource"), textureSlot));

  // An unrelated resource does not.
  EXPECT_FALSE(drops.canAccept(PhDropTarget::PropertySlot,
                               assetPayload("/p/a.asset", "Mesh3dResource"),
                               textureSlot));

  // A slot with no declared type accepts anything.
  EXPECT_TRUE(drops.canAccept(PhDropTarget::PropertySlot,
                              assetPayload("/p/a.asset", "Mesh3dResource")));
}

// Prefabs and containers are what a 3D scene takes by default.
TEST(PhDropServerTest, Scene3dAcceptsPrefabsAndContainers) {
  PhDropServer drops;
  drops.initialize();

  EXPECT_TRUE(drops.canAccept(PhDropTarget::Scene3d,
                              assetPayload("/p/thing.prefab", "")));
  EXPECT_TRUE(drops.canAccept(
      PhDropTarget::Scene3d,
      assetPayload("/p/model.asset", "SceneContainer3dResource")));
  EXPECT_FALSE(
      drops.canAccept(PhDropTarget::Scene3d,
                      assetPayload("/p/tex.asset", "ImageTextureResource")));
}

// A 2D scene takes textures (they become sprites), media inputs (they become
// players) and prefabs.
TEST(PhDropServerTest, SceneCompositeAcceptsTexturesAndMedia) {
  PhDropServer drops;
  drops.initialize();

  EXPECT_TRUE(
      drops.canAccept(PhDropTarget::SceneComposite,
                      assetPayload("/p/tex.asset", "ImageTextureResource")));
  EXPECT_TRUE(drops.canAccept(PhDropTarget::SceneComposite,
                              assetPayload("/p/clip.asset", "MovieResource")));
  // A device with a picture is shown the way a media input is.
  EXPECT_TRUE(
      drops.canAccept(PhDropTarget::SceneComposite,
                      assetPayload("/p/cam.asset", "WebCameraResource")));
  EXPECT_FALSE(
      drops.canAccept(PhDropTarget::SceneComposite,
                      assetPayload("/p/pad.asset", "GamepadResource")));
  EXPECT_TRUE(drops.canAccept(PhDropTarget::SceneComposite,
                              assetPayload("/p/logo.asset", "SvgResource")));
  EXPECT_TRUE(drops.canAccept(PhDropTarget::Scene3d,
                              assetPayload("/p/logo.asset", "SvgResource")));
  EXPECT_TRUE(drops.canAccept(PhDropTarget::SceneComposite,
                              assetPayload("/p/thing.prefab", "")));
  EXPECT_FALSE(drops.canAccept(
      PhDropTarget::SceneComposite,
      assetPayload("/p/model.asset", "SceneContainer3dResource")));
}

// Registering a factory for a base type makes every subclass droppable, and a
// plugin's registration is what turns a target on.
TEST(PhDropServerTest, RegisteredFactoryEnablesATypeThroughItsBase) {
  PhDropServer drops;
  drops.initialize();

  const PhDropPayload payload =
      assetPayload("/p/mesh.asset", "ImageTextureResource");
  EXPECT_FALSE(drops.canAccept(PhDropTarget::Scene3d, payload));

  drops.register3d(
      "TextureResource",
      [](const PhDropPayload &, PhDropServer &) -> std::unique_ptr<PhNode3d> {
        return std::make_unique<PhNode3d>("from-factory");
      });
  EXPECT_TRUE(drops.canAccept(PhDropTarget::Scene3d, payload));

  auto outcome = drops.resolve(PhDropTarget::Scene3d, payload);
  ASSERT_TRUE(static_cast<bool>(outcome));
  ASSERT_NE(outcome.node3d, nullptr);
  EXPECT_EQ(outcome.node3d->name(), "from-factory");
}

// The graph scene is a target like any other: no built-in handler, so it
// rejects until something registers -- and needs no new API to support.
TEST(PhDropServerTest, GraphTargetIsDrivenByRegistration) {
  PhDropServer drops;
  drops.initialize();

  const PhDropPayload payload =
      assetPayload("/p/thing.asset", "ImageTextureResource");
  EXPECT_FALSE(drops.canAccept(PhDropTarget::SceneGraph, payload));
  EXPECT_FALSE(
      static_cast<bool>(drops.resolve(PhDropTarget::SceneGraph, payload)));

  drops.registerGraph("TextureResource",
                      [](const PhDropPayload &,
                         PhDropServer &) -> std::shared_ptr<PhGraphNode> {
                        return std::make_shared<DropTestGraphNode>();
                      });
  EXPECT_TRUE(drops.canAccept(PhDropTarget::SceneGraph, payload));

  auto outcome = drops.resolve(PhDropTarget::SceneGraph, payload);
  ASSERT_TRUE(static_cast<bool>(outcome));
  EXPECT_NE(outcome.graphNode, nullptr);
}

// A file importer claims raw files for the 3D scene by their extension, in any
// case.
TEST(PhDropServerTest, FileImporterClaimsAnExtension) {
  class MjcfImporter : public PhFileImporter3dInterface {
  public:
    const char *name() const override { return "test-mjcf"; }
    const std::vector<std::string> &extensions() const override {
      static const std::vector<std::string> extensions{"mjcf"};
      return extensions;
    }
    std::unique_ptr<PhNode3d> import(const PhDropPayload &,
                                     PhDropServer &) override {
      return std::make_unique<PhNode3d>("imported");
    }
  };

  PhDropServer drops;
  drops.initialize();

  const PhDropPayload payload = assetPayload("/p/robot.mjcf", "");
  EXPECT_FALSE(drops.canAccept(PhDropTarget::Scene3d, payload));
  EXPECT_FALSE(drops.hasFileImporter3d("mjcf"));

  PhFileImporters3d().add(std::make_shared<MjcfImporter>());
  EXPECT_TRUE(drops.hasFileImporter3d("MJCF"));
  EXPECT_TRUE(drops.canAccept(PhDropTarget::Scene3d, payload));
  const auto imported = drops.importFile3d("/p/ROBOT.MJCF");
  ASSERT_NE(imported, nullptr);
  EXPECT_EQ(imported->name(), "imported");

  PhFileImporters3d().remove("test-mjcf");
  EXPECT_FALSE(drops.hasFileImporter3d("mjcf"));
  EXPECT_FALSE(drops.canAccept(PhDropTarget::Scene3d, payload));
}

// Outcomes own what they produce, so a caller cannot leak a node by ignoring
// the result.
TEST(PhDropServerTest, OutcomeOwnsTheProducedNode) {
  PhDropServer drops;
  drops.initialize();
  drops.register2d(
      "TextureResource",
      [](const PhDropPayload &, PhDropServer &) -> std::unique_ptr<PhLayer> {
        return std::make_unique<PhLayer>("sprite");
      });

  PhDropSlot slot;
  slot.hasPosition = true;
  slot.position = PhVector2f(12.0f, 34.0f);
  auto outcome =
      drops.resolve(PhDropTarget::SceneComposite,
                    assetPayload("/p/tex.asset", "ImageTextureResource"), slot);

  ASSERT_NE(outcome.node2d, nullptr);
  EXPECT_EQ(outcome.node2d->position().x(), 12.0f);
  EXPECT_EQ(outcome.node2d->position().y(), 34.0f);
  // Destroying the outcome destroys the node; nothing to release by hand.
}

// What a 2D scene accepts it can also build: a layer whose source shows the
// dropped resource, a renderer to draw it, and the picture's own size -- or HD
// when the source cannot say before it opens.
TEST(PhDropServerTest, SceneCompositeDropBuildsALayer) {
  auto &engine = PhEngine::instance();
  if (!engine.initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";
  auto *rs = engine.findSubsystem<PhResourceServer>();
  ASSERT_NE(rs, nullptr);

  PhDropServer drops;
  drops.initialize();
  const auto objectPayload = [](const std::string &id, const char *typeName) {
    PhDropPayload payload;
    payload.kind = PhDropPayload::Kind::Object;
    payload.objectId = id;
    payload.typeName = typeName;
    return payload;
  };

  {
    auto target = rs->create<PhRenderTextureResource>("drop-layer-target");
    ASSERT_NE(target, nullptr);
    target->setSize(640, 360);
    auto outcome = drops.resolve(
        PhDropTarget::SceneComposite,
        objectPayload("drop-layer-target", "RenderTextureResource"));
    ASSERT_NE(outcome.node2d, nullptr);
    auto *sprite = outcome.node2d->getComponent<PhSpriteLayerComponent>();
    ASSERT_NE(sprite, nullptr);
    EXPECT_EQ(sprite->texture().get(), target.get());
    EXPECT_NE(outcome.node2d->getComponent<PhRendererLayerComponent>(),
              nullptr);
    EXPECT_EQ(outcome.node2d->size().x(), 640.0f);
    EXPECT_EQ(outcome.node2d->size().y(), 360.0f);
  }

  {
    // No file behind it, so no frame size to read.
    auto movie = rs->create<PhMovieResource>("drop-layer-movie");
    ASSERT_NE(movie, nullptr);
    auto outcome =
        drops.resolve(PhDropTarget::SceneComposite,
                      objectPayload("drop-layer-movie", "MovieResource"));
    ASSERT_NE(outcome.node2d, nullptr);
    auto *player = outcome.node2d->getComponent<PhMediaPlayerLayerComponent>();
    ASSERT_NE(player, nullptr);
    EXPECT_EQ(player->source().get(), movie.get());
    EXPECT_NE(outcome.node2d->getComponent<PhRendererLayerComponent>(),
              nullptr);
    EXPECT_EQ(outcome.node2d->size().x(), 1920.0f);
    EXPECT_EQ(outcome.node2d->size().y(), 1080.0f);
  }

  {
    const fs::path file = fs::temp_directory_path() / "PhDropServerTest.svg";
    std::ofstream(file) << "<svg xmlns='http://www.w3.org/2000/svg' "
                           "width='320' height='200'><rect width='9' "
                           "height='9'/></svg>";
    auto picture = std::dynamic_pointer_cast<PhSvgResource>(
        rs->createInternal("drop-layer-svg", [&] {
          auto made = std::make_shared<PhSvgResource>();
          made->loadSource(file.string());
          return made;
        }));
    ASSERT_NE(picture, nullptr);
    const auto payload = objectPayload("drop-layer-svg", "SvgResource");
    auto outcome = drops.resolve(PhDropTarget::SceneComposite, payload);
    ASSERT_NE(outcome.node2d, nullptr);
    auto *svg = outcome.node2d->getComponent<PhSvgLayerComponent>();
    ASSERT_NE(svg, nullptr);
    EXPECT_EQ(svg->picture().get(), picture.get());
    EXPECT_NE(outcome.node2d->getComponent<PhRendererLayerComponent>(),
              nullptr);
    EXPECT_EQ(outcome.node2d->size().x(), 320.0f);
    EXPECT_EQ(outcome.node2d->size().y(), 200.0f);

    auto solid = drops.resolve(PhDropTarget::Scene3d, payload);
    ASSERT_NE(solid.node3d, nullptr);
    auto *shown = solid.node3d->getComponent<PhSvgComponent3d>();
    ASSERT_NE(shown, nullptr);
    EXPECT_EQ(shown->picture().get(), picture.get());
    fs::remove(file);
  }

  {
    // A geometry graph by what it ends in.
    for (const bool isSolid : {false, true}) {
      const std::string id = isSolid ? "drop-solid" : "drop-geometry";
      auto graph = std::dynamic_pointer_cast<PhGeometryGraphResource>(
          rs->createInternal(id, [&] {
            auto made = std::make_shared<PhGeometryGraphResource>();
            made->setModel(PhArchive::parse(
                PhGeometryGraphResource::newFile(isSolid ? "Solid" : ""),
                PhArchive::Format::YAML));
            return made;
          }));
      ASSERT_NE(graph, nullptr);
      const auto payload = objectPayload(id.c_str(), "GeometryGraphResource");
      EXPECT_TRUE(drops.canAccept(PhDropTarget::Scene3d, payload, {}));
      auto outcome = drops.resolve(PhDropTarget::Scene3d, payload);
      ASSERT_NE(outcome.node3d, nullptr);
      auto *made = outcome.node3d->getComponent<PhGeometryGraphComponent3d>();
      auto *solid = outcome.node3d->getComponent<PhSolidComponent3d>();
      EXPECT_EQ(made != nullptr, !isSolid);
      EXPECT_EQ(solid != nullptr, isSolid);
      EXPECT_EQ(isSolid ? solid->graph().get() : made->graph().get(),
                graph.get());
      auto *renderer =
          outcome.node3d->getComponent<PhMeshRendererComponent3d>();
      ASSERT_EQ(renderer != nullptr, !isSolid) << "what draws the mesh";
      if (renderer)
        EXPECT_TRUE(renderer->getMaterialAt(0));
    }
  }

  {
    const fs::path file = fs::temp_directory_path() / "PhDropServerTest.json";
    std::ofstream(file) << R"({"v":"5.7.0","fr":30,"ip":0,"op":30,"w":320,)"
                           R"("h":200,"layers":[{"ty":4,"ip":0,"op":30,)"
                           R"("st":0,"ks":{},"shapes":[]}]})";
    auto animation = std::dynamic_pointer_cast<PhLottieResource>(
        rs->createInternal("drop-layer-lottie", [&] {
          auto made = std::make_shared<PhLottieResource>();
          made->loadSource(file.string());
          return made;
        }));
    ASSERT_NE(animation, nullptr);
    const auto payload = objectPayload("drop-layer-lottie", "LottieResource");
    EXPECT_TRUE(drops.canAccept(PhDropTarget::SceneComposite, payload));
    EXPECT_FALSE(drops.canAccept(PhDropTarget::Scene3d, payload));
    auto outcome = drops.resolve(PhDropTarget::SceneComposite, payload);
    ASSERT_NE(outcome.node2d, nullptr);
    auto *lottie = outcome.node2d->getComponent<PhLottieLayerComponent>();
    ASSERT_NE(lottie, nullptr);
    EXPECT_EQ(lottie->animation().get(), animation.get());
    EXPECT_NE(outcome.node2d->getComponent<PhRendererLayerComponent>(),
              nullptr);
    EXPECT_EQ(outcome.node2d->size().x(), 320.0f);
    EXPECT_EQ(outcome.node2d->size().y(), 200.0f);
    fs::remove(file);
  }

  engine.finalize();
}

// A "#<fragment>" names the subresource the container published under that id,
// "mesh:" included -- the 3D scene target reads that same fragment as an
// instancing hint, but that is a different question about the same descriptor.
// Answering this one with the container is what made a selected mesh show the
// container's properties (and its preview refuse to orbit).
TEST(PhDropServerTest, AFragmentResolvesToThePublishedSubresource) {
  auto &engine = PhEngine::instance();
  if (!engine.initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  const auto dir = fs::temp_directory_path() / "ph_drop_fragment_test";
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

  PhAsset owner;
  owner.id = "drop-fragment-test-asset";
  owner.typeName = "SceneContainer3dResource";
  owner.mode = PhAssetMode::Copy;
  owner.source = PhFilePath::toUtf8(objPath);
  const fs::path assetPath = dir / "cube.asset";
  ASSERT_TRUE(owner.save(PhFilePath::toUtf8(assetPath)));

  auto *as = engine.findSubsystem<PhAssetServer>();
  auto *rs = engine.findSubsystem<PhResourceServer>();
  ASSERT_TRUE(as && rs);
  ASSERT_TRUE(as->loadAsset(PhFilePath::toUtf8(assetPath)));
  ASSERT_NE(as->openAssetById(owner.id), nullptr);
  auto container = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      rs->findById(owner.id));
  ASSERT_TRUE(container && container->meshCount() > 0);

  PhDropServer drops;
  drops.initialize();

  PhDropPayload payload;
  payload.kind = PhDropPayload::Kind::Asset;
  payload.path = PhFilePath::toUtf8(assetPath);
  payload.typeName = "Mesh3dResource";
  payload.fragment = "mesh:" + container->meshes().front().id;

  auto resolved = drops.resolveResource(payload);
  ASSERT_NE(resolved, nullptr);
  EXPECT_NE(std::dynamic_pointer_cast<PhMesh3dResource>(resolved), nullptr)
      << "a mesh fragment resolved to something other than the mesh";

  // A fragment naming nothing the asset published is a hint about the asset
  // (a script's class row), so the asset's own resource is the answer.
  payload.fragment = "class:Whatever";
  EXPECT_EQ(drops.resolveResource(payload), container);

  // The whole of it is called what its asset is.
  payload.fragment.clear();
  payload.typeName = "SceneContainer3dResource";
  const PhDropOutcome whole = drops.resolve(PhDropTarget::Scene3d, payload);
  ASSERT_NE(whole.node3d, nullptr);
  EXPECT_EQ(whole.node3d->name(), "cube");

  fs::remove_all(dir);
  engine.finalize();
}

// A resource a 3D component shows (PhMeta::ShownBy) dropped into a 3D scene
// is a node with that component showing it: splats, points.
TEST(PhDropServerTest, AShownResourceBecomesANodeShowingIt) {
  auto &engine = PhEngine::instance();
  if (!engine.initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";
  auto *rs = engine.findSubsystem<PhResourceServer>();
  ASSERT_NE(rs, nullptr);
  PhDropServer drops;
  drops.initialize();
  const auto objectPayload = [](const std::string &id, const char *typeName) {
    PhDropPayload payload;
    payload.kind = PhDropPayload::Kind::Object;
    payload.objectId = id;
    payload.typeName = typeName;
    return payload;
  };

  auto splats = rs->create<PhGaussianSplatResource>("drop-splats");
  ASSERT_NE(splats, nullptr);
  const auto splatPayload =
      objectPayload("drop-splats", "GaussianSplatResource");
  EXPECT_TRUE(drops.canAccept(PhDropTarget::Scene3d, splatPayload));
  auto outcome = drops.resolve(PhDropTarget::Scene3d, splatPayload);
  ASSERT_NE(outcome.node3d, nullptr);
  auto *renderer =
      outcome.node3d->getComponent<PhGaussianSplatRendererComponent3d>();
  ASSERT_NE(renderer, nullptr);
  EXPECT_EQ(renderer->splats().get(), splats.get());

  auto cloud = rs->create<PhPointCloudResource>("drop-points");
  ASSERT_NE(cloud, nullptr);
  outcome = drops.resolve(PhDropTarget::Scene3d,
                          objectPayload("drop-points", "PointCloudResource"));
  ASSERT_NE(outcome.node3d, nullptr);
  auto *points =
      outcome.node3d->getComponent<PhPointCloudRendererComponent3d>();
  ASSERT_NE(points, nullptr);
  EXPECT_EQ(points->pointCloud().get(), cloud.get());
  engine.finalize();
}
