#include "PhProcessNode.hpp"
#include "PhGraphPort.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <chrono>
#include <gtest/gtest.h>
#include <string>
#include <thread>

namespace {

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

} // namespace

TEST(PhProcessNode, RunsProcessAndPublishesOutput) {
  PhProcessNode node;
  const auto command = shellCommand("printf process-node");
  node.setProgram(command.program);
  node.setArguments(command.arguments);
  node.start();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForStatus(node, "done"));
  EXPECT_EQ(exitCodeOf(node), 0);
  EXPECT_EQ(outputOf(node), "process-node\n");
  EXPECT_FALSE(timedOutOf(node));

  node.stop();
}

TEST(PhProcessNode, SendsEnvironmentAndStdin) {
  PhProcessNode node;
#if defined(_WIN32)
  const auto command = shellCommand("set /p LINE=&echo %PH_NODE_VALUE%-%LINE%");
#else
  const auto command =
      shellCommand("read line; printf %s \"$PH_NODE_VALUE-$line\"");
#endif
  node.setProgram(command.program);
  node.setArguments(command.arguments);
  node.setEnvironment("PH_NODE_VALUE=env");
  node.start();

  node.getInputs()[1]->setValue("stdin");
  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForStatus(node, "done"));
  EXPECT_EQ(exitCodeOf(node), 0);
  EXPECT_EQ(outputOf(node), "env-stdin\n");

  node.stop();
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
  node.start();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForStatus(node, "timeout"));
  EXPECT_TRUE(timedOutOf(node));

  node.stop();
}

TEST(PhProcessNode, RegistersForGraphCatalog) {
  auto *type = PhTypeRegistry::getTypeByName("PhProcessNode");
  ASSERT_NE(type, nullptr);
  EXPECT_GT(type->getConstructorCount(), 0u);
}
