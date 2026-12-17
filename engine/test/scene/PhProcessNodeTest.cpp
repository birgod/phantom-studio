#include "graph/nodes/os/PhProcessNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/nodes/time/PhTickNode.hpp"
#include "graph/nodes/time/PhTimerNode.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <chrono>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

class ExecCounterNode : public PhGraphNode {
public:
  int count = 0;

  ExecCounterNode() {
    setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
    addExecInput("in");
    addOutput("count", "number");
  }

  void process() override {
    ++count;
    auto outs = getOutputs();
    if (!outs.empty())
      outs.front()->setValue(count);
  }
};

struct ProcessCommand {
  std::string program;
  std::string arguments;
};

ProcessCommand shellCommand(const std::string &command) {
#if defined(_WIN32)
  return {"cmd", "/C \"" + command + "\""};
#else
  return {"sh", "-c \"" + command + "\""};
#endif
}

// The shell's way of writing text without a newline of its own. cmd has no
// printf: `set /p` with nothing to read prints its prompt instead, and then
// reports failure, so the line ends by exiting 0.
std::string printText(const std::string &text) {
#if defined(_WIN32)
  return "<nul set /p=" + text + "&exit 0";
#else
  return "printf " + text;
#endif
}

bool waitForStatus(PhProcessNode &node, const std::string &expected) {
  for (int i = 0; i < 300; ++i) {
    node.process();
    auto outs = node.getOutputs();
    if (outs.size() > 4 && outs[4]->value().toString() == expected)
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}

bool waitForGraphStatus(PhGraphScene &scene, PhProcessNode &node,
                        const std::string &expected) {
  for (int i = 0; i < 300; ++i) {
    scene.update(0.016);
    auto outs = node.getOutputs();
    if (outs.size() > 4 && outs[4]->value().toString() == expected)
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}

std::string outputOf(PhProcessNode &node) {
  auto outs = node.getOutputs();
  return outs.size() > 2 ? outs[2]->value().toString() : std::string();
}

int exitCodeOf(PhProcessNode &node) {
  auto outs = node.getOutputs();
  return outs.size() > 1 ? static_cast<int>(outs[1]->value().toInteger()) : -1;
}

bool timedOutOf(PhProcessNode &node) {
  auto outs = node.getOutputs();
  return outs.size() > 3 && outs[3]->value().toBool();
}

int donePulseOf(PhProcessNode &node) {
  auto outs = node.getOutputs();
  return outs.size() > 5 ? static_cast<int>(outs[5]->value().toInteger()) : 0;
}

int failedPulseOf(PhProcessNode &node) {
  auto outs = node.getOutputs();
  return outs.size() > 6 ? static_cast<int>(outs[6]->value().toInteger()) : 0;
}

} // namespace

TEST(PhProcessNode, RunsProcessAndPublishesOutput) {
  PhProcessNode node;
  EXPECT_EQ(node.executionPolicy(), PhGraphExecutionPolicy::OnExecute);
  ASSERT_FALSE(node.getInputs().empty());
  EXPECT_TRUE(node.getInputs()[0]->isExec());
  const auto command = shellCommand(printText("process-node"));
  node.setProgram(command.program);
  node.setArguments(command.arguments);
  node.startNode();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForStatus(node, "done"));
  EXPECT_EQ(exitCodeOf(node), 0);
  EXPECT_EQ(outputOf(node), "process-node\n");
  EXPECT_FALSE(timedOutOf(node));
  ASSERT_GT(node.getOutputs().size(), 6u);
  EXPECT_TRUE(node.getOutputs()[6]->isExec());
  EXPECT_FALSE(node.getOutputs()[6]->value().isValid());

  node.stopNode();
}

TEST(PhProcessNode, RunsFromGraphExecTrigger) {
  PhGraphScene scene;
  auto tick = std::make_shared<PhTickNode>();
  auto process = std::make_shared<PhProcessNode>();
  const auto command = shellCommand(printText("graph-process"));
  process->setProgram(command.program);
  process->setArguments(command.arguments);

  auto *tickPtr = static_cast<PhTickNode *>(scene.graph().addNode(tick));
  auto *processPtr =
      static_cast<PhProcessNode *>(scene.graph().addNode(process));
  ASSERT_NE(scene.graph().connect(tickPtr->getOutputs()[0],
                                  processPtr->getInputs()[0]),
            nullptr);

  scene.start();
  ASSERT_TRUE(waitForGraphStatus(scene, *processPtr, "done"));
  scene.stop();

  EXPECT_EQ(exitCodeOf(*processPtr), 0);
  EXPECT_EQ(outputOf(*processPtr), "graph-process\n");
}

TEST(PhProcessNode, DoneExecTriggersDownstreamNode) {
  PhGraphScene scene;
  auto timer = std::make_shared<PhTimerNode>();
  auto process = std::make_shared<PhProcessNode>();
  auto counter = std::make_shared<ExecCounterNode>();
  const auto command = shellCommand(printText("done-chain"));
  timer->setIntervalSeconds(0.01);
  process->setProgram(command.program);
  process->setArguments(command.arguments);

  auto *timerPtr = static_cast<PhTimerNode *>(scene.graph().addNode(timer));
  auto *processPtr =
      static_cast<PhProcessNode *>(scene.graph().addNode(process));
  auto *counterPtr =
      static_cast<ExecCounterNode *>(scene.graph().addNode(counter));
  ASSERT_NE(scene.graph().connect(timerPtr->getOutputs()[0],
                                  processPtr->getInputs()[0]),
            nullptr);
  ASSERT_GT(processPtr->getOutputs().size(), 5u);
  ASSERT_TRUE(processPtr->getOutputs()[5]->isExec());
  ASSERT_NE(scene.graph().connect(processPtr->getOutputs()[5],
                                  counterPtr->getInputs()[0]),
            nullptr);

  scene.start();
  for (int i = 0; i < 600 && counterPtr->count < 2; ++i) {
    scene.update(0.01);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  scene.stop();

  EXPECT_EQ(counterPtr->count, 2);
  EXPECT_EQ(processPtr->getOutputs()[5]->value().toInteger(), 2);
  EXPECT_EQ(exitCodeOf(*processPtr), 0);
  EXPECT_EQ(outputOf(*processPtr), "done-chain\n");
}

TEST(PhProcessNode, TriggerWhileRunningRunsAgainAfterFinish) {
  PhGraphScene scene;
  auto timer = std::make_shared<PhTimerNode>();
  auto process = std::make_shared<PhProcessNode>();
  auto counter = std::make_shared<ExecCounterNode>();
#if defined(_WIN32)
  const auto command =
      shellCommand("ping -n 2 127.0.0.1 >NUL & " + printText("slow-chain"));
#else
  const auto command = shellCommand("sleep 0.05; " + printText("slow-chain"));
#endif
  timer->setIntervalSeconds(0.01);
  process->setProgram(command.program);
  process->setArguments(command.arguments);

  auto *timerPtr = static_cast<PhTimerNode *>(scene.graph().addNode(timer));
  auto *processPtr =
      static_cast<PhProcessNode *>(scene.graph().addNode(process));
  auto *counterPtr =
      static_cast<ExecCounterNode *>(scene.graph().addNode(counter));
  ASSERT_NE(scene.graph().connect(timerPtr->getOutputs()[0],
                                  processPtr->getInputs()[0]),
            nullptr);
  ASSERT_GT(processPtr->getOutputs().size(), 5u);
  ASSERT_NE(scene.graph().connect(processPtr->getOutputs()[5],
                                  counterPtr->getInputs()[0]),
            nullptr);

  scene.start();
  for (int i = 0; i < 500 && counterPtr->count < 2; ++i) {
    scene.update(0.01);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  scene.stop();

  EXPECT_GE(timerPtr->tickCount(), 2u);
  EXPECT_EQ(counterPtr->count, 2);
  EXPECT_EQ(processPtr->getOutputs()[5]->value().toInteger(), 2);
  EXPECT_EQ(exitCodeOf(*processPtr), 0);
  EXPECT_EQ(outputOf(*processPtr), "slow-chain\n");
}

TEST(PhProcessNode, ReportsAsyncRunningAndDeferredTriggerState) {
  PhProcessNode node;
#if defined(_WIN32)
  const auto command =
      shellCommand("ping -n 2 127.0.0.1 >NUL & " + printText("state"));
#else
  const auto command = shellCommand("sleep 0.05; " + printText("state"));
#endif
  node.setProgram(command.program);
  node.setArguments(command.arguments);
  node.startNode();

  EXPECT_FALSE(node.running());
  EXPECT_FALSE(node.deferredTriggerPending());

  node.getInputs()[0]->setValue("first");
  node.process();
  EXPECT_TRUE(node.running());
  EXPECT_FALSE(node.deferredTriggerPending());

  node.getInputs()[0]->setValue("second");
  node.process();
  EXPECT_TRUE(node.running());
  EXPECT_TRUE(node.deferredTriggerPending());

  ASSERT_TRUE(waitForStatus(node, "done"));
  EXPECT_FALSE(node.running());
  EXPECT_TRUE(node.deferredTriggerPending());

  node.process();
  EXPECT_TRUE(node.running());
  EXPECT_FALSE(node.deferredTriggerPending());

  ASSERT_TRUE(waitForStatus(node, "done"));
  EXPECT_FALSE(node.running());
  EXPECT_FALSE(node.deferredTriggerPending());
  EXPECT_EQ(donePulseOf(node), 2);

  node.stopNode();
}

TEST(PhProcessNode, IgnoreWhileRunningConsumesBusyTriggers) {
  PhProcessNode node;
#if defined(_WIN32)
  const auto command =
      shellCommand("ping -n 2 127.0.0.1 >NUL & " + printText("ignore-busy"));
#else
  const auto command = shellCommand("sleep 0.05; " + printText("ignore-busy"));
#endif
  node.setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  node.setProgram(command.program);
  node.setArguments(command.arguments);
  node.startNode();

  node.getInputs()[0]->setValue("first");
  node.process();
  node.getInputs()[0]->setValue("second");

  ASSERT_TRUE(waitForStatus(node, "done"));
  EXPECT_EQ(donePulseOf(node), 1);

  for (int i = 0; i < 80; ++i) {
    node.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }

  EXPECT_EQ(donePulseOf(node), 1);
  EXPECT_EQ(exitCodeOf(node), 0);
  EXPECT_EQ(outputOf(node), "ignore-busy\n");

  node.stopNode();
}

TEST(PhProcessNode, SendsEnvironmentAndStdin) {
  PhProcessNode node;
#if defined(_WIN32)
  // Delayed expansion (/V), because %LINE% would be expanded before `set /p`
  // had read anything into it.
  const ProcessCommand command{"cmd", "/V:ON /C \"set /p LINE=&" +
                                          printText("!PH_NODE_VALUE!-!LINE!") +
                                          "\""};
#else
  const auto command =
      shellCommand("read line; printf %s \"$PH_NODE_VALUE-$line\"");
#endif
  node.setProgram(command.program);
  node.setArguments(command.arguments);
  node.setEnvironment("PH_NODE_VALUE=env");
  node.startNode();

  node.getInputs()[1]->setValue("stdin");
  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForStatus(node, "done"));
  EXPECT_EQ(exitCodeOf(node), 0);
  EXPECT_EQ(outputOf(node), "env-stdin\n");

  node.stopNode();
}

TEST(PhProcessNode, TimesOutLongRunningProcess) {
  PhProcessNode node;
#if defined(_WIN32)
  const auto command = shellCommand("ping -n 3 127.0.0.1 >NUL");
#else
  const auto command = shellCommand("sleep 2");
#endif
  node.setProgram(command.program);
  node.setArguments(command.arguments);
  node.setTimeoutSeconds(0.05);
  node.startNode();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForStatus(node, "timeout"));
  EXPECT_TRUE(timedOutOf(node));
  EXPECT_EQ(donePulseOf(node), 0);
  EXPECT_EQ(failedPulseOf(node), 1);

  node.stopNode();
}

TEST(PhProcessNode, RegistersForGraphCatalog) {
  auto *type = PhTypeRegistry::getTypeByName("ProcessNode");
  ASSERT_NE(type, nullptr);
  EXPECT_GT(type->getConstructorCount(), 0u);

  auto *policyEnum = PhTypeRegistry::getEnumInfoByName("AsyncTriggerPolicy");
  ASSERT_NE(policyEnum, nullptr);
  EXPECT_TRUE(policyEnum->isValid(
      static_cast<int64_t>(PhAsyncTriggerPolicy::IgnoreWhileRunning)));
  EXPECT_TRUE(policyEnum->isValid(
      static_cast<int64_t>(PhAsyncTriggerPolicy::RunAfterFinish)));

  PhProcessNode node;
  void *resolved = &node;
  auto *runningProp = type->findProperty("running", &node, &resolved);
  ASSERT_NE(runningProp, nullptr);
  EXPECT_TRUE(runningProp->isReadOnly());

  resolved = &node;
  auto *deferredProp =
      type->findProperty("deferredTriggerPending", &node, &resolved);
  ASSERT_NE(deferredProp, nullptr);
  EXPECT_TRUE(deferredProp->isReadOnly());
}
