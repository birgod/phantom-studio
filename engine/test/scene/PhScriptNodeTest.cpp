#include "PhScriptNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphArchive.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhResourceServer.hpp"
#include "PhScriptComponent2d.hpp"
#include "PhScriptComponent3d.hpp"
#include "PhScriptResource.hpp"
#include "PhScriptingLanguage.hpp"
#include "PhScriptingServer.hpp"
#include "PhTickNode.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <chrono>
#include <gtest/gtest.h>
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

TEST_F(PhScriptNodeTest, PublishesScriptValueResult) {
  PhScriptNode node;
  node.setLanguage(language->getName());
  node.setScript("value");
  node.start();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForSuccess(node, true));
  EXPECT_EQ(valueOf(node).toInteger(), 123);
  EXPECT_EQ(outputOf(node), "value");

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

  PhScriptNode node;
  EXPECT_EQ(node.executionPolicy(), PhGraphExecutionPolicy::OnExecute);
  ASSERT_FALSE(node.getInputs().empty());
  EXPECT_TRUE(node.getInputs()[0]->isExec());

  auto *component3dType = PhTypeRegistry::getTypeByName("PhScriptComponent3d");
  ASSERT_NE(component3dType, nullptr);
  EXPECT_NE(component3dType->getProperty("scriptResource"), nullptr);
  EXPECT_NE(component3dType->getProperty("lastValue"), nullptr);

  auto *component2dType = PhTypeRegistry::getTypeByName("PhScriptComponent2d");
  ASSERT_NE(component2dType, nullptr);
  EXPECT_NE(component2dType->getProperty("runOnUpdate"), nullptr);
  EXPECT_NE(component2dType->getProperty("lastValue"), nullptr);
}
