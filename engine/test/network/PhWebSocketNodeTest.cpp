#include "PhEndpoint.hpp"
#include "PhGraphPort.hpp"
#include "PhIpAddress.hpp"
#include "PhTcpListener.hpp"
#include "PhVariant.hpp"
#include "PhWebSocketClientNode.hpp"
#include "PhWebSocketServerNode.hpp"
#include <chrono>
#include <gtest/gtest.h>
#include <string>
#include <thread>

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

void setInput(PhGraphNode &node, const std::string &value) {
  node.getInputs().front()->setValue(PhVariant(value));
}

} // namespace

TEST(PhWebSocketNodes, ClientServerRoundTrip) {
  const uint16_t port = freeTcpPort();

  PhWebSocketServerNode server;
  server.setPort(port);
  server.start();

  PhWebSocketClientNode client;
  client.setUrl("ws://127.0.0.1:" + std::to_string(port) + "/");
  client.start();

  // client -> server
  std::string serverGot;
  for (int i = 0; i < 300 && serverGot != "hello"; ++i) {
    setInput(client, "hello");
    client.process();
    server.process();
    serverGot = outputOf(server);
    if (serverGot != "hello") {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  EXPECT_EQ(serverGot, "hello");

  // server -> client
  std::string clientGot;
  for (int i = 0; i < 300 && clientGot != "reply"; ++i) {
    setInput(server, "reply");
    server.process();
    client.process();
    clientGot = outputOf(client);
    if (clientGot != "reply") {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  EXPECT_EQ(clientGot, "reply");

  client.stop();
  server.stop();
}

TEST(PhWebSocketNodes, DistinctMessages) {
  const uint16_t port = freeTcpPort();

  PhWebSocketServerNode server;
  server.setPort(port);
  server.start();

  PhWebSocketClientNode client;
  client.setUrl("ws://127.0.0.1:" + std::to_string(port) + "/");
  client.start();

  for (const char *msg : {"one", "two", "three"}) {
    bool seen = false;
    for (int i = 0; i < 300 && !seen; ++i) {
      setInput(client, msg);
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

  client.stop();
  server.stop();
}

TEST(PhWebSocketClientNode, NoServerStopsCleanly) {
  PhWebSocketClientNode client;
  client.setUrl("ws://127.0.0.1:1/"); // nothing listening
  client.start();
  setInput(client, "x");
  client.process(); // safe no-op (not connected)
  EXPECT_EQ(outputOf(client), "");
  client.stop(); // must not hang
}
