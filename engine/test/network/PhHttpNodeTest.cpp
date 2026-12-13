#include "core/PhImage.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhHttpServer.hpp"
#include "network/PhIpAddress.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/network/PhHttpRequestNode.hpp"
#include "scene/graph/nodes/network/PhMjpegServerNode.hpp"
#include "scene/graph/nodes/text/PhFormatTextNode.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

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
    server.put("/item", [](const PhHttpServer::Request &req,
                           PhHttpServer::Reply &reply) {
      reply.set(200, "put " + req.body + " " + req.header("X-Key"),
                "text/plain");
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
  node.sceneStart();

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

  node.sceneStop();
}

TEST_F(HttpFixture, PutSendsItsBodyAndHeaders) {
  PhHttpRequestNode node;
  node.setUrl(base + "/item");
  node.setMethod(PhHttpRequestNode::Method::Put);
  node.sceneStart();
  node.findInput("body")->setValue(PhVariant(std::string("v")));
  node.findInput("headers")->setValue(
      PhVariant(std::string(R"({"X-Key": "k1"})")));
  node.findInput("trigger")->receivePulse(PhVariant(1));
  for (int i = 0; i < 300 && donePulseOf(node) == 0; ++i) {
    node.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_EQ(statusOf(node), 200);
  EXPECT_EQ(responseOf(node), "put v k1");
  node.sceneStop();
}

TEST_F(HttpFixture, PostSendsBody) {
  PhHttpRequestNode node;
  node.setUrl(base + "/echo");
  node.setMethod(PhHttpRequestNode::Method::Post);
  node.sceneStart();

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

  node.sceneStop();
}

TEST_F(HttpFixture, FailedExecPulsesOnServerError) {
  PhHttpRequestNode node;
  node.setUrl(base + "/fail");
  node.sceneStart();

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

  node.sceneStop();
}

TEST_F(HttpFixture, NoTriggerNoRequest) {
  PhHttpRequestNode node;
  node.setUrl(base + "/hello");
  node.sceneStart();

  // Never execute the trigger input: no request should be made.
  for (int i = 0; i < 5; ++i) {
    node.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_EQ(statusOf(node), 0);
  EXPECT_EQ(responseOf(node), "");

  node.sceneStop();
}

// A URL made per request -- a count's type and class into the query, as the
// parking web's insertAction wants it -- goes where the input says, not to
// the property's.
TEST(PhHttpRequestNode, TheUrlInputStandsInForTheProperty) {
  PhHttpServer server;
  std::mutex mutex;
  std::vector<std::string> asked;
  server.get("/api/insertAction", [&](const PhHttpServer::Request &request,
                                      PhHttpServer::Reply &reply) {
    std::lock_guard lock(mutex);
    asked.push_back(request.param("type") + " " + request.param("category") +
                    " " + request.param("count"));
    reply.set(200, R"({"ok":true})", "application/json");
  });
  ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  const std::string base = "http://127.0.0.1:" + std::to_string(server.port());

  PhFormatTextNode url;
  url.setFormat(base + "/api/insertAction?type={a}&category={b}&count={c}");
  url.setEncode(PhTextEncoding::Url);
  PhHttpRequestNode request;
  request.setUrl(base + "/nowhere");
  request.sceneStart();
  int pulse = 0;
  for (const auto &[type, category] :
       {std::pair{"enter", "car"}, std::pair{"exit", "truck"}}) {
    url.findInput("a")->setValue(PhVariant(std::string(type)));
    url.findInput("b")->setValue(PhVariant(std::string(category)));
    url.findInput("c")->setValue(PhVariant(1.0));
    url.process();
    request.findInput("url")->setValue(url.findOutput("text")->value());
    const int before = donePulseOf(request);
    // An exec output counts its pulses: each is a new value.
    request.findInput("trigger")->receivePulse(PhVariant(++pulse));
    for (int i = 0; i < 300 && donePulseOf(request) == before; ++i) {
      request.process();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_EQ(statusOf(request), 200);
  }
  request.sceneStop();
  server.stop();
  std::lock_guard lock(mutex);
  EXPECT_EQ(asked, (std::vector<std::string>{"enter car 1", "exit truck 1"}));
}

TEST(PhFormatTextNode, PutsTheValuesInThePattern) {
  PhFormatTextNode node;
  node.setFormat("{a} went {b} {c} times {{literally}} {e}");
  node.findInput("a")->setValue(PhVariant(std::string("a car")));
  node.findInput("b")->setValue(PhVariant(std::string("in&out")));
  node.findInput("c")->setValue(PhVariant(3.0));
  node.process();
  EXPECT_EQ(node.findOutput("text")->value().toString(),
            "a car went in&out 3 times {literally} {e}");
  node.setEncode(PhTextEncoding::Url);
  node.process();
  EXPECT_EQ(node.findOutput("text")->value().toString(),
            "a%20car went in%26out 3 times {literally} {e}");
  node.findInput("c")->setValue(PhVariant(2.5));
  node.process();
  EXPECT_NE(node.findOutput("text")->value().toString().find("2.5"),
            std::string::npos);
}

TEST(PhFormatTextNode, JsonWritesEachValueAsJson) {
  PhFormatTextNode node;
  node.setFormat(
      R"({"zone": {a}, "count": {b}, "at": {"open": {c}, "none": {d}}})");
  node.setEncode(PhTextEncoding::Json);
  node.findInput("a")->setValue(PhVariant(std::string("Hall \"A\"\n")));
  node.findInput("b")->setValue(PhVariant(3.0));
  node.findInput("c")->setValue(PhVariant(true));
  node.process();
  EXPECT_EQ(
      node.findOutput("text")->value().toString(),
      R"({"zone": "Hall \"A\"\n", "count": 3, "at": {"open": true, "none": null}})");
  node.findInput("b")->setValue(PhVariant(std::nan("")));
  node.process();
  EXPECT_NE(
      node.findOutput("text")->value().toString().find(R"("count": null)"),
      std::string::npos);
}

// ── Streamed responses ─────────────────────────────────────────────────────

namespace {

// A port nothing is on, for a node that takes a fixed one.
uint16_t freePort() {
  PhHttpServer probe;
  probe.get("/", [](const PhHttpServer::Request &, PhHttpServer::Reply &) {});
  EXPECT_TRUE(probe.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  const uint16_t port = probe.port();
  probe.stop();
  return port;
}

size_t countOf(const std::string &text, const std::string &what) {
  size_t n = 0;
  for (size_t at = text.find(what); at != std::string::npos;
       at = text.find(what, at + what.size()))
    ++n;
  return n;
}

} // namespace

// What a handler writes arrives as it is written; a handler that waits for
// something to send is let go when the server stops, rather than holding the
// stop up.
TEST(PhHttpServer, StreamsAsItWritesAndLetsAWaitingHandlerGo) {
  PhHttpServer server;
  server.stream(
      "/count", "text/plain",
      [](const PhHttpServer::Request &, PhHttpServer::StreamWriter &write) {
        for (int i = 0; i < 3; ++i) {
          const std::string line = std::to_string(i) + "\n";
          if (!write(line.data(), line.size()))
            return;
        }
      });
  std::atomic<bool> waiting{false};
  server.stream(
      "/wait", "text/plain",
      [&](const PhHttpServer::Request &, PhHttpServer::StreamWriter &write) {
        waiting = true;
        while (write(nullptr, 0))
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
      });
  ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  const std::string base = "http://127.0.0.1:" + std::to_string(server.port());

  PhHttpClient client(base);
  std::string got;
  EXPECT_EQ(client.getStream("/count",
                             [&](const char *data, size_t size) {
                               got.append(data, size);
                               return true;
                             }),
            200);
  EXPECT_EQ(got, "0\n1\n2\n");

  std::thread watcher([&] {
    PhHttpClient c(base);
    c.setReadTimeout(5);
    c.getStream("/wait", [](const char *, size_t) { return true; });
  });
  for (int i = 0; i < 200 && !waiting; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  ASSERT_TRUE(waiting);
  const auto began = std::chrono::steady_clock::now();
  server.stop();
  EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(2));
  watcher.join();
}

// Each new picture reaches a client watching as a JPEG part of a
// multipart/x-mixed-replace stream; pictures wider than the most are shrunk;
// stopping the graph lets the client go.
TEST(PhMjpegServerNode, SendsEachNewPictureToItsClients) {
  PhMjpegServerNode node;
  const uint16_t port = freePort();
  node.setPort(port);
  node.setMaxRate(0.0f);
  node.setMaxWidth(32);
  node.sceneStart();
  ASSERT_EQ(node.findOutput("error")->value().toString(), "");

  std::mutex mutex;
  std::string got;
  std::atomic<bool> enough{false};
  std::thread viewer([&] {
    PhHttpClient c("http://127.0.0.1:" + std::to_string(port));
    c.setReadTimeout(5);
    c.getStream("/video_feed", [&](const char *data, size_t size) {
      std::lock_guard lock(mutex);
      got.append(data, size);
      if (countOf(got, "--frame\r\n") >= 3)
        enough = true;
      return !enough;
    });
  });
  for (int i = 0; i < 300 && node.clientCount() == 0; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  ASSERT_EQ(node.clientCount(), 1);

  for (int i = 0; i < 100 && !enough; ++i) {
    auto picture = std::make_shared<PhImage>(64, 48, PhPixelFormat::RGB8);
    for (int y = 0; y < 48; ++y)
      for (int x = 0; x < 64; ++x)
        picture->setPixel(x, y, PhColor(i % 2 ? 1.0f : 0.0f, 0.5f, 0.2f, 1.0f));
    node.findInput("image")->setValue(PhVariant(picture));
    node.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  viewer.join();
  ASSERT_TRUE(enough);
  {
    std::lock_guard lock(mutex);
    const size_t part = got.find("\r\n\r\n");
    ASSERT_NE(part, std::string::npos);
    EXPECT_NE(got.find("Content-Type: image/jpeg"), std::string::npos);
    const std::string jpeg = got.substr(part + 4);
    ASSERT_GE(jpeg.size(), 2u);
    EXPECT_EQ(static_cast<uint8_t>(jpeg[0]), 0xff);
    EXPECT_EQ(static_cast<uint8_t>(jpeg[1]), 0xd8);
    PhImage decoded;
    const size_t length = got.find("\r\n--frame", part);
    ASSERT_TRUE(decoded.load(reinterpret_cast<const uint8_t *>(jpeg.data()),
                             length - part - 4));
    EXPECT_EQ(decoded.width(), 32);
    EXPECT_EQ(decoded.height(), 24);
  }
  const auto began = std::chrono::steady_clock::now();
  node.sceneStop();
  EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(2));
}

// What a scene paints is RGBA (a picture with what was found drawn on it):
// sent as it is, without being shrunk, it is a JPEG all the same.
TEST(PhMjpegServerNode, SendsAnRgbaPictureAsItIs) {
  PhMjpegServerNode node;
  const uint16_t port = freePort();
  node.setPort(port);
  node.setMaxRate(0.0f);
  node.sceneStart();
  ASSERT_EQ(node.findOutput("error")->value().toString(), "");

  std::mutex mutex;
  std::string got;
  std::atomic<bool> enough{false};
  std::thread viewer([&] {
    PhHttpClient c("http://127.0.0.1:" + std::to_string(port));
    c.setReadTimeout(5);
    c.getStream("/video_feed", [&](const char *data, size_t size) {
      std::lock_guard lock(mutex);
      got.append(data, size);
      if (countOf(got, "--frame\r\n") >= 2)
        enough = true;
      return !enough;
    });
  });
  for (int i = 0; i < 300 && node.clientCount() == 0; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  ASSERT_EQ(node.clientCount(), 1);
  for (int i = 0; i < 100 && !enough; ++i) {
    auto picture = std::make_shared<PhImage>(64, 48, PhPixelFormat::RGBA8);
    for (int y = 0; y < 48; ++y)
      for (int x = 0; x < 64; ++x)
        picture->setPixel(x, y, PhColor(i % 2 ? 1.0f : 0.0f, 0.5f, 0.2f, 1.0f));
    node.findInput("image")->setValue(PhVariant(picture));
    node.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  viewer.join();
  EXPECT_TRUE(enough);
  node.sceneStop();
}
