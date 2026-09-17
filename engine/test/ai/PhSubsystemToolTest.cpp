#include "PhCommandServer.hpp"
#include "PhEngine.hpp"
#include "PhGraphScene.hpp"
#include "PhMeta.hpp"
#include "PhNode3d.hpp"
#include "PhObject.hpp"
#include "PhPrimitiveMeshResources.hpp"
#include "PhReflection.hpp"
#include "PhScene3d.hpp"
#include "PhSceneServer.hpp"
#include "PhToolCatalog.hpp"
#include <gtest/gtest.h>
#include <memory>
#include <string>

// What the engine knows -- its scenes, its undo history, a mesh's size -- is
// reached through the generic tools by naming a subsystem or an object, not
// through a tool per question. These run that path end to end.
namespace {

using Json = PhToolCatalog::Json;

enum class PhToolTestMode { Quiet, Loud };

// A holder of a credential, the way a settings section holds an API key.
class PhToolTestVault : public PhObject {
public:
  std::string token = "sk-live";
  PhToolTestMode mode = PhToolTestMode::Loud;
};

struct SubsystemToolFixture {
  PhSceneServer *scenes = nullptr;
  PhCommandServer *commands = nullptr;
  std::shared_ptr<PhScene3d> scene = std::make_shared<PhScene3d>();
  PhToolCatalog catalog;
  std::string path = "scenes/subsystems.scene";

  SubsystemToolFixture() {
    auto &engine = PhEngine::getInstance();
    if (!engine.getSubsystem<PhSceneServer>())
      engine.registerSubsystem(std::make_unique<PhSceneServer>());
    if (!engine.getSubsystem<PhCommandServer>())
      engine.registerSubsystem(std::make_unique<PhCommandServer>());
    scenes = engine.getSubsystem<PhSceneServer>();
    commands = engine.getSubsystem<PhCommandServer>();
    scenes->initialize();
    commands->clear();
    scenes->registerScene(path, scene);
    catalog.installReflectionTools();
    catalog.installSceneTools();
  }
  ~SubsystemToolFixture() { scenes->unregisterScene(path); }

  Json call(const std::string &method, Json args = Json::object()) {
    return catalog.call("object_call", {{"subsystem", "SceneServer"},
                                        {"method", method},
                                        {"args", std::move(args)}});
  }
};

} // namespace

PH_REGISTRATION {
  PhEnum<PhToolTestMode>("ToolTestMode")
      .value("Quiet", PhToolTestMode::Quiet)
      .value("Loud", PhToolTestMode::Loud);
  PhType<PhToolTestVault>("ToolTestVault")
      .base_class<PhObject>()
      .property("token", &PhToolTestVault::token)
      .meta(PhMeta::Secret, true)
      .property("mode", &PhToolTestVault::mode);
}

TEST(PhSubsystemTool, ListsTheOpenScenesThroughTheSceneServer) {
  SubsystemToolFixture f;

  const Json scenes = f.call("getSceneInfos");
  ASSERT_TRUE(scenes.is_array()) << scenes.dump();
  const std::string id = f.scenes->getSceneId(f.path);
  const Json *found = nullptr;
  for (const auto &each : scenes)
    if (each.value("id", std::string()) == id)
      found = &each;
  ASSERT_NE(found, nullptr) << scenes.dump();
  // Enums come back as the names a caller writes, not their numbers.
  EXPECT_EQ((*found)["type"], "Scene3D");
  EXPECT_EQ((*found)["state"], "Stopped");
  EXPECT_TRUE(found->contains("currentFps"));
}

TEST(PhSubsystemTool, ReachesMembersOfASecondBase) {
  SubsystemToolFixture f;

  // SceneServer derives from PhSubsystem and then PhObject; "name" is
  // PhObject's, so it is read through the second base's address.
  f.scenes->setName("the scene server");
  EXPECT_EQ(f.catalog.call("object_get", {{"subsystem", "SceneServer"},
                                          {"property", "name"}}),
            "the scene server");
}

TEST(PhSubsystemTool, UndoesThroughTheCommandServer) {
  SubsystemToolFixture f;
  const std::string rootId = f.scene->getRootNode()->getId();

  f.catalog.call("command_execute",
                 {{"type", "CreateNode3dCommand"},
                  {"kwargs", {{"parent", rootId}, {"name", "Temporary"}}}});
  ASSERT_EQ(f.scene->getRootNode()->getChildren().size(), 1u);

  const Json description =
      f.catalog.call("object_describe", {{"subsystem", "CommandServer"}});
  bool offersUndo = false;
  for (const auto &method : description["methods"])
    offersUndo |= method.value("name", std::string()) == "undo";
  EXPECT_TRUE(offersUndo) << description.dump();

  f.catalog.call("object_call",
                 {{"subsystem", "CommandServer"}, {"method", "undo"}});
  EXPECT_TRUE(f.scene->getRootNode()->getChildren().empty());
}

TEST(PhSubsystemTool, AnUnknownSubsystemSaysWhatIsRunning) {
  SubsystemToolFixture f;
  try {
    f.catalog.call("object_call",
                   {{"subsystem", "NoSuchServer"}, {"method", "anything"}});
    FAIL() << "expected an error";
  } catch (const std::exception &e) {
    const std::string message = e.what();
    EXPECT_NE(message.find("NoSuchServer"), std::string::npos) << message;
    EXPECT_NE(message.find("SceneServer"), std::string::npos) << message;
  }
}

TEST(PhSubsystemTool, ReadsAMeshsGeometryAsProperties) {
  SubsystemToolFixture f;
  auto box = std::make_shared<PhBoxMesh3dResource>();
  box->setSize(PhVector3f(2.0f, 4.0f, 6.0f));
  box->load();

  const Json bounds = f.catalog.call(
      "object_get", {{"object", box->getId()}, {"property", "bounds"}});
  EXPECT_FLOAT_EQ(bounds["size"]["x"].get<float>(), 2.0f) << bounds.dump();
  EXPECT_FLOAT_EQ(bounds["size"]["y"].get<float>(), 4.0f);
  EXPECT_FLOAT_EQ(bounds["size"]["z"].get<float>(), 6.0f);
  EXPECT_FLOAT_EQ(bounds["center"]["y"].get<float>(), 0.0f);

  EXPECT_EQ(f.catalog.call("object_get", {{"object", box->getId()},
                                          {"property", "topology"}}),
            "Triangles");
  EXPECT_EQ(f.catalog.call("object_get", {{"object", box->getId()},
                                          {"property", "primitiveCount"}}),
            12);
}

TEST(PhSubsystemTool, NeverLetsASecretOut) {
  SubsystemToolFixture f;
  auto vault = std::make_shared<PhToolTestVault>();

  EXPECT_EQ(f.catalog.call("object_get",
                           {{"object", vault->getId()}, {"property", "token"}}),
            "<set>");
  const Json all =
      f.catalog.call("object_get_many", {{"object", vault->getId()}});
  EXPECT_EQ(all.dump().find("sk-live"), std::string::npos) << all.dump();
  EXPECT_EQ(all["mode"], "Loud");

  EXPECT_THROW(f.catalog.call("object_set", {{"object", vault->getId()},
                                             {"property", "token"},
                                             {"value", "sk-attacker"}}),
               std::runtime_error);
  EXPECT_EQ(vault->token, "sk-live");

  const Json description =
      f.catalog.call("object_describe", {{"object", vault->getId()}});
  EXPECT_EQ(description.dump().find("sk-live"), std::string::npos);
}

TEST(PhSubsystemTool, KeepsTheEnginesOwnMethodsToItself) {
  SubsystemToolFixture f;

  // Lifecycle, marked once on PhSubsystem and kept by SceneServer's override.
  try {
    f.call("initialize");
    FAIL() << "expected initialize to be refused";
  } catch (const std::exception &e) {
    EXPECT_NE(std::string(e.what()).find("engine itself"), std::string::npos)
        << e.what();
  }
  EXPECT_THROW(f.call("unregisterScene", Json::array({f.path})),
               std::runtime_error);
  EXPECT_TRUE(f.scenes->hasSceneId(f.scenes->getSceneId(f.path)));

  // Not offered either: a caller should not find what it may not call.
  bool listsInternal = false;
  bool listsPublic = false;
  const Json description =
      f.catalog.call("object_describe", {{"subsystem", "SceneServer"}});
  for (const auto &method : description["methods"]) {
    const std::string name = method.value("name", std::string());
    listsInternal |= name == "initialize" || name == "unregisterScene";
    listsPublic |= name == "getSceneInfos";
  }
  EXPECT_FALSE(listsInternal) << description.dump();
  EXPECT_TRUE(listsPublic) << description.dump();

  const Json type =
      f.catalog.call("engine_describe_type", {{"type", "SceneServer"}});
  EXPECT_EQ(type.dump().find("\"unregisterScene\""), std::string::npos);
}

// The whole tree in one call, and for a graph the ports a connection takes --
// read from the snapshot, not the live scene.
TEST(PhSubsystemTool, ReadsASceneTreeWithItsGraphPorts) {
  SubsystemToolFixture f;
  const std::string rootId = f.scene->getRootNode()->getId();
  f.catalog.call("command_execute",
                 {{"type", "CreateNode3dCommand"},
                  {"kwargs", {{"parent", rootId}, {"name", "Listed"}}}});

  const Json tree =
      f.call("getObjectDirectory", Json::array({f.scenes->getSceneId(f.path)}));
  EXPECT_EQ(tree["rootId"], rootId) << tree.dump();
  bool listed = false;
  for (const auto &object : tree["objects"])
    if (object["name"] == "Listed") {
      listed = true;
      EXPECT_EQ(object["kind"], "node3d");
      EXPECT_EQ(object["parentId"], rootId);
      EXPECT_TRUE(object["properties"].contains("position")) << object.dump();
    }
  EXPECT_TRUE(listed) << tree.dump();

  auto graph = std::make_shared<PhGraphScene>();
  const std::string graphPath = "scenes/subsystems.graph";
  f.scenes->registerScene(graphPath, graph);
  const std::string graphId = f.scenes->getSceneId(graphPath);
  f.catalog.call("command_execute",
                 {{"type", "CreateGraphNodeCommand"},
                  {"kwargs", {{"graph", graphId}, {"nodeType", "MathNode"}}}});

  const Json graphTree = f.call("getObjectDirectory", Json::array({graphId}));
  bool sawInput = false;
  for (const auto &object : graphTree["objects"])
    for (const auto &port : object["ports"]) {
      EXPECT_FALSE(port.value("id", std::string()).empty()) << port.dump();
      EXPECT_FALSE(port.value("name", std::string()).empty()) << port.dump();
      sawInput |= port["direction"] == "Input";
    }
  EXPECT_TRUE(sawInput) << graphTree.dump();
  f.scenes->unregisterScene(graphPath);

  EXPECT_THROW(f.call("getObjectDirectory", Json::array({"no-such-scene"})),
               std::runtime_error);
}
