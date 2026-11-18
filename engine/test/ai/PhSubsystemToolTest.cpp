#include "PhEngine.hpp"
#include "ai/PhToolCatalog.hpp"
#include "command/PhCommandServer.hpp"
#include "core/PhImage.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectRegistry.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "core/PhTensor.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPrimitiveMeshResources.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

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
    if (!engine.findSubsystem<PhSceneServer>())
      engine.registerSubsystem(std::make_unique<PhSceneServer>());
    if (!engine.findSubsystem<PhCommandServer>())
      engine.registerSubsystem(std::make_unique<PhCommandServer>());
    scenes = engine.findSubsystem<PhSceneServer>();
    commands = engine.findSubsystem<PhCommandServer>();
    scenes->initialize();
    commands->clear();
    scenes->registerScene(path, scene);
    catalog.installReflectionTools();
    catalog.installCommandTools();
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
                 {{"type", "CreateNodeCommand"},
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

// An agent's edit of an asset is the property panel's: one step to undo, and
// whatever uses the asset follows it. A direct write would be neither.
TEST(PhSubsystemTool, AnAssetSetFromOutsideIsOneEditToUndo) {
  SubsystemToolFixture f;
  auto box = std::make_shared<PhBoxMesh3dResource>();
  box->setSize(PhVector3f(1.0f, 1.0f, 1.0f));
  box->load();

  f.catalog.call("object_set",
                 {{"object", box->getId()},
                  {"property", "size"},
                  {"value", {{"x", 2.0}, {"y", 3.0}, {"z", 4.0}}}});
  EXPECT_EQ(box->getSize(), PhVector3f(2.0f, 3.0f, 4.0f));
  f.catalog.call("object_set_many",
                 {{"object", box->getId()},
                  {"values", {{"size", {{"x", 5.0}}}, {"name", "Boxy"}}}});
  EXPECT_EQ(box->getSize(), PhVector3f(5.0f, 3.0f, 4.0f));
  EXPECT_EQ(box->getName(), "Boxy");

  f.commands->undo(); // both of the second call
  EXPECT_EQ(box->getSize(), PhVector3f(2.0f, 3.0f, 4.0f));
  EXPECT_NE(box->getName(), "Boxy");
  f.commands->undo();
  EXPECT_EQ(box->getSize(), PhVector3f(1.0f, 1.0f, 1.0f));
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
                 {{"type", "CreateNodeCommand"},
                  {"kwargs", {{"parent", rootId}, {"name", "Listed"}}}});

  const Json tree =
      f.call("getObjectDirectory", Json::array({f.scenes->getSceneId(f.path)}));
  EXPECT_EQ(tree["rootId"], rootId) << tree.dump();
  bool listed = false;
  for (const auto &object : tree["objects"])
    if (object["name"] == "Listed") {
      listed = true;
      EXPECT_EQ(object["kind"], "node");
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

// What flows through a port is the port's value: an image comes back as an
// image beside the JSON, a tensor as its shape and statistics.
TEST(PhSubsystemTool, ReadsWhatFlowsThroughAPort) {
  SubsystemToolFixture f;
  auto graph = std::make_shared<PhGraphScene>();
  const std::string graphPath = "scenes/ports.graph";
  f.scenes->registerScene(graphPath, graph);
  const std::string graphId = f.scenes->getSceneId(graphPath);
  f.catalog.call("command_execute",
                 {{"type", "CreateGraphNodeCommand"},
                  {"kwargs", {{"graph", graphId}, {"nodeType", "MathNode"}}}});

  std::string portId;
  const Json tree = f.call("getObjectDirectory", Json::array({graphId}));
  for (const auto &object : tree["objects"])
    for (const auto &port : object["ports"])
      if (portId.empty())
        portId = port["id"];
  ASSERT_FALSE(portId.empty());
  auto *port = dynamic_cast<PhGraphPort *>(PhObjectRegistry::resolve(portId));
  ASSERT_TRUE(port);

  port->setValue(
      PhVariant(PhImage::createSolid(40, 20, PhColor(1.0f, 0.0f, 0.0f))));
  Json result =
      f.catalog.call("object_get", {{"object", portId}, {"property", "value"}});
  ASSERT_TRUE(result.contains("content")) << result.dump();
  ASSERT_EQ(result["content"].size(), 2u);
  const Json marker =
      Json::parse(result["content"][0]["text"].get<std::string>());
  EXPECT_EQ(marker["$image"]["attached"], 1) << marker.dump();
  EXPECT_EQ(marker["$image"]["width"], 40) << marker.dump();
  EXPECT_EQ(result["content"][1]["type"], "image");

  auto tensor = std::make_shared<PhTensor>(std::vector<int64_t>{2, 3});
  for (int i = 0; i < 6; ++i)
    tensor->floatData()[i] = static_cast<float>(i);
  port->setValue(PhVariant(tensor));
  result =
      f.catalog.call("object_get", {{"object", portId}, {"property", "value"}});
  EXPECT_EQ(result["$tensor"]["shape"], Json::array({2, 3})) << result.dump();
  EXPECT_EQ(result["$tensor"]["max"], 5.0) << result.dump();
  EXPECT_EQ(result["$tensor"]["mean"], 2.5) << result.dump();

  port->setValue(PhVariant());
  f.scenes->unregisterScene(graphPath);
}

// A mesh is drawn by calling it: the picture, the mapping from pixels back to
// local coordinates, and the surface under the pixels asked about.
TEST(PhSubsystemTool, ProjectsAMeshWithItsMapping) {
  SubsystemToolFixture f;
  // 2 wide (x), 1 tall (y), 4 deep (z), centered on the origin.
  auto resource = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(2.0f, 1.0f, 4.0f));
  const auto project = [&](Json kwargs) {
    return f.catalog.call("object_call", {{"object", resource->getId()},
                                          {"method", "project"},
                                          {"kwargs", std::move(kwargs)}});
  };
  const auto vec = [](double x, double y, double z) {
    return Json{{"x", x}, {"y", y}, {"z", z}};
  };

  Json kwargs = Json::object();
  kwargs["view"] = {{"direction", vec(0, -1, 0)}, {"size", 200}};
  kwargs["probes"] = Json::array({Json{{"x", 50}, {"y", 1}}});
  const Json result = project(kwargs);
  ASSERT_TRUE(result.contains("content")) << result.dump();
  ASSERT_EQ(result["content"].size(), 2u);
  const Json info =
      Json::parse(result["content"][0]["text"].get<std::string>());
  EXPECT_NEAR(info["pixelSize"].get<double>(), 0.02, 1e-6) << info.dump();
  ASSERT_EQ(info["probes"].size(), 1u) << info.dump();
  EXPECT_EQ(info["probes"][0]["hit"], true) << info.dump();
  EXPECT_NEAR(info["probes"][0]["position"]["y"].get<double>(), 0.5, 1e-3);
  EXPECT_EQ(result["content"][1]["type"], "image");

  // A region given by its corners is a box without also saying it exists.
  Json section = Json::object();
  section["view"] = {
      {"size", 100},
      {"region", {{"min", vec(-1, -0.5, -2)}, {"max", vec(1, 0.5, 0)}}}};
  const Json sectionResult = project(section);
  const Json sectionInfo =
      Json::parse(sectionResult["content"][0]["text"].get<std::string>());
  EXPECT_EQ(sectionInfo["region"]["max"]["z"], 0.0) << sectionInfo.dump();
}

// object_call both reads and edits, so whether a call needs approval is a
// question about the method it names, not the tool.
TEST(PhSubsystemTool, ACallThatOnlyReadsNeedsNoApproval) {
  SubsystemToolFixture f;
  const auto reads = [&](Json args) {
    return f.catalog.isReadOnly("object_call", args);
  };
  EXPECT_FALSE(f.catalog.isReadOnly("object_call"));
  EXPECT_TRUE(reads({{"subsystem", "SceneServer"}, {"method", "capture"}}));
  EXPECT_FALSE(reads({{"subsystem", "SceneServer"}, {"method", "startScene"}}));
  EXPECT_FALSE(reads({{"subsystem", "SceneServer"}, {"method", "noSuch"}}));
  EXPECT_FALSE(reads({{"subsystem", "NoSuchServer"}, {"method", "capture"}}));

  auto resource = std::make_shared<PhMesh3dResource>();
  EXPECT_TRUE(reads({{"object", resource->getId()}, {"method", "project"}}));
  EXPECT_FALSE(reads(
      {{"object", resource->getId()}, {"method", "prepareGpuResources"}}));
}

// The engine itself is named as a service is, and answers what only it knows:
// the project it runs and what it was started with. What it keeps for itself
// -- its lifecycle -- stays out of reach.
TEST(PhSubsystemTool, TheEngineIsNamedAsItsServicesAre) {
  SubsystemToolFixture f;

  const Json config = f.catalog.call(
      "object_call", {{"subsystem", "Engine"}, {"method", "getConfig"}});
  ASSERT_TRUE(config.is_object()) << config.dump();
  EXPECT_TRUE(config.contains("gpu")) << config.dump();
  EXPECT_TRUE(config.contains("display")) << config.dump();

  // Null while no project is open; its name and folders once one is.
  const Json project = f.catalog.call(
      "object_call", {{"subsystem", "Engine"}, {"method", "getProject"}});
  if (PhEngine::getInstance().getProject())
    EXPECT_TRUE(project.contains("name")) << project.dump();
  else
    EXPECT_TRUE(project.is_null()) << project.dump();

  EXPECT_THROW(f.catalog.call("object_call", {{"subsystem", "Engine"},
                                              {"method", "finalize"}}),
               std::runtime_error);
  const Json description =
      f.catalog.call("object_describe", {{"subsystem", "Engine"}});
  EXPECT_EQ(description.dump().find("\"finalize\""), std::string::npos)
      << description.dump();
  EXPECT_NE(description.dump().find("\"getConfig\""), std::string::npos)
      << description.dump();
}

// A caller that can only ask hears a signal by watching it: what was told
// waits in the watch until asked for, as the event's own fields.
TEST(PhSubsystemTool, AWatchHearsWhatASubsystemTells) {
  SubsystemToolFixture fixture;
  const Json watch =
      fixture.catalog.call("object_watch", {{"subsystem", "CommandServer"},
                                            {"signal", "historyChanged"}});
  ASSERT_TRUE(watch.contains("watch")) << watch.dump();
  EXPECT_EQ(watch["eventType"], "HistoryChangedEvent");
  const std::string id = watch["watch"];

  fixture.commands->clear();
  const Json heard = fixture.catalog.call("object_events", {{"watch", id}});
  ASSERT_EQ(heard["events"].size(), 1u) << heard.dump();
  EXPECT_EQ(heard["events"][0]["cursor"], 0);
  EXPECT_EQ(heard["events"][0]["size"], 0);
  EXPECT_EQ(heard["dropped"], 0);
  // Asked for, it is gone.
  EXPECT_TRUE(
      fixture.catalog.call("object_events", {{"watch", id}})["events"].empty());

  fixture.catalog.call("object_unwatch", {{"watch", id}});
  fixture.commands->clear();
  EXPECT_THROW(fixture.catalog.call("object_events", {{"watch", id}}),
               std::exception);
}

// wait_ms waits for the first event, so "until the scene opens" is one call.
TEST(PhSubsystemTool, AWatchCanWaitForTheNextEvent) {
  SubsystemToolFixture fixture;
  const std::string id = fixture.catalog.call(
      "object_watch",
      {{"subsystem", "CommandServer"}, {"signal", "historyChanged"}})["watch"];
  std::thread teller([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    fixture.commands->clear();
  });
  const auto asked = std::chrono::steady_clock::now();
  const Json heard = fixture.catalog.call("object_events",
                                          {{"watch", id}, {"wait_ms", 10000}});
  teller.join();
  EXPECT_EQ(heard["events"].size(), 1u) << heard.dump();
  EXPECT_LT(std::chrono::steady_clock::now() - asked, std::chrono::seconds(5));
  fixture.catalog.call("object_unwatch", {{"watch", id}});
}

// A signal that is not there is named among the ones that are.
TEST(PhSubsystemTool, AnUnknownSignalSaysWhichThereAre) {
  SubsystemToolFixture fixture;
  try {
    fixture.catalog.call("object_watch",
                         {{"subsystem", "SceneServer"}, {"signal", "nope"}});
    FAIL() << "watched a signal that does not exist";
  } catch (const std::exception &e) {
    EXPECT_NE(std::string(e.what()).find("opened"), std::string::npos)
        << e.what();
  }
}

// The tool that waits runs on the caller's thread: on the engine's, waiting
// would stop everything it does.
TEST(PhSubsystemTool, OnlyTheWaitingToolRunsOffTheEnginesThread) {
  SubsystemToolFixture fixture;
  ASSERT_NE(fixture.catalog.find("object_events"), nullptr);
  EXPECT_TRUE(fixture.catalog.find("object_events")->anyThread);
  EXPECT_FALSE(fixture.catalog.find("object_watch")->anyThread);
  EXPECT_FALSE(fixture.catalog.find("object_call")->anyThread);
}
