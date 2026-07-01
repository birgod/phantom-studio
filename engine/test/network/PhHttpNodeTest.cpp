#include "PhEndpoint.hpp"
#include "PhGraphPort.hpp"
#include "PhHttpRequestNode.hpp"
#include "PhHttpServer.hpp"
#include "PhIpAddress.hpp"
#include "PhVariant.hpp"
#include <chrono>
#include <gtest/gtest.h>
#include <string>
#include <thread>

namespace {

int statusOf(PhGraphNode &node) {
  auto outs = node.getOutputs();
  return (outs.size() > 0 && outs[0]->value().isInteger())
             ? static_cast<int>(outs[0]->value().toInteger())
             : -1;
}

std::string responseOf(PhGraphNode &node) {
  auto outs = node.getOutputs();
  return (outs.size() > 1 && outs[1]->value().isString())
             ? outs[1]->value().toString()
             : std::string();
}

int donePulseOf(PhGraphNode &node) {
  auto outs = node.getOutputs();
  return outs.size() > 2 ? static_cast<int>(outs[2]->value().toInteger()) : 0;
}

int failedPulseOf(PhGraphNode &node) {
  auto outs = node.getOutputs();
  return outs.size() > 3 ? static_cast<int>(outs[3]->value().toInteger()) : 0;
}

struct HttpFixture : ::testing::Test {
  PhHttpServer server;
  std::string base;

  void SetUp() override {
    server.get("/hello",
               [](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
                 reply.set(200, "world", "text/plain");
               });
    server.post("/echo", [](const PhHttpServer::Request &req,
                            PhHttpServer::Reply &reply) {
      reply.set(200, req.body, "text/plain");
    });
    server.get("/fail",
               [](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
                 reply.set(500, "fail", "text/plain");
               });
    ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
    base = "http://127.0.0.1:" + std::to_string(server.port());
  }

  void TearDown() override { server.stop(); }
};

} // namespace

TEST_F(HttpFixture, GetReturnsResponse) {
  PhHttpRequestNode node;
  EXPECT_EQ(node.executionPolicy(), PhGraphExecutionPolicy::OnExecute);
  ASSERT_GT(node.getInputs().size(), 1u);
  EXPECT_TRUE(node.getInputs()[0]->isExec());
  EXPECT_TRUE(node.getInputs()[1]->isData());
  node.setUrl(base + "/hello");
  node.start();

  node.getInputs()[0]->setValue(PhVariant(std::string("go"))); // trigger

  int status = -1;
  std::string body;
  for (int i = 0; i < 300; ++i) {
    node.process();
    status = statusOf(node);
    body = responseOf(node);
    if (status == 200 && body == "world") {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_EQ(status, 200);
  EXPECT_EQ(body, "world");
  ASSERT_GT(node.getOutputs().size(), 2u);
  EXPECT_TRUE(node.getOutputs()[2]->isExec());
  EXPECT_EQ(donePulseOf(node), 1);
  ASSERT_GT(node.getOutputs().size(), 3u);
  EXPECT_TRUE(node.getOutputs()[3]->isExec());
  EXPECT_FALSE(node.getOutputs()[3]->value().isValid());

  node.stop();
}

TEST_F(HttpFixture, PostSendsBody) {
  PhHttpRequestNode node;
  node.setUrl(base + "/echo");
  node.setMethod(PhHttpRequestNode::Method::Post);
  node.start();

  node.getInputs()[1]->setValue(PhVariant(std::string("ping"))); // body
  node.getInputs()[0]->setValue(PhVariant(std::string("go")));   // trigger

  int status = -1;
  std::string body;
  for (int i = 0; i < 300; ++i) {
    node.process();
    status = statusOf(node);
    body = responseOf(node);
    if (status == 200 && body == "ping") {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_EQ(status, 200);
  EXPECT_EQ(body, "ping");
  ASSERT_GT(node.getOutputs().size(), 2u);
  EXPECT_TRUE(node.getOutputs()[2]->isExec());
  EXPECT_EQ(donePulseOf(node), 1);
  ASSERT_GT(node.getOutputs().size(), 3u);
  EXPECT_TRUE(node.getOutputs()[3]->isExec());
  EXPECT_FALSE(node.getOutputs()[3]->value().isValid());

  node.stop();
}

TEST_F(HttpFixture, FailedExecPulsesOnServerError) {
  PhHttpRequestNode node;
  node.setUrl(base + "/fail");
  node.start();

  node.getInputs()[0]->setValue(PhVariant(std::string("go"))); // trigger

  int status = -1;
  std::string body;
  for (int i = 0; i < 300; ++i) {
    node.process();
    status = statusOf(node);
    body = responseOf(node);
    if (status == 500 && body == "fail") {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_EQ(status, 500);
  EXPECT_EQ(body, "fail");
  ASSERT_GT(node.getOutputs().size(), 3u);
  EXPECT_TRUE(node.getOutputs()[2]->isExec());
  EXPECT_TRUE(node.getOutputs()[3]->isExec());
  EXPECT_EQ(donePulseOf(node), 1);
  EXPECT_EQ(failedPulseOf(node), 1);

  node.stop();
}

TEST_F(HttpFixture, NoTriggerNoRequest) {
  PhHttpRequestNode node;
  node.setUrl(base + "/hello");
  node.start();

  // Never execute the trigger input: no request should be made.
  for (int i = 0; i < 5; ++i) {
    node.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_EQ(statusOf(node), 0);
  EXPECT_EQ(responseOf(node), "");

  node.stop();
}
