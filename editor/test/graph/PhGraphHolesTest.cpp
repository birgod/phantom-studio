// What a text with holes is written from, and the runs its values come from.

#include "graph/PhGraphHoles.hpp"

#include "PhEditor.hpp"
#include "graph/PhGraphRunView.hpp"
#include <command/PhCommandServer.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/nodes/graph/PhGraphInputNode.hpp>
#include <graph/nodes/graph/PhGraphOutputNode.hpp>
#include <graph/nodes/text/PhFormatTextNode.hpp>
#include "PhGraphAssetsTest.hpp"

#include <algorithm>

namespace {

const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::getInstance()), true);

constexpr const char *kOrder =
    R"({"order":{"name":"Ada","lines":[{"item":"Cup"}],"a}b":1,"note":null}})";

class PhGraphHolesTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    scene.setExecution(PhGraphExecution::OneShot);
    input = add<PhGraphInputNode>(scene);
    input->setInputs({"order (json)"});
    text = add<PhFormatTextNode>(scene);
    text->setFormat("");
    output = add<PhGraphOutputNode>(scene);
    output->setOutputs({"said"});
    wire(scene, text, "text", output, "said");
    wire(scene, input, "started", output, "finish");
  }

  std::string run(const char *given = kOrder) {
    const std::string id = workflows().startGraph(
        scene.graph(), *input, phValueFromJson(given).value_or(PhVariant()));
    EXPECT_TRUE(eventually([&] { return workflows().getRun(id).isOver(); }));
    return id;
  }

  QVariantMap candidate(const QString &label) const {
    for (const auto &entry : PhGraphHoles::candidates(*text, {}))
      if (entry.toMap().value("label").toString() == label)
        return entry.toMap();
    return {};
  }

  QVariantMap hole(const QString &format, int which = 0) const {
    return PhGraphHoles::describe(*text, format)
        .value("holes")
        .toList()
        .value(which)
        .toMap();
  }

  PhGraphScene scene;
  PhGraphInputNode *input = nullptr;
  PhFormatTextNode *text = nullptr;
  PhGraphOutputNode *output = nullptr;
};

TEST_F(PhGraphHolesTest, OffersWhatWasThereInTheLastRun) {
  EXPECT_EQ(candidate("Graph Input › order.name"), QVariantMap());
  run();
  const auto name = candidate("Graph Input › order.name");
  EXPECT_EQ(name.value("value").toString(), "Ada");
  EXPECT_EQ(name.value("hole").toString(), "order.name");
  EXPECT_EQ(
      candidate("Graph Input › order.lines[0].item").value("value").toString(),
      "Cup");
  EXPECT_EQ(candidate("Graph Input › order.note").value("value").toString(),
            "null");
  for (const auto &entry : PhGraphHoles::candidates(*text, {})) {
    const QString label = entry.toMap().value("label").toString();
    EXPECT_FALSE(label.contains("a}b")); // cannot be written in a hole
    EXPECT_FALSE(label.startsWith("Graph Output")); // comes after
    EXPECT_FALSE(label.startsWith("Format Text"));
  }
}

TEST_F(PhGraphHolesTest, ChoosingWritesAndWiresInOneStep) {
  run();
  auto &commands = PhEngine::getInstance().getSubsystem<PhCommandServer>();
  const auto name = candidate("Graph Input › order.name");
  const auto now = PhGraphHoles::insert(*text, commands, "format", "To {{na!",
                                        3, 7, name.value("port").toString(),
                                        name.value("path").toString());
  EXPECT_EQ(now.value("text").toString(), "To {{order.name}}!");
  EXPECT_EQ(now.value("cursor").toInt(), 17);
  EXPECT_EQ(text->getFormat(), "To {{order.name}}!");
  ASSERT_NE(text->findInput("order"), nullptr);
  EXPECT_EQ(scene.graph().connectionsForNode(text).size(), 2u);

  // Another member of the same value goes through the same wire.
  const auto item = candidate("Graph Input › order.lines[0].item");
  PhGraphHoles::insert(*text, commands, "format", now.value("text").toString(),
                       18, 18, item.value("port").toString(),
                       item.value("path").toString());
  EXPECT_EQ(text->getFormat(), "To {{order.name}}!{{order.lines[0].item}}");
  EXPECT_EQ(scene.graph().connectionsForNode(text).size(), 2u);

  commands.undo();
  commands.undo();
  EXPECT_EQ(text->getFormat(), "");
  EXPECT_EQ(text->findInput("order"), nullptr);
  commands.redo();
  EXPECT_EQ(text->getFormat(), "To {{order.name}}!");
  EXPECT_EQ(scene.graph().connectionsForNode(text).size(), 2u);
}

TEST_F(PhGraphHolesTest, TellsAHoleThatFindsNothing) {
  text->setFormat("{{order.name}}");
  EXPECT_EQ(hole("{{order.name}}").value("state").toString(), "unwired");
  wire(scene, input, "order", text, "order");
  EXPECT_EQ(hole("{{order.name}}").value("state").toString(), "unknown");
  run();
  const QString format = "{{order.name}} {{order.nme}}";
  EXPECT_EQ(hole(format).value("state").toString(), "ok");
  EXPECT_EQ(hole(format).value("source").toString(),
            "Graph Input › order.name");
  EXPECT_EQ(hole(format, 1).value("state").toString(), "missing");
  EXPECT_EQ(PhGraphHoles::describe(*text, "Hi {{order.name}}")
                .value("filled")
                .toString(),
            "Hi Ada");
}

TEST_F(PhGraphHolesTest, ReadsTheRunTheCanvasShows) {
  text->setFormat("{{order.name}}");
  wire(scene, input, "order", text, "order");
  const std::string first = run();
  run(R"({"order":{"name":"Bob"}})");
  PhGraphRunView view;
  view.setView(scene.graph().getId(), true, false, {});
  EXPECT_EQ(hole("{{order.name}}").value("value").toString(), "Bob");
  view.show(QString::fromStdString(first));
  EXPECT_EQ(hole("{{order.name}}").value("value").toString(), "Ada");
  view.followLatest();
  EXPECT_EQ(hole("{{order.name}}").value("value").toString(), "Bob");
}

} // namespace
