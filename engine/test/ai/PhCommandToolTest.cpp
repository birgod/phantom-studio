#include "PhEngine.hpp"
#include "ai/PhToolCatalog.hpp"
#include "command/PhCommandServer.hpp"
#include "graph/PhContainerNode.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <memory>

#include <gtest/gtest.h>

// Editing goes through the engine's own commands, reached by name: a command
// written tomorrow is usable the same day, and everything it does can be taken
// back. These run that path end to end.
namespace {

using Json = PhToolCatalog::Json;

struct CommandToolFixture {
  PhSceneServer *scenes = nullptr;
  PhCommandServer *commands = nullptr;
  std::shared_ptr<PhScene3d> scene = std::make_shared<PhScene3d>();
  PhToolCatalog catalog;
  std::string path = "scenes/commands.scene";

  CommandToolFixture() {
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
    catalog.installCommandTools();
  }
  ~CommandToolFixture() {
    scenes->unregisterScene(path);
    if (graph)
      scenes->unregisterScene(graphPath);
  }

  std::shared_ptr<PhGraphScene> graph;
  std::string graphPath = "scenes/commands.graph";

  // A graph scene, registered on demand: only the graph tests need one.
  PhGraphScene *openGraph() {
    if (!graph) {
      graph = std::make_shared<PhGraphScene>();
      scenes->registerScene(graphPath, graph);
    }
    return graph.get();
  }

  PhContainerNode *firstGroup() const {
    for (auto *node : graph->graph().getNodes())
      if (auto *group = dynamic_cast<PhContainerNode *>(node))
        return group;
    return nullptr;
  }

  PhNode3d *childNamed(const std::string &name) const {
    for (auto *child : scene->getRootNode()->getChildren())
      if (child->getName() == name)
        return child;
    return nullptr;
  }
};

} // namespace

TEST(PhCommandTool, CreatesAndUndoesThroughTheCommandItNames) {
  CommandToolFixture f;
  const std::string rootId = f.scene->getRootNode()->getId();

  f.catalog.call(
      "command_execute",
      Json::object({{"type", "CreateNodeCommand"},
                    {"kwargs",
                     Json::object({{"parent", Json::object({{"$ref", rootId}})},
                                   {"name", "Made"}})}}));

  PhNode3d *made = f.childNamed("Made");
  ASSERT_NE(made, nullptr);

  f.catalog.call(
      "command_execute",
      Json::object(
          {{"type", "AddComponentCommand"},
           {"kwargs", Json::object({{"node", made->getId()}, // a plain id
                                                             // works too
                                    {"componentType", "LightComponent3d"}})}}));
  EXPECT_NE(made->getComponent<PhLightComponent3d>(), nullptr);

  // Both steps come back, newest first.
  f.commands->undo();
  EXPECT_EQ(made->getComponent<PhLightComponent3d>(), nullptr);
  f.commands->undo();
  EXPECT_EQ(f.childNamed("Made"), nullptr);

  f.commands->redo();
  ASSERT_NE(f.childNamed("Made"), nullptr);

  // A parent by plain id, too: the reference type is a base (PhSceneNode).
  f.catalog.call(
      "command_execute",
      Json::object({{"type", "CreateNodeCommand"},
                    {"kwargs", Json::object({{"parent", rootId},
                                             {"name", "ByPlainId"}})}}));
  EXPECT_NE(f.childNamed("ByPlainId"), nullptr);
}

// Graph edits take the arguments a scene tool never had to carry: an enum, a
// list of ids, and defaults the caller leaves out.
TEST(PhCommandTool, CarriesEnumsListsAndDefaultsIntoGraphCommands) {
  CommandToolFixture f;
  PhGraphScene *graph = f.openGraph();
  const std::string graphId = graph->getId();

  for (int i = 0; i < 2; ++i)
    f.catalog.call(
        "command_execute",
        Json::object({{"type", "CreateGraphNodeCommand"},
                      {"kwargs", Json::object({{"graph", graphId},
                                               {"nodeType", "MathNode"}})}}));
  ASSERT_EQ(graph->graph().getNodes().size(), 2u);

  const std::string firstId = graph->graph().getNodes()[0]->getId();
  const std::string secondId = graph->graph().getNodes()[1]->getId();

  f.catalog.call(
      "command_execute",
      Json::object(
          {{"type", "GroupNodesCommand"},
           {"kwargs",
            Json::object({{"graph", graphId},
                          {"groupId", ""},
                          {"nodeIds", Json::array({firstId, secondId})}})}}));

  PhContainerNode *group = f.firstGroup();
  ASSERT_NE(group, nullptr);
  // Both named nodes moved in, rather than the none a lost list argument
  // would have grouped. (The group also holds its two interior anchors.)
  EXPECT_NE(group->container().findNode(firstId), nullptr);
  EXPECT_NE(group->container().findNode(secondId), nullptr);

  // The direction is named, and dataType / kind are left to their defaults.
  f.catalog.call(
      "command_execute",
      Json::object({{"type", "AddGroupSlotCommand"},
                    {"kwargs", Json::object({{"graph", graphId},
                                             {"groupId", group->getId()},
                                             {"direction", "Input"},
                                             {"name", "amount"}})}}));

  ASSERT_EQ(group->interfaceSlots().size(), 1u);
  const PhGraphInterfaceSlot &slot = group->interfaceSlots().front();
  EXPECT_EQ(slot.name, "amount");
  EXPECT_EQ(slot.direction, PhGraphPortDirection::Input);
  EXPECT_EQ(slot.kind, PhGraphPortKind::Data);
  EXPECT_EQ(slot.dataType, "any");

  f.commands->undo();
  EXPECT_TRUE(group->interfaceSlots().empty());
  f.commands->undo();
  EXPECT_EQ(f.firstGroup(), nullptr);
  EXPECT_EQ(graph->graph().getNodes().size(), 2u);
}

TEST(PhCommandTool, RefusesWhatIsNotACommandOrWillNotBuild) {
  CommandToolFixture f;
  const std::string rootId = f.scene->getRootNode()->getId();

  // A reflected type, but not an editing command.
  EXPECT_THROW(
      f.catalog.call("command_execute", Json::object({{"type", "Node3d"}})),
      std::runtime_error);
  EXPECT_THROW(f.catalog.call("command_execute",
                              Json::object({{"type", "NoSuchCommand"}})),
               std::runtime_error);
  // A command whose arguments do not add up.
  EXPECT_THROW(
      f.catalog.call(
          "command_execute",
          Json::object({{"type", "CreateNodeCommand"},
                        {"kwargs", Json::object({{"parent", rootId}})}})),
      std::runtime_error);
  EXPECT_THROW(
      f.catalog.call(
          "command_execute",
          Json::object({{"type", "CreateNodeCommand"},
                        {"kwargs", Json::object({{"parent", "no-such-id"},
                                                 {"name", "X"}})}})),
      std::runtime_error);
  EXPECT_EQ(f.childNamed("X"), nullptr);
}

// A wire the ports refuse is an error with the reason, not a success that
// made nothing -- the reflected path forwards the command's own check.
TEST(PhCommandTool, AConnectionThePortsRefuseIsAnError) {
  CommandToolFixture f;
  PhGraphScene *graph = f.openGraph();
  const std::string graphId = graph->getId();
  for (const char *type : {"TextNode", "MathNode"})
    f.catalog.call(
        "command_execute",
        Json::object({{"type", "CreateGraphNodeCommand"},
                      {"kwargs", Json::object({{"graph", graphId},
                                               {"nodeType", type}})}}));
  ASSERT_EQ(graph->graph().getNodes().size(), 2u);
  PhGraphNode *text = graph->graph().getNodes()[0];
  PhGraphNode *value = graph->graph().getNodes()[1];
  const std::string from = text->findOutput("out")->getId();
  const std::string to = value->findInput("a")->getId();
  const bool couldUndo = f.commands->canUndo();
  try {
    f.catalog.call("command_execute",
                   Json::object({{"type", "ConnectGraphCommand"},
                                 {"kwargs", Json::object({{"graph", graphId},
                                                          {"from", from},
                                                          {"to", to}})}}));
    ADD_FAILURE() << "a refused wire reported success";
  } catch (const std::exception &e) {
    EXPECT_NE(std::string(e.what()).find("string"), std::string::npos)
        << e.what();
  }
  EXPECT_TRUE(graph->graph().connectionsForNode(value).empty());
  EXPECT_EQ(f.commands->canUndo(), couldUndo) << "no step to undo";
}
