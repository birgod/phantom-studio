#include "graph/PhGraphPort.hpp"
#include "graph/nodes/network/PhTcpClientNode.hpp"
#include "graph/nodes/network/PhTcpServerNode.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhNetworkServer.hpp"
#include "network/PhTcpListener.hpp"
#include "reflection/PhVariant.hpp"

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
  auto outs = node.outputs();
  if (!outs.empty() && outs.front()->value().isString()) {
    return outs.front()->value().toString();
  }
  return {};
}

void executeSend(PhGraphNode &node, const std::string &data,
                 int &triggerPulse) {
  node.inputs()[1]->setValue(PhVariant(data));
  node.inputs()[0]->setValue(PhVariant(std::to_string(++triggerPulse)));
}

} // namespace

TEST(PhTcpNodes, ClientServerRoundTrip) {
  PhNetworkServer net;
  ASSERT_TRUE(net.initialize());
  const uint16_t port = freeTcpPort();

  PhTcpServerNode server;
  EXPECT_EQ(server.executionPolicy(), PhGraphExecutionPolicy::OnExecute);
  ASSERT_GT(server.inputs().size(), 1u);
  EXPECT_TRUE(server.inputs()[0]->isExec());
  EXPECT_TRUE(server.inputs()[1]->isData());
  server.setNetworkServer(&net);
  server.setPort(port);
  server.startNode();

  PhTcpClientNode client;
  EXPECT_EQ(client.executionPolicy(), PhGraphExecutionPolicy::OnExecute);
  ASSERT_GT(client.inputs().size(), 1u);
  EXPECT_TRUE(client.inputs()[0]->isExec());
  EXPECT_TRUE(client.inputs()[1]->isData());
  client.setNetworkServer(&net);
  client.setAddress("127.0.0.1");
  client.setPort(port);
  client.startNode();

  // client -> server
  int clientTriggerPulse = 0;
  std::string serverGot;
  for (int i = 0; i < 200 && serverGot != "hello"; ++i) {
    executeSend(client, "hello", clientTriggerPulse);
    client.process();
    server.process();
    serverGot = outputOf(server);
    if (serverGot != "hello") {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  EXPECT_EQ(serverGot, "hello");
  ASSERT_GT(client.outputs().size(), 3u);
  EXPECT_TRUE(client.outputs()[1]->value().toBool());
  EXPECT_GE(client.outputs()[2]->value().toInteger(), 1);

  // server -> client
  int serverTriggerPulse = 0;
  std::string clientGot;
  for (int i = 0; i < 200 && clientGot != "reply"; ++i) {
    executeSend(server, "reply", serverTriggerPulse);
    server.process();
    client.process();
    clientGot = outputOf(client);
    if (clientGot != "reply") {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  EXPECT_EQ(clientGot, "reply");
  ASSERT_GT(server.outputs().size(), 3u);
  EXPECT_TRUE(server.outputs()[1]->value().toBool());
  EXPECT_GE(server.outputs()[2]->value().toInteger(), 1);

  client.stopNode();
  server.stopNode();
  net.finalize();
}

TEST(PhTcpNodes, MultiLineFraming) {
  PhNetworkServer net;
  ASSERT_TRUE(net.initialize());
  const uint16_t port = freeTcpPort();

  PhTcpServerNode server;
  server.setNetworkServer(&net);
  server.setPort(port);
  server.startNode();

  PhTcpClientNode client;
  client.setNetworkServer(&net);
  client.setAddress("127.0.0.1");
  client.setPort(port);
  client.startNode();

  // Distinct lines arrive as distinct messages; latest wins per process().
  const char *messages[] = {"one", "two", "three"};
  int clientTriggerPulse = 0;
  std::string last;
  for (const char *msg : messages) {
    bool seen = false;
    for (int i = 0; i < 200 && !seen; ++i) {
      executeSend(client, msg, clientTriggerPulse);
      client.process();
      server.process();
      if (outputOf(server) == msg) {
        seen = true;
        last = msg;
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
    }
    EXPECT_TRUE(seen) << "did not receive line: " << msg;
  }
  EXPECT_EQ(last, "three");

  client.stopNode();
  server.stopNode();
  net.finalize();
}

TEST(PhTcpClientNode, NoServerDoesNotCrash) {
  PhNetworkServer net;
  ASSERT_TRUE(net.initialize());

  PhTcpClientNode client;
  client.setNetworkServer(&net);
  client.setAddress("127.0.0.1");
  client.setPort(1);  // nothing listening
  client.startNode(); // connect fails, no connection

  int clientTriggerPulse = 0;
  executeSend(client, "x", clientTriggerPulse);
  client.process(); // must be a safe no-op
  EXPECT_EQ(outputOf(client), "");
  ASSERT_GT(client.outputs().size(), 3u);
  EXPECT_FALSE(client.outputs()[1]->value().toBool());
  EXPECT_EQ(client.outputs()[2]->value().toInteger(), 0);
  EXPECT_EQ(client.outputs()[3]->value().toInteger(), 1);

  client.stopNode();
  net.finalize();
}

TEST(PhTcpServerNode, NoClientDoesNotCrash) {
  PhNetworkServer net;
  ASSERT_TRUE(net.initialize());
  const uint16_t port = freeTcpPort();

  PhTcpServerNode server;
  server.setNetworkServer(&net);
  server.setPort(port);
  server.startNode();

  int serverTriggerPulse = 0;
  executeSend(server, "x", serverTriggerPulse);
  server.process(); // must be a safe no-op
  EXPECT_EQ(outputOf(server), "");
  ASSERT_GT(server.outputs().size(), 3u);
  EXPECT_FALSE(server.outputs()[1]->value().toBool());
  EXPECT_EQ(server.outputs()[2]->value().toInteger(), 0);
  EXPECT_EQ(server.outputs()[3]->value().toInteger(), 1);

  server.stopNode();
  net.finalize();
}
