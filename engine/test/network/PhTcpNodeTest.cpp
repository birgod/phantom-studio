#include "PhEndpoint.hpp"
#include "PhGraphPort.hpp"
#include "PhIpAddress.hpp"
#include "PhNetworkServer.hpp"
#include "PhTcpClientNode.hpp"
#include "PhTcpListener.hpp"
#include "PhTcpServerNode.hpp"
#include "PhVariant.hpp"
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

} // namespace

TEST(PhTcpNodes, ClientServerRoundTrip) {
  PhNetworkServer net;
  ASSERT_TRUE(net.initialize());
  const uint16_t port = freeTcpPort();

  PhTcpServerNode server;
  server.setNetworkServer(&net);
  server.setPort(port);
  server.start();

  PhTcpClientNode client;
  client.setNetworkServer(&net);
  client.setAddress("127.0.0.1");
  client.setPort(port);
  client.start();

  // client -> server
  std::string serverGot;
  for (int i = 0; i < 200 && serverGot != "hello"; ++i) {
    client.getInputs().front()->setValue(PhVariant(std::string("hello")));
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
  for (int i = 0; i < 200 && clientGot != "reply"; ++i) {
    server.getInputs().front()->setValue(PhVariant(std::string("reply")));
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
  net.finalize();
}

TEST(PhTcpNodes, MultiLineFraming) {
  PhNetworkServer net;
  ASSERT_TRUE(net.initialize());
  const uint16_t port = freeTcpPort();

  PhTcpServerNode server;
  server.setNetworkServer(&net);
  server.setPort(port);
  server.start();

  PhTcpClientNode client;
  client.setNetworkServer(&net);
  client.setAddress("127.0.0.1");
  client.setPort(port);
  client.start();

  // Distinct lines arrive as distinct messages; latest wins per process().
  const char *messages[] = {"one", "two", "three"};
  std::string last;
  for (const char *msg : messages) {
    bool seen = false;
    for (int i = 0; i < 200 && !seen; ++i) {
      client.getInputs().front()->setValue(PhVariant(std::string(msg)));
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

  client.stop();
  server.stop();
  net.finalize();
}

TEST(PhTcpClientNode, NoServerDoesNotCrash) {
  PhNetworkServer net;
  ASSERT_TRUE(net.initialize());

  PhTcpClientNode client;
  client.setNetworkServer(&net);
  client.setAddress("127.0.0.1");
  client.setPort(1); // nothing listening
  client.start();    // connect fails, no connection

  client.getInputs().front()->setValue(PhVariant(std::string("x")));
  client.process(); // must be a safe no-op
  EXPECT_EQ(outputOf(client), "");

  client.stop();
  net.finalize();
}
