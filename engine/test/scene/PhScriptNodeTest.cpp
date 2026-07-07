#include "PhScriptNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphArchive.hpp"
#include "PhGraphConnection.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhResourceServer.hpp"
#include "PhScene2d.hpp"
#include "PhScene3d.hpp"
#include "PhScriptComponent2d.hpp"
#include "PhScriptComponent3d.hpp"
#include "PhScriptResource.hpp"
#include "PhScriptingLanguage.hpp"
#include "PhScriptingServer.hpp"
#include "PhTickNode.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
#include <map>
#include <memory>
#include <string>
#include <thread>

namespace {

class TestScriptLanguage : public PhScriptingLanguage {
public:
  const std::string &getName() override {
    static const std::string name = "script-node-test";
    return name;
  }

  const std::string &getExtension() override {
    static const std::string extension = ".pst";
    return extension;
  }

  PhScriptResult runString(const std::string &code) override {
    if (code == "fail") {
      PhScriptResult result = PhScriptResult::fail("requested failure");
      result.output = "before failure";
      result.error = "error stream";
      return result;
    }

    PhScriptResult result = PhScriptResult::ok();
    result.output = "ran: " + code;
    return result;
  }

  PhScriptResult runStringWithContext(const std::string &code,
                                      const PhScriptContext &context) override {
    lastContext = context;
    if (code == "context") {
      PhScriptResult result = PhScriptResult::ok();
      result.output = "context: " + context.value("nodeName").toString();
      return result;
    }
    if (code == "delta") {
      PhScriptResult result = PhScriptResult::ok();
      result.output = "delta: " + context.value("deltaTime").toString();
      return result;
    }
    if (code == "value") {
      PhScriptResult result = PhScriptResult::ok();
      result.value = int64_t(123);
      result.output = "value";
      return result;
    }
    return runString(code);
  }

  PhScriptCompletionResult complete(const std::string &code,
                                    int64_t cursor) override {
    PhScriptCompletion item;
    item.text = code + "Completion";
    item.display = "Completion";
    item.kind = "symbol";
    item.replacementStart = 0;
    item.replacementEnd = cursor;
    return PhScriptCompletionResult::ok({item});
  }

  void executeString(const std::string &code) override {
    PhScriptResult result = runString(code);
    if (!result.success)
      throw std::runtime_error(result.diagnostic);
  }

  void executeFile(const std::string &path) override { (void)runString(path); }

  PhScriptContext lastContext;
};

class ExecCounterNode : public PhGraphNode {
public:
  int count = 0;

  ExecCounterNode() {
    setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
    addExecInput("in");
  }

  void process() override { ++count; }
};

class PhScriptNodeTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::getInstance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }

  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    server = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
    ASSERT_NE(server, nullptr);
    language = std::make_shared<TestScriptLanguage>();
    server->registerLanguage(language);
  }

  void TearDown() override {
    if (server)
      server->unregisterLanguage(language->getName());
    language.reset();
  }

  PhScriptingServer *server = nullptr;
  std::shared_ptr<TestScriptLanguage> language;
};

bool waitForSuccess(PhScriptNode &node, bool expected) {
  for (int i = 0; i < 300; ++i) {
    node.process();
    auto outs = node.getOutputs();
    if (outs.size() > 1 && outs[1]->value().isValid() &&
        outs[1]->value().toBool() == expected)
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}

bool waitForDone(PhScriptNode &node) {
  for (int i = 0; i < 300; ++i) {
    node.process();
    auto outs = node.getOutputs();
    if (outs.size() > 6 && outs[6]->value().isValid() &&
        outs[6]->value().toInteger() > 0)
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}

std::string outputOf(PhScriptNode &node) {
  auto outs = node.getOutputs();
  return outs.size() > 3 ? outs[3]->value().toString() : std::string();
}

PhVariant valueOf(PhScriptNode &node) {
  auto outs = node.getOutputs();
  return outs.size() > 2 ? outs[2]->value() : PhVariant();
}

std::string errorOf(PhScriptNode &node) {
  auto outs = node.getOutputs();
  return outs.size() > 4 ? outs[4]->value().toString() : std::string();
}

std::string diagnosticOf(PhScriptNode &node) {
  auto outs = node.getOutputs();
  return outs.size() > 5 ? outs[5]->value().toString() : std::string();
}

int donePulseOf(PhScriptNode &node) {
  auto outs = node.getOutputs();
  return outs.size() > 6 ? static_cast<int>(outs[6]->value().toInteger()) : 0;
}

int failedPulseOf(PhScriptNode &node) {
  auto outs = node.getOutputs();
  return outs.size() > 7 ? static_cast<int>(outs[7]->value().toInteger()) : 0;
}

} // namespace

TEST_F(PhScriptNodeTest, RunsScriptAndPublishesResult) {
  PhScriptNode node;
  node.setLanguage(language->getName());
  node.setScript("hello");
  node.start();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForSuccess(node, true));
  EXPECT_EQ(outputOf(node), "ran: hello");
  EXPECT_TRUE(errorOf(node).empty());
  EXPECT_TRUE(diagnosticOf(node).empty());
  EXPECT_EQ(donePulseOf(node), 1);
  EXPECT_EQ(failedPulseOf(node), 0);

  node.stop();
}

TEST_F(PhScriptNodeTest, InputCodeOverridesScriptProperty) {
  PhScriptNode node;
  node.setLanguage(language->getName());
  node.setScript("property");
  node.start();

  auto inputs = node.getInputs();
  ASSERT_GT(inputs.size(), 1u);
  inputs[1]->setValue("input");
  inputs[0]->setValue("go");

  ASSERT_TRUE(waitForSuccess(node, true));
  EXPECT_EQ(outputOf(node), "ran: input");

  node.stop();
}

TEST_F(PhScriptNodeTest, ScriptResourceProvidesCodeAndLanguage) {
  auto resource = std::make_shared<PhScriptResource>();
  resource->setLanguage(language->getName());
  resource->setCode("resource");

  PhScriptNode node;
  node.setScript("property");
  node.setScriptResource(PhSharedRef<PhScriptResource>(resource));
  node.start();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForSuccess(node, true));
  EXPECT_EQ(outputOf(node), "ran: resource");

  node.stop();
}

TEST_F(PhScriptNodeTest, InputCodeOverridesScriptResource) {
  auto resource = std::make_shared<PhScriptResource>();
  resource->setLanguage(language->getName());
  resource->setCode("resource");

  PhScriptNode node;
  node.setScriptResource(PhSharedRef<PhScriptResource>(resource));
  node.start();

  auto inputs = node.getInputs();
  ASSERT_GT(inputs.size(), 1u);
  inputs[1]->setValue("input");
  inputs[0]->setValue("go");

  ASSERT_TRUE(waitForSuccess(node, true));
  EXPECT_EQ(outputOf(node), "ran: input");

  node.stop();
}

TEST_F(PhScriptNodeTest, ScriptResourceRunsAndCompletesThroughScriptingServer) {
  PhScriptResource resource;
  resource.setLanguage(language->getName());
  resource.setCode("resource");

  PhScriptResult result = resource.run();
  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_EQ(result.output, "ran: resource");

  PhScriptCompletionResult completions = resource.complete(3);
  ASSERT_TRUE(completions.success) << completions.diagnostic;
  ASSERT_EQ(completions.items.size(), 1u);
  EXPECT_EQ(completions.items.front().text, "resourceCompletion");
  EXPECT_EQ(completions.items.front().replacementEnd, 3);
}

TEST_F(PhScriptNodeTest, ScriptNodePassesExecutionContext) {
  PhScriptNode node;
  node.setLanguage(language->getName());
  node.setScript("context");
  node.setName("Context Node");
  node.start();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForSuccess(node, true));
  EXPECT_EQ(outputOf(node), "context: Context Node");
  EXPECT_EQ(language->lastContext.value("trigger").toString(), "go");
  EXPECT_EQ(language->lastContext.value("language").toString(),
            language->getName());

  node.stop();
}

TEST_F(PhScriptNodeTest, ScriptNodeRunsSynchronouslyWithContext) {
  PhScriptNode node;
  node.setLanguage(language->getName());
  node.setScript("value");
  node.getInputs()[0]->setValue("manual");

  PhScriptContext context;
  context.setValue("custom", "context-value");
  PhScriptResult result = node.runWithContext(context);
  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_EQ(result.value.toInteger(), 123);
  EXPECT_TRUE(node.lastSuccess());
  EXPECT_EQ(node.lastResult().value.toInteger(), 123);
  EXPECT_EQ(node.lastValue().toInteger(), 123);
  EXPECT_EQ(valueOf(node).toInteger(), 123);
  EXPECT_EQ(language->lastContext.value("trigger").toString(), "manual");
  EXPECT_EQ(language->lastContext.value("custom").toString(), "context-value");

  PhScriptResult inlineResult = node.runString("context", language->getName());
  ASSERT_TRUE(inlineResult.success) << inlineResult.diagnostic;
  EXPECT_EQ(inlineResult.output, "context: Script");
  EXPECT_EQ(node.lastOutput(), "context: Script");
  EXPECT_EQ(outputOf(node), "context: Script");

  auto *type = PhTypeRegistry::getTypeByName("PhScriptNode");
  ASSERT_NE(type, nullptr);
  EXPECT_NE(type->getProperty("lastResult"), nullptr);
  EXPECT_NE(type->getMethod("run"), nullptr);
  EXPECT_NE(type->getMethod("runWithContext"), nullptr);
  EXPECT_NE(type->getMethod("runString"), nullptr);
  EXPECT_NE(type->getMethod("runStringWithContext"), nullptr);
  EXPECT_NE(type->getMethod("execute"), nullptr);
}

TEST_F(PhScriptNodeTest, PublishesScriptValueResult) {
  PhScriptNode node;
  node.setLanguage(language->getName());
  node.setScript("value");
  node.start();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForSuccess(node, true));
  EXPECT_EQ(valueOf(node).toInteger(), 123);
  EXPECT_EQ(outputOf(node), "value");
  EXPECT_TRUE(node.lastSuccess());
  EXPECT_EQ(node.lastValue().toInteger(), 123);
  EXPECT_EQ(node.lastOutput(), "value");
  EXPECT_TRUE(node.lastError().empty());
  EXPECT_TRUE(node.lastDiagnostic().empty());

  node.stop();
}

TEST_F(PhScriptNodeTest, ScriptComponentPublishesLastValue) {
  PhScriptComponent2d component;
  component.setRunOnStart(false);
  component.setLanguage(language->getName());
  component.setScript("value");

  ASSERT_TRUE(component.execute()) << component.lastDiagnostic();
  EXPECT_TRUE(component.lastSuccess());
  EXPECT_EQ(component.lastValue().toInteger(), 123);
  EXPECT_EQ(component.lastOutput(), "value");
}

TEST_F(PhScriptNodeTest, ScriptNodePassesInputContext) {
  PhScriptNode node;
  node.setLanguage(language->getName());
  node.setScript("context");
  node.start();

  node.getInputs()[0]->setValue(int64_t(9));

  ASSERT_TRUE(waitForDone(node));
  EXPECT_EQ(language->lastContext.value("self").getRawPtr(), &node);
  EXPECT_EQ(language->lastContext.value("node").getRawPtr(), &node);
  EXPECT_EQ(language->lastContext.value("input_trigger").toInteger(), 9);
  EXPECT_EQ(language->lastContext.value("inputCount").toInteger(), 3);

  auto inputNames = language->lastContext.value("inputNames")
                        .getAs<std::vector<std::string>>();
  ASSERT_TRUE(inputNames);
  ASSERT_GE(inputNames->size(), 3u);
  EXPECT_EQ((*inputNames)[0], "trigger");
  EXPECT_EQ((*inputNames)[1], "code");
  EXPECT_EQ((*inputNames)[2], "language");

  auto inputValues = language->lastContext.value("inputValues")
                         .getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(inputValues);
  ASSERT_GE(inputValues->size(), 1u);
  EXPECT_EQ((*inputValues)[0].toInteger(), 9);

  auto inputRevisions = language->lastContext.value("inputRevisions")
                            .getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(inputRevisions);
  ASSERT_GE(inputRevisions->size(), 1u);
  EXPECT_GT((*inputRevisions)[0].toInteger(), 0);

  node.stop();
}

TEST_F(PhScriptNodeTest, PublishesFailureResult) {
  PhScriptNode node;
  node.setLanguage(language->getName());
  node.setScript("fail");
  node.start();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForDone(node));
  EXPECT_FALSE(node.getOutputs()[1]->value().toBool());
  EXPECT_EQ(outputOf(node), "before failure");
  EXPECT_EQ(errorOf(node), "error stream");
  EXPECT_EQ(diagnosticOf(node), "requested failure");
  EXPECT_EQ(donePulseOf(node), 1);
  EXPECT_EQ(failedPulseOf(node), 1);
  EXPECT_FALSE(node.lastSuccess());
  EXPECT_EQ(node.lastOutput(), "before failure");
  EXPECT_EQ(node.lastError(), "error stream");
  EXPECT_EQ(node.lastDiagnostic(), "requested failure");

  node.stop();
}

TEST_F(PhScriptNodeTest, DoneExecTriggersDownstreamNode) {
  PhGraphScene scene;
  auto tick = std::make_shared<PhTickNode>();
  auto script = std::make_shared<PhScriptNode>();
  auto counter = std::make_shared<ExecCounterNode>();
  script->setLanguage(language->getName());
  script->setScript("graph");

  auto *tickPtr = static_cast<PhTickNode *>(scene.addNode(tick));
  auto *scriptPtr = static_cast<PhScriptNode *>(scene.addNode(script));
  auto *counterPtr = static_cast<ExecCounterNode *>(scene.addNode(counter));

  ASSERT_NE(scene.connect(tickPtr->getOutputs()[0], scriptPtr->getInputs()[0]),
            nullptr);
  ASSERT_GT(scriptPtr->getOutputs().size(), 6u);
  ASSERT_NE(
      scene.connect(scriptPtr->getOutputs()[6], counterPtr->getInputs()[0]),
      nullptr);

  scene.start();
  for (int i = 0; i < 300 && counterPtr->count < 1; ++i) {
    scene.update(0.016);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  scene.stop();

  EXPECT_EQ(counterPtr->count, 1);
  EXPECT_EQ(outputOf(*scriptPtr), "ran: graph");
}

TEST_F(PhScriptNodeTest, GraphSceneCreatesNodesAndConnectionsByReflection) {
  PhGraphScene scene;

  auto *tick = dynamic_cast<PhTickNode *>(scene.createNode("PhTickNode"));
  ASSERT_NE(tick, nullptr);
  auto *script = dynamic_cast<PhScriptNode *>(scene.createNode("PhScriptNode"));
  ASSERT_NE(script, nullptr);
  EXPECT_EQ(scene.getNodeCount(), 2u);
  EXPECT_EQ(scene.findNode(tick->getId()), tick);
  EXPECT_EQ(scene.findNodeRecursive(script->getId()), script);
  EXPECT_EQ(scene.createNode("__missing_node_type__"), nullptr);

  auto *connection = scene.connectByPortNames(tick, "tick", script, "trigger");
  ASSERT_NE(connection, nullptr);
  EXPECT_TRUE(connection->isValid());
  EXPECT_EQ(connection->fromPort(), tick->findOutput("tick"));
  EXPECT_EQ(connection->toPort(), script->findInput("trigger"));
  EXPECT_EQ(scene.getConnectionCount(), 1u);
  EXPECT_EQ(scene.findConnection(connection->getId()), connection);
  EXPECT_EQ(scene.findPort(connection->fromPortId()), tick->findOutput("tick"));
  EXPECT_EQ(scene.connectionsForNode(script).size(), 1u);

  auto *graphSceneType = PhTypeRegistry::getTypeByName("PhGraphScene");
  ASSERT_NE(graphSceneType, nullptr);
  EXPECT_NE(graphSceneType->getProperty("nodes"), nullptr);
  EXPECT_NE(graphSceneType->getProperty("allNodes"), nullptr);
  EXPECT_NE(graphSceneType->getProperty("connections"), nullptr);
  EXPECT_NE(graphSceneType->getProperty("allConnections"), nullptr);
  EXPECT_NE(graphSceneType->getMethod("createNode"), nullptr);
  EXPECT_NE(graphSceneType->getMethod("connectByPortNames"), nullptr);

  auto *connectionType = PhTypeRegistry::getTypeByName("PhGraphConnection");
  ASSERT_NE(connectionType, nullptr);
  EXPECT_NE(connectionType->getProperty("fromPort"), nullptr);
  EXPECT_NE(connectionType->getProperty("toPort"), nullptr);
  EXPECT_NE(connectionType->getProperty("valid"), nullptr);
}

TEST_F(PhScriptNodeTest, GraphSceneDescribesAvailableNodeTypes) {
  PhGraphScene scene;

  const auto names = scene.getNodeTypeNames();
  EXPECT_NE(std::find(names.begin(), names.end(), "PhGraphNode"), names.end());
  EXPECT_NE(std::find(names.begin(), names.end(), "PhScriptNode"), names.end());
  EXPECT_NE(std::find(names.begin(), names.end(), "PhTickNode"), names.end());

  const auto script = scene.describeNodeType("PhScriptNode");
  ASSERT_FALSE(script.empty());
  EXPECT_EQ(script.at("typeName").toString(), "PhScriptNode");
  EXPECT_EQ(script.at("category").toString(), "Scripting");
  EXPECT_GT(script.at("inputCount").toInteger(), 0);
  EXPECT_GT(script.at("outputCount").toInteger(), 0);

  auto outputs = script.at("outputs").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(outputs);
  bool hasValueOutput = false;
  for (const auto &output : *outputs) {
    auto item = output.getAs<std::map<std::string, PhVariant>>();
    if (item && item->at("name").toString() == "value" &&
        item->at("dataType").toString() == "any")
      hasValueOutput = true;
  }
  EXPECT_TRUE(hasValueOutput);

  const auto missing = scene.describeNodeType("__missing_node_type__");
  EXPECT_TRUE(missing.empty());

  const auto catalog = scene.getNodeTypeCatalog();
  EXPECT_GE(catalog.size(), names.size());

  auto *type = PhTypeRegistry::getTypeByName("PhGraphScene");
  ASSERT_NE(type, nullptr);
  EXPECT_NE(type->getProperty("nodeTypeNames"), nullptr);
  EXPECT_NE(type->getProperty("nodeTypeCatalog"), nullptr);
  EXPECT_NE(type->getMethod("describeNodeType"), nullptr);
}

TEST_F(PhScriptNodeTest, GraphNodePortsAreEditableThroughReflectionSurface) {
  PhGraphNode node("Dynamic Node");

  auto *input = node.addDataInput("x", "number");
  ASSERT_NE(input, nullptr);
  EXPECT_TRUE(input->isInput());
  EXPECT_TRUE(input->isData());
  EXPECT_EQ(input->dataType(), "number");

  auto *defaultInput = node.addDataInput("payload");
  ASSERT_NE(defaultInput, nullptr);
  EXPECT_EQ(defaultInput->dataType(), "any");

  auto *output = node.addDataOutput("out", "string");
  ASSERT_NE(output, nullptr);
  EXPECT_TRUE(output->isOutput());
  EXPECT_EQ(output->dataType(), "string");

  auto *exec = node.addExecOutput("done");
  ASSERT_NE(exec, nullptr);
  EXPECT_TRUE(exec->isExec());

  EXPECT_EQ(node.getInputCount(), 2u);
  EXPECT_EQ(node.getOutputCount(), 2u);
  EXPECT_EQ(node.getPortCount(), 4u);
  EXPECT_EQ(node.findInput("x"), input);
  EXPECT_EQ(node.findOutput("out"), output);

  EXPECT_TRUE(node.removePortByName("payload"));
  EXPECT_FALSE(node.removePortByName("payload"));
  EXPECT_EQ(node.getInputCount(), 1u);
  node.removePort(exec);
  EXPECT_EQ(node.getOutputCount(), 1u);

  auto *type = PhTypeRegistry::getTypeByName("PhGraphNode");
  ASSERT_NE(type, nullptr);
  EXPECT_NE(type->getProperty("inputCount"), nullptr);
  EXPECT_NE(type->getProperty("outputCount"), nullptr);
  EXPECT_NE(type->getProperty("portCount"), nullptr);
  EXPECT_NE(type->getMethod("addDataInput"), nullptr);
  EXPECT_NE(type->getMethod("addDataOutput"), nullptr);
  EXPECT_NE(type->getMethod("addExecInput"), nullptr);
  EXPECT_NE(type->getMethod("addExecOutput"), nullptr);
  EXPECT_NE(type->getMethod("removePortByName"), nullptr);
}

TEST_F(PhScriptNodeTest, GraphScenePortValueHelpersDriveDataflow) {
  PhGraphScene scene;
  auto *source = scene.createNode("PhGraphNode");
  ASSERT_NE(source, nullptr);
  auto *target = scene.createNode("PhGraphNode");
  ASSERT_NE(target, nullptr);
  ASSERT_NE(source->addDataOutput("payload", "string"), nullptr);
  ASSERT_NE(target->addDataInput("payload", "string"), nullptr);
  ASSERT_NE(scene.connectByPortNames(source, "payload", target, "payload"),
            nullptr);

  EXPECT_TRUE(scene.setOutputValue(source, "payload", "hello graph"));
  EXPECT_EQ(scene.getOutputValue(source, "payload").toString(), "hello graph");
  EXPECT_TRUE(
      scene.setOutputValueByNodeId(source->getId(), "payload", "hello by id"));
  EXPECT_EQ(scene.getOutputValueByNodeId(source->getId(), "payload").toString(),
            "hello by id");
  EXPECT_TRUE(scene.setPortValueById(source->findOutput("payload")->getId(),
                                     "hello by port"));
  EXPECT_EQ(
      scene.getPortValueById(source->findOutput("payload")->getId()).toString(),
      "hello by port");

  scene.process();
  EXPECT_EQ(scene.getInputValue(target, "payload").toString(), "hello by port");
  EXPECT_EQ(scene.getInputValueByNodeId(target->getId(), "payload").toString(),
            "hello by port");

  EXPECT_FALSE(scene.setOutputValue(source, "missing", "value"));
  EXPECT_FALSE(
      scene.setInputValueByNodeId("__missing_node__", "payload", "value"));
  EXPECT_FALSE(scene.getOutputValue(source, "missing").isValid());

  auto *type = PhTypeRegistry::getTypeByName("PhGraphScene");
  ASSERT_NE(type, nullptr);
  EXPECT_NE(type->getMethod("setOutputValue"), nullptr);
  EXPECT_NE(type->getMethod("getOutputValue"), nullptr);
  EXPECT_NE(type->getMethod("setInputValueByNodeId"), nullptr);
  EXPECT_NE(type->getMethod("getInputValueByNodeId"), nullptr);
  EXPECT_NE(type->getMethod("setPortValueById"), nullptr);
  EXPECT_NE(type->getMethod("getPortValueById"), nullptr);
}

TEST_F(PhScriptNodeTest, GraphSceneProcessUntilIdleCollectsAsyncNodes) {
  PhGraphScene scene;
  auto *script = dynamic_cast<PhScriptNode *>(scene.createNode("PhScriptNode"));
  ASSERT_NE(script, nullptr);
  script->setLanguage(language->getName());
  script->setScript("value");
  ASSERT_TRUE(scene.setInputValue(script, "trigger", "go"));

  const int64_t ticks = scene.processUntilIdle(64, 1);

  EXPECT_GE(ticks, 1);
  EXPECT_TRUE(script->lastSuccess()) << script->lastDiagnostic();
  EXPECT_EQ(script->lastValue().toInteger(), 123);
  EXPECT_EQ(scene.getOutputValue(script, "value").toInteger(), 123);

  auto *type = PhTypeRegistry::getTypeByName("PhGraphScene");
  ASSERT_NE(type, nullptr);
  EXPECT_NE(type->getMethod("processUntilIdle"), nullptr);
}

TEST_F(PhScriptNodeTest, SceneLifecycleReflectionSurfaceIsAvailable) {
  PhGraphScene scene;
  auto *script = scene.createNode("PhScriptNode");
  ASSERT_NE(script, nullptr);

  auto *sceneType = PhTypeRegistry::getTypeByName("PhScene");
  ASSERT_NE(sceneType, nullptr);
  EXPECT_NE(sceneType->getInnerEnum("SceneType"), nullptr);
  EXPECT_NE(sceneType->getInnerEnum("SceneState"), nullptr);
  EXPECT_NE(sceneType->getProperty("loaded"), nullptr);
  EXPECT_NE(sceneType->getProperty("sceneType"), nullptr);
  EXPECT_NE(sceneType->getProperty("sceneState"), nullptr);
  EXPECT_NE(sceneType->getProperty("renderTargetWidth"), nullptr);
  EXPECT_NE(sceneType->getProperty("renderTargetHeight"), nullptr);
  EXPECT_NE(sceneType->getProperty("resolvedFps"), nullptr);
  EXPECT_EQ(sceneType->getProperty("running"), nullptr);
  EXPECT_NE(sceneType->getMethod("load"), nullptr);
  EXPECT_NE(sceneType->getMethod("start"), nullptr);
  EXPECT_NE(sceneType->getMethod("update"), nullptr);
  EXPECT_NE(sceneType->getMethod("step"), nullptr);
  EXPECT_NE(sceneType->getMethod("pause"), nullptr);
  EXPECT_NE(sceneType->getMethod("resume"), nullptr);
  EXPECT_NE(sceneType->getMethod("stop"), nullptr);
  EXPECT_NE(sceneType->getMethod("setRenderTargetSize"), nullptr);
  EXPECT_NE(sceneType->getMethod("collectObjects"), nullptr);
  EXPECT_NE(sceneType->getMethod("findObjectById"), nullptr);

  auto *graphType = PhTypeRegistry::getTypeByName("PhGraphScene");
  ASSERT_NE(graphType, nullptr);
  EXPECT_NE(graphType->getMethod("processNode"), nullptr);

  scene.load();
  EXPECT_TRUE(scene.isLoaded());
  scene.start();
  EXPECT_EQ(scene.getSceneState(), PhScene::SceneState::Running);
  scene.pause();
  EXPECT_EQ(scene.getSceneState(), PhScene::SceneState::Paused);
  scene.resume();
  EXPECT_EQ(scene.getSceneState(), PhScene::SceneState::Running);
  EXPECT_EQ(scene.findObjectById(script->getId()), script);
  scene.stop();
  scene.unload();
  EXPECT_FALSE(scene.isLoaded());
}

TEST_F(PhScriptNodeTest, SceneNodeFactoriesCreateScriptComponents) {
  PhScene2d scene2d;
  auto *node2d = scene2d.createNode("Script 2D");
  ASSERT_NE(node2d, nullptr);
  EXPECT_EQ(node2d->getParent(), scene2d.getRootNode());
  auto *component2d = dynamic_cast<PhScriptComponent2d *>(
      node2d->createComponent("PhScriptComponent2d"));
  ASSERT_NE(component2d, nullptr);
  component2d->setRunOnStart(false);
  component2d->setLanguage(language->getName());
  component2d->setScript("value");
  ASSERT_TRUE(component2d->execute()) << component2d->lastDiagnostic();
  EXPECT_EQ(component2d->lastValue().toInteger(), 123);
  EXPECT_EQ(node2d->findComponent("PhScriptComponent2d"), component2d);
  EXPECT_EQ(scene2d.findObjectById(node2d->getId()), node2d);
  EXPECT_EQ(scene2d.findObjectById(component2d->getId()), component2d);
  auto *preset2d = scene2d.createNodeWithComponent("PhScriptComponent2d");
  ASSERT_NE(preset2d, nullptr);
  EXPECT_EQ(preset2d->getName(), "Script");
  EXPECT_NE(preset2d->findComponent("PhScriptComponent2d"), nullptr);
  auto *configured2d = scene2d.createNodeWithComponentProperties(
      "PhScriptComponent2d",
      {{"runOnStart", false},
       {"language", language->getName()},
       {"script", "value"}},
      "Configured 2D");
  ASSERT_NE(configured2d, nullptr);
  EXPECT_EQ(configured2d->getName(), "Configured 2D");
  auto *configuredComponent2d = dynamic_cast<PhScriptComponent2d *>(
      configured2d->findComponent("PhScriptComponent2d"));
  ASSERT_NE(configuredComponent2d, nullptr);
  EXPECT_FALSE(configuredComponent2d->runOnStart());
  EXPECT_EQ(configuredComponent2d->language(), language->getName());
  EXPECT_EQ(configuredComponent2d->script(), "value");
  ASSERT_TRUE(configuredComponent2d->execute())
      << configuredComponent2d->lastDiagnostic();
  EXPECT_EQ(configuredComponent2d->lastValue().toInteger(), 123);
  EXPECT_EQ(
      scene2d.createNodeWithComponentProperties(
          "PhScriptComponent2d", {{"__missing_property__", true}}, "Bad 2D"),
      nullptr);

  PhScene3d scene3d;
  auto *node3d = scene3d.createNode("Script 3D");
  ASSERT_NE(node3d, nullptr);
  EXPECT_EQ(node3d->getParent(), scene3d.getRootNode());
  auto *component3d = dynamic_cast<PhScriptComponent3d *>(
      node3d->createComponent("PhScriptComponent3d"));
  ASSERT_NE(component3d, nullptr);
  component3d->setRunOnStart(false);
  component3d->setLanguage(language->getName());
  component3d->setScript("value");
  ASSERT_TRUE(component3d->execute()) << component3d->lastDiagnostic();
  EXPECT_EQ(component3d->lastValue().toInteger(), 123);
  EXPECT_EQ(node3d->findComponent("PhScriptComponent3d"), component3d);
  EXPECT_EQ(scene3d.findObjectById(node3d->getId()), node3d);
  EXPECT_EQ(scene3d.findObjectById(component3d->getId()), component3d);
  auto *preset3d =
      scene3d.createNodeWithComponent("PhScriptComponent3d", "Runner");
  ASSERT_NE(preset3d, nullptr);
  EXPECT_EQ(preset3d->getName(), "Runner");
  EXPECT_NE(preset3d->findComponent("PhScriptComponent3d"), nullptr);
  auto *configured3d = scene3d.createNodeWithComponentProperties(
      "PhScriptComponent3d",
      {{"runOnStart", false},
       {"language", language->getName()},
       {"script", "value"}},
      "Configured 3D");
  ASSERT_NE(configured3d, nullptr);
  EXPECT_EQ(configured3d->getName(), "Configured 3D");
  auto *configuredComponent3d = dynamic_cast<PhScriptComponent3d *>(
      configured3d->findComponent("PhScriptComponent3d"));
  ASSERT_NE(configuredComponent3d, nullptr);
  EXPECT_FALSE(configuredComponent3d->runOnStart());
  EXPECT_EQ(configuredComponent3d->language(), language->getName());
  EXPECT_EQ(configuredComponent3d->script(), "value");
  ASSERT_TRUE(configuredComponent3d->execute())
      << configuredComponent3d->lastDiagnostic();
  EXPECT_EQ(configuredComponent3d->lastValue().toInteger(), 123);
  EXPECT_EQ(
      scene3d.createNodeWithComponentProperties(
          "PhScriptComponent3d", {{"__missing_property__", true}}, "Bad 3D"),
      nullptr);

  auto *scene2dType = PhTypeRegistry::getTypeByName("PhScene2d");
  ASSERT_NE(scene2dType, nullptr);
  EXPECT_NE(scene2dType->getMethod("createNode"), nullptr);
  EXPECT_NE(scene2dType->getMethod("createNodeWithComponent"), nullptr);
  EXPECT_NE(scene2dType->getMethod("createNodeWithComponentProperties"),
            nullptr);
  auto *node2dType = PhTypeRegistry::getTypeByName("PhNode2d");
  ASSERT_NE(node2dType, nullptr);
  EXPECT_NE(node2dType->getMethod("createChild"), nullptr);
  EXPECT_NE(node2dType->getMethod("createComponent"), nullptr);
  EXPECT_NE(node2dType->getMethod("createComponentWithProperties"), nullptr);

  auto *scene3dType = PhTypeRegistry::getTypeByName("PhScene3d");
  ASSERT_NE(scene3dType, nullptr);
  EXPECT_NE(scene3dType->getMethod("createNode"), nullptr);
  EXPECT_NE(scene3dType->getMethod("createNodeWithComponent"), nullptr);
  EXPECT_NE(scene3dType->getMethod("createNodeWithComponentProperties"),
            nullptr);
  auto *node3dType = PhTypeRegistry::getTypeByName("PhNode3d");
  ASSERT_NE(node3dType, nullptr);
  EXPECT_NE(node3dType->getMethod("createChild"), nullptr);
  EXPECT_NE(node3dType->getMethod("createComponent"), nullptr);
  EXPECT_NE(node3dType->getMethod("createComponentWithProperties"), nullptr);
}

TEST_F(PhScriptNodeTest, SceneComponentCatalogsDescribeConstructibleTypes) {
  PhScene2d scene2d;
  auto names2d = scene2d.getComponentTypeNames();
  EXPECT_NE(std::find(names2d.begin(), names2d.end(), "PhScriptComponent2d"),
            names2d.end());
  EXPECT_TRUE(std::is_sorted(names2d.begin(), names2d.end()));
  auto script2d = scene2d.describeComponentType("PhScriptComponent2d");
  EXPECT_EQ(script2d.at("typeName").toString(), "PhScriptComponent2d");
  EXPECT_EQ(script2d.at("displayName").toString(), "Script");
  EXPECT_EQ(script2d.at("category").toString(), "2D");
  EXPECT_TRUE(script2d.at("constructible").toBool());
  auto properties2d = script2d.at("properties").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(properties2d);
  EXPECT_FALSE(properties2d->empty());
  EXPECT_TRUE(scene2d.describeComponentType("__missing_component__").empty());
  EXPECT_FALSE(scene2d.getComponentTypeCatalog().empty());

  PhScene3d scene3d;
  auto names3d = scene3d.getComponentTypeNames();
  EXPECT_NE(std::find(names3d.begin(), names3d.end(), "PhScriptComponent3d"),
            names3d.end());
  EXPECT_TRUE(std::is_sorted(names3d.begin(), names3d.end()));
  auto script3d = scene3d.describeComponentType("PhScriptComponent3d");
  EXPECT_EQ(script3d.at("typeName").toString(), "PhScriptComponent3d");
  EXPECT_EQ(script3d.at("displayName").toString(), "Script");
  EXPECT_EQ(script3d.at("category").toString(), "3D");
  EXPECT_TRUE(script3d.at("constructible").toBool());
  auto properties3d = script3d.at("properties").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(properties3d);
  EXPECT_FALSE(properties3d->empty());
  EXPECT_TRUE(scene3d.describeComponentType("__missing_component__").empty());
  EXPECT_FALSE(scene3d.getComponentTypeCatalog().empty());

  auto *scene2dType = PhTypeRegistry::getTypeByName("PhScene2d");
  ASSERT_NE(scene2dType, nullptr);
  EXPECT_NE(scene2dType->getProperty("componentTypeNames"), nullptr);
  EXPECT_NE(scene2dType->getProperty("componentTypeCatalog"), nullptr);
  EXPECT_NE(scene2dType->getMethod("describeComponentType"), nullptr);

  auto *scene3dType = PhTypeRegistry::getTypeByName("PhScene3d");
  ASSERT_NE(scene3dType, nullptr);
  EXPECT_NE(scene3dType->getProperty("componentTypeNames"), nullptr);
  EXPECT_NE(scene3dType->getProperty("componentTypeCatalog"), nullptr);
  EXPECT_NE(scene3dType->getMethod("describeComponentType"), nullptr);
}

TEST_F(PhScriptNodeTest, GraphSceneArchiveHelpersRoundTripDynamicGraph) {
  PhGraphScene scene;
  auto *source = scene.createNode("PhGraphNode");
  ASSERT_NE(source, nullptr);
  auto *target = scene.createNode("PhGraphNode");
  ASSERT_NE(target, nullptr);
  source->setName("Source");
  target->setName("Target");
  ASSERT_NE(source->addDataOutput("payload", "string"), nullptr);
  ASSERT_NE(target->addDataInput("payload", "string"), nullptr);
  ASSERT_NE(scene.connectByPortNames(source, "payload", target, "payload"),
            nullptr);

  const std::string text = scene.dumpArchive("json");
  EXPECT_NE(text.find("PhGraphNode"), std::string::npos);
  EXPECT_NE(text.find("payload"), std::string::npos);

  PhGraphScene loaded;
  ASSERT_TRUE(loaded.loadArchiveText(text, "json"));
  EXPECT_EQ(loaded.getNodeCount(), 2u);
  EXPECT_EQ(loaded.getConnectionCount(), 1u);
  auto *loadedSource = loaded.findNode(source->getId());
  ASSERT_NE(loadedSource, nullptr);
  auto *loadedPayload = loadedSource->findOutput("payload");
  ASSERT_NE(loadedPayload, nullptr);
  EXPECT_EQ(loadedPayload->dataType(), "string");

  const auto path =
      std::filesystem::temp_directory_path() / "phantom_graph_python.graph";
  ASSERT_TRUE(scene.saveToFile(path.string()));
  PhGraphScene fileLoaded;
  EXPECT_TRUE(fileLoaded.loadFromFile(path.string()));
  EXPECT_EQ(fileLoaded.getNodeCount(), 2u);
  EXPECT_EQ(fileLoaded.getConnectionCount(), 1u);
  std::filesystem::remove(path);
}

TEST_F(PhScriptNodeTest, ScriptResourceRoundTripsThroughGraphArchive) {
  auto *resources = PhEngine::getInstance().getSubsystem<PhResourceServer>();
  ASSERT_NE(resources, nullptr);
  auto resource = resources->create<PhScriptResource>("script-node-resource");
  ASSERT_NE(resource, nullptr);
  resource->setLanguage(language->getName());
  resource->setCode("archive");

  PhGraphScene scene;
  auto script = std::make_shared<PhScriptNode>();
  script->setScriptResource(PhSharedRef<PhScriptResource>(resource));
  const std::string nodeId = script->getId();
  scene.addNode(script);

  PhArchive archive = PhGraphArchive::saveScene(scene);
  PhGraphScene loaded;
  ASSERT_TRUE(PhGraphArchive::loadScene(loaded, archive));

  auto *loadedScript = dynamic_cast<PhScriptNode *>(loaded.findNode(nodeId));
  ASSERT_NE(loadedScript, nullptr);
  ASSERT_TRUE(loadedScript->scriptResource());
  EXPECT_EQ(loadedScript->scriptResource().get()->getId(),
            "script-node-resource");
}

TEST_F(PhScriptNodeTest, ScriptComponent3dRunsOnStart) {
  PhScriptComponent3d component;
  component.setLanguage(language->getName());
  component.setScript("component-start");

  component.start();

  EXPECT_TRUE(component.lastSuccess());
  EXPECT_EQ(component.lastOutput(), "ran: component-start");

  component.stop();
}

TEST_F(PhScriptNodeTest, ScriptComponent2dCanRunOnUpdateFromResource) {
  auto resource = std::make_shared<PhScriptResource>();
  resource->setLanguage(language->getName());
  resource->setCode("component-update");

  PhScriptComponent2d component;
  component.setRunOnStart(false);
  component.setRunOnUpdate(true);
  component.setScriptResource(PhSharedRef<PhScriptResource>(resource));

  component.start();
  EXPECT_FALSE(component.lastSuccess());

  component.update(0.016);

  EXPECT_TRUE(component.lastSuccess());
  EXPECT_EQ(component.lastOutput(), "ran: component-update");

  component.stop();
}

TEST_F(PhScriptNodeTest, ScriptComponent2dPassesDeltaTimeContext) {
  PhScriptComponent2d component;
  component.setRunOnStart(false);
  component.setRunOnUpdate(true);
  component.setLanguage(language->getName());
  component.setScript("delta");

  component.start();
  component.update(0.25);

  EXPECT_TRUE(component.lastSuccess());
  EXPECT_EQ(component.lastOutput(), "delta: 0.250000");
  EXPECT_EQ(language->lastContext.value("componentType").toString(),
            "PhScriptComponent2d");

  component.stop();
}

TEST_F(PhScriptNodeTest, ScriptComponentManualExecuteReportsFailure) {
  PhScriptComponent3d component;
  component.setRunOnStart(false);
  component.setLanguage(language->getName());
  component.setScript("fail");

  EXPECT_FALSE(component.execute());
  EXPECT_FALSE(component.lastSuccess());
  EXPECT_EQ(component.lastOutput(), "before failure");
  EXPECT_EQ(component.lastError(), "error stream");
  EXPECT_EQ(component.lastDiagnostic(), "requested failure");
}

TEST(PhScriptNode, RegistersForGraphCatalog) {
  auto *type = PhTypeRegistry::getTypeByName("PhScriptNode");
  ASSERT_NE(type, nullptr);
  EXPECT_GT(type->getConstructorCount(), 0u);

  auto *languageProp = type->getProperty("language");
  ASSERT_NE(languageProp, nullptr);
  auto *scriptProp = type->getProperty("script");
  ASSERT_NE(scriptProp, nullptr);
  auto *resourceProp = type->getProperty("scriptResource");
  ASSERT_NE(resourceProp, nullptr);
  EXPECT_NE(type->getProperty("lastSuccess"), nullptr);
  EXPECT_NE(type->getProperty("lastValue"), nullptr);
  EXPECT_NE(type->getProperty("lastOutput"), nullptr);
  EXPECT_NE(type->getProperty("lastError"), nullptr);
  EXPECT_NE(type->getProperty("lastDiagnostic"), nullptr);

  PhScriptNode node;
  EXPECT_EQ(node.executionPolicy(), PhGraphExecutionPolicy::OnExecute);
  ASSERT_FALSE(node.getInputs().empty());
  EXPECT_TRUE(node.getInputs()[0]->isExec());
  EXPECT_NE(node.findInput("trigger"), nullptr);
  auto *valueOutput = node.findOutput("value");
  ASSERT_NE(valueOutput, nullptr);
  EXPECT_EQ(valueOutput->getName(), "value");
  EXPECT_EQ(node.findPortByName("value"), valueOutput);

  auto *graphNodeType = PhTypeRegistry::getTypeByName("PhGraphNode");
  ASSERT_NE(graphNodeType, nullptr);
  EXPECT_NE(graphNodeType->getProperty("inputs"), nullptr);
  EXPECT_NE(graphNodeType->getProperty("outputs"), nullptr);
  EXPECT_NE(graphNodeType->getProperty("ports"), nullptr);
  EXPECT_NE(graphNodeType->getMethod("findInput"), nullptr);
  EXPECT_NE(graphNodeType->getMethod("findOutput"), nullptr);

  auto *portType = PhTypeRegistry::getTypeByName("PhGraphPort");
  ASSERT_NE(portType, nullptr);
  EXPECT_NE(portType->getProperty("node"), nullptr);
  EXPECT_NE(portType->getProperty("value"), nullptr);
  EXPECT_NE(portType->getProperty("revision"), nullptr);
  EXPECT_NE(portType->getMethod("isInput"), nullptr);
  EXPECT_NE(portType->getMethod("isOutput"), nullptr);

  auto *component3dType = PhTypeRegistry::getTypeByName("PhScriptComponent3d");
  ASSERT_NE(component3dType, nullptr);
  EXPECT_NE(component3dType->getProperty("scriptResource"), nullptr);
  EXPECT_NE(component3dType->getProperty("lastValue"), nullptr);

  auto *component2dType = PhTypeRegistry::getTypeByName("PhScriptComponent2d");
  ASSERT_NE(component2dType, nullptr);
  EXPECT_NE(component2dType->getProperty("runOnUpdate"), nullptr);
  EXPECT_NE(component2dType->getProperty("lastValue"), nullptr);
}
