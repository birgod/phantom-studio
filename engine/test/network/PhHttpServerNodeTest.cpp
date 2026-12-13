#include "scene/graph/nodes/network/PhHttpServerNode.hpp"

#include "network/PhEndpoint.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTcpListener.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <string>

#include <gtest/gtest.h>

namespace {

uint16_t freeTcpPort() {
  PhTcpListener listener;
  listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
  return listener.localEndpoint().port();
}

} // namespace

TEST(PhHttpServerNode, ServesResponseAndCapturesRequest) {
  const uint16_t port = freeTcpPort();
  PhHttpServerNode node;
  node.setPort(port);
  node.setResponseBody("pong");
  node.sceneStart();

  PhHttpClient client("http://127.0.0.1:" + std::to_string(port));
  client.setReadTimeout(5);

  auto res = client.get("/");
  EXPECT_EQ(res.status, 200);
  EXPECT_EQ(res.body, "pong");

  auto posted = client.post("/", "hello", "text/plain");
  EXPECT_EQ(posted.status, 200);
  EXPECT_EQ(posted.body, "pong");

  node.process();
  auto outs = node.getOutputs();
  ASSERT_GE(outs.size(), 3u);
  EXPECT_EQ(outs[0]->value().toString(), "hello"); // request body
  EXPECT_EQ(outs[2]->value().toString(), "POST");  // method

  node.sceneStop();
}

TEST(PhHttpServerNode, ResponseInputOverrides) {
  const uint16_t port = freeTcpPort();
  PhHttpServerNode node;
  node.setPort(port);
  node.setResponseBody("static");
  node.sceneStart();

  // Push a dynamic response value through the input.
  node.getInputs()[0]->setValue(PhVariant(std::string("dynamic")));
  node.process();

  PhHttpClient client("http://127.0.0.1:" + std::to_string(port));
  client.setReadTimeout(5);
  auto res = client.get("/");
  EXPECT_EQ(res.status, 200);
  EXPECT_EQ(res.body, "dynamic");

  node.sceneStop();
}

TEST(PhHttpServerNode, CustomStatus) {
  const uint16_t port = freeTcpPort();
  PhHttpServerNode node;
  node.setPort(port);
  node.setStatus(404);
  node.setResponseBody("nope");
  node.sceneStart();

  PhHttpClient client("http://127.0.0.1:" + std::to_string(port));
  client.setReadTimeout(5);
  auto res = client.get("/");
  EXPECT_EQ(res.status, 404);
  EXPECT_EQ(res.body, "nope");

  node.sceneStop();
}

// Catches two nodes on one port: the second used to bind it again and fail
// with nothing said.
TEST(PhHttpServerNode, TwoOnAPortServeTheirOwnPaths) {
  const uint16_t port = freeTcpPort();
  PhHttpServerNode a;
  a.setPort(port);
  a.setPath("/a");
  a.setResponseBody("A");
  PhHttpServerNode b;
  b.setPort(port);
  b.setPath("/b");
  b.setResponseBody("B");
  PhHttpServerNode same;
  same.setPort(port);
  same.setPath("/a");
  a.sceneStart();
  b.sceneStart();
  same.sceneStart();

  PhHttpClient client("http://127.0.0.1:" + std::to_string(port));
  client.setReadTimeout(5);
  EXPECT_EQ(client.get("/a").body, "A");
  EXPECT_EQ(client.get("/b").body, "B");

  same.process();
  EXPECT_NE(same.getOutputs()[3]->value().toString().find("served already"),
            std::string::npos);
  a.process();
  EXPECT_EQ(a.getOutputs()[3]->value().toString(), "");

  a.sceneStop();
  EXPECT_EQ(client.get("/a").status, 404);
  EXPECT_EQ(client.get("/b").body, "B");
  b.sceneStop();
  same.sceneStop();
}
