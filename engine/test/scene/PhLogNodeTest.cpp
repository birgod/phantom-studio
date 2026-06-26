#include "PhGraphPort.hpp"
#include "PhLogNode.hpp"
#include "PhVariant.hpp"
#include <gtest/gtest.h>

namespace {

void feed(PhLogNode &node, const PhVariant &value) {
  node.getInputs().front()->setValue(value);
  node.process();
}

} // namespace

TEST(PhLogNode, LogsOnlyOnChange) {
  PhLogNode node;
  node.start();

  // Empty payload (as a sticky source emits before data) is not logged.
  feed(node, PhVariant(std::string()));
  EXPECT_EQ(node.logCount(), 0u);

  // First real value logs.
  feed(node, PhVariant(std::string("packet-1")));
  EXPECT_EQ(node.logCount(), 1u);

  // Same value on following frames does not re-log.
  feed(node, PhVariant(std::string("packet-1")));
  feed(node, PhVariant(std::string("packet-1")));
  EXPECT_EQ(node.logCount(), 1u);

  // A new value logs again.
  feed(node, PhVariant(std::string("packet-2")));
  EXPECT_EQ(node.logCount(), 2u);
  EXPECT_EQ(node.lastValueString(), "packet-2");
}

TEST(PhLogNode, EveryFrameWhenChangeDisabled) {
  PhLogNode node;
  node.setLogOnChange(false);
  node.start();

  feed(node, PhVariant(std::string("x")));
  feed(node, PhVariant(std::string("x")));
  feed(node, PhVariant(std::string("x")));
  EXPECT_EQ(node.logCount(), 3u);

  // Empty payloads are still skipped.
  feed(node, PhVariant(std::string()));
  EXPECT_EQ(node.logCount(), 3u);
}

TEST(PhLogNode, StartResetsState) {
  PhLogNode node;
  node.start();
  feed(node, PhVariant(std::string("a")));
  EXPECT_EQ(node.logCount(), 1u);

  node.stop();
  node.start(); // fresh run logs the first value again
  feed(node, PhVariant(std::string("a")));
  EXPECT_EQ(node.logCount(), 1u);
}
