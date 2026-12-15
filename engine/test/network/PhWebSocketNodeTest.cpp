#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTcpListener.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/network/PhWebSocketClientNode.hpp"
#include "scene/graph/nodes/network/PhWebSocketServerNode.hpp"

#include <chrono>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

uint16_t freeTcpPort() {
  PhTcpListener listener;
  listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
  return listener.localEndpoint().port();
}

std::string outputOf(PhGraphNode &node) {
  auto outs = node.getOutputs();
  if (!outs.empty() && outs.front()->value().isString()) {
    return outs.front()->value().toString();
  }
  return {};
}

void executeSend(PhGraphNode &node, const std::string &value,
                 int &triggerPulse) {
  node.getInputs()[1]->setValue(PhVariant(value));
  node.getInputs()[0]->setValue(PhVariant(std::to_string(++triggerPulse)));
}

} // namespace

TEST(PhWebSocketNodes, ClientServerRoundTrip) {
  const uint16_t port = freeTcpPort();

  PhWebSocketServerNode server;
  EXPECT_EQ(server.executionPolicy(), PhGraphExecutionPolicy::OnExecute);
  ASSERT_GT(server.getInputs().size(), 1u);
  EXPECT_TRUE(server.getInputs()[0]->isExec());
  EXPECT_TRUE(server.getInputs()[1]->isData());
  server.setPort(port);
  server.sceneStart();

  PhWebSocketClientNode client;
  EXPECT_EQ(client.executionPolicy(), PhGraphExecutionPolicy::OnExecute);
  ASSERT_GT(client.getInputs().size(), 1u);
  EXPECT_TRUE(client.getInputs()[0]->isExec());
  EXPECT_TRUE(client.getInputs()[1]->isData());
  client.setUrl("ws://127.0.0.1:" + std::to_string(port) + "/");
  client.sceneStart();

  // client -> server
  int clientTriggerPulse = 0;
  std::string serverGot;
  for (int i = 0; i < 300 && serverGot != "hello"; ++i) {
    executeSend(client, "hello", clientTriggerPulse);
    client.process();
    server.process();
    serverGot = outputOf(server);
    if (serverGot != "hello") {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  EXPECT_EQ(serverGot, "hello");
  ASSERT_GT(client.getOutputs().size(), 3u);
  EXPECT_TRUE(client.getOutputs()[1]->value().toBool());
  EXPECT_GE(client.getOutputs()[2]->value().toInteger(), 1);

  // server -> client
  int serverTriggerPulse = 0;
  std::string clientGot;
  for (int i = 0; i < 300 && clientGot != "reply"; ++i) {
    executeSend(server, "reply", serverTriggerPulse);
    server.process();
    client.process();
    clientGot = outputOf(client);
    if (clientGot != "reply") {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  EXPECT_EQ(clientGot, "reply");
  ASSERT_GT(server.getOutputs().size(), 3u);
  EXPECT_TRUE(server.getOutputs()[1]->value().toBool());
  EXPECT_GE(server.getOutputs()[2]->value().toInteger(), 1);

  client.sceneStop();
  server.sceneStop();
}

TEST(PhWebSocketNodes, DistinctMessages) {
  const uint16_t port = freeTcpPort();

  PhWebSocketServerNode server;
  server.setPort(port);
  server.sceneStart();

  PhWebSocketClientNode client;
  client.setUrl("ws://127.0.0.1:" + std::to_string(port) + "/");
  client.sceneStart();

  int clientTriggerPulse = 0;
  for (const char *msg : {"one", "two", "three"}) {
    bool seen = false;
    for (int i = 0; i < 300 && !seen; ++i) {
      executeSend(client, msg, clientTriggerPulse);
      client.process();
      server.process();
      if (outputOf(server) == msg) {
        seen = true;
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
    }
    EXPECT_TRUE(seen) << "did not receive: " << msg;
  }

  client.sceneStop();
  server.sceneStop();
}

TEST(PhWebSocketClientNode, NoServerStopsCleanly) {
  PhWebSocketClientNode client;
  client.setUrl("ws://127.0.0.1:1/"); // nothing listening
  client.sceneStart();
  int clientTriggerPulse = 0;
  executeSend(client, "x", clientTriggerPulse);
  client.process(); // safe no-op (not connected)
  EXPECT_EQ(outputOf(client), "");
  ASSERT_GT(client.getOutputs().size(), 3u);
  EXPECT_FALSE(client.getOutputs()[1]->value().toBool());
  EXPECT_EQ(client.getOutputs()[2]->value().toInteger(), 0);
  EXPECT_EQ(client.getOutputs()[3]->value().toInteger(), 1);
  client.sceneStop(); // must not hang
}

TEST(PhWebSocketServerNode, NoClientDoesNotCrash) {
  const uint16_t port = freeTcpPort();

  PhWebSocketServerNode server;
  server.setPort(port);
  server.sceneStart();

  int serverTriggerPulse = 0;
  executeSend(server, "x", serverTriggerPulse);
  server.process(); // safe no-op (no current connection)
  EXPECT_EQ(outputOf(server), "");
  ASSERT_GT(server.getOutputs().size(), 3u);
  EXPECT_FALSE(server.getOutputs()[1]->value().toBool());
  EXPECT_EQ(server.getOutputs()[2]->value().toInteger(), 0);
  EXPECT_EQ(server.getOutputs()[3]->value().toInteger(), 1);

  server.sceneStop();
}
