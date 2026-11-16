#include "network/PhEndpoint.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhHttpServer.hpp"
#include "network/PhHttpSseSink.hpp"
#include "network/PhIpAddress.hpp"

#include <string>

#include <gtest/gtest.h>

namespace {

std::string loopbackUrl(uint16_t port) {
  return "http://127.0.0.1:" + std::to_string(port);
}

class HttpServerFixture : public ::testing::Test {
protected:
  PhHttpServer server;

  void SetUp() override {
    server.get("/hello",
               [](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
                 reply.set(200, "world", "text/plain");
               });
    server.post("/echo", [](const PhHttpServer::Request &req,
                            PhHttpServer::Reply &reply) {
      reply.set(200, req.body, "application/octet-stream");
    });
    server.get("/agent", [](const PhHttpServer::Request &req,
                            PhHttpServer::Reply &reply) {
      reply.set(200, req.header("X-Phantom-Agent"), "text/plain");
    });
    server.sse("/events", [](PhHttpSseSink &sink) {
      for (int i = 0; i < 3; ++i) {
        if (!sink.send("tick-" + std::to_string(i))) {
          break;
        }
      }
    });
    ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
    ASSERT_NE(server.port(), 0);
  }

  void TearDown() override { server.stop(); }
};

TEST_F(HttpServerFixture, APortInUseIsRefused) {
  PhHttpServer second;
  EXPECT_FALSE(
      second.start(PhEndpoint(PhIpAddress::loopback(), server.port())));
  EXPECT_FALSE(second.isRunning());
}

// A port freed by a stop is free at once, even with connections just closed.
TEST(PhHttpServerRestart, TakesItsPortBackAfterAStop) {
  PhHttpServer first;
  first.get("/", [](const PhHttpServer::Request &, PhHttpServer::Reply &r) {
    r.body = "first";
  });
  ASSERT_TRUE(first.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  const uint16_t port = first.port();
  PhHttpClient client(loopbackUrl(port));
  client.setReadTimeout(5);
  ASSERT_EQ(client.get("/").status, 200);
  first.stop();
  PhHttpServer second;
  EXPECT_TRUE(second.start(PhEndpoint(PhIpAddress::loopback(), port)));
  second.stop();
}

TEST_F(HttpServerFixture, GetReturnsBody) {
  PhHttpClient client(loopbackUrl(server.port()));
  client.setReadTimeout(5);
  auto res = client.get("/hello");
  EXPECT_EQ(res.status, 200);
  EXPECT_TRUE(res.ok());
  EXPECT_EQ(res.body, "world");
}

TEST_F(HttpServerFixture, PostEchoesBody) {
  PhHttpClient client(loopbackUrl(server.port()));
  client.setReadTimeout(5);
  auto res = client.post("/echo", "ping", "text/plain");
  EXPECT_EQ(res.status, 200);
  EXPECT_EQ(res.body, "ping");
}

TEST_F(HttpServerFixture, HeaderNamesMatchWhateverTheirCase) {
  PhHttpClient client(loopbackUrl(server.port()));
  client.setReadTimeout(5);
  auto res = client.get("/agent", {{"x-phantom-agent", "a1"}});
  EXPECT_EQ(res.body, "a1");
}

TEST_F(HttpServerFixture, NotFoundReturns404) {
  PhHttpClient client(loopbackUrl(server.port()));
  client.setReadTimeout(5);
  auto res = client.get("/missing");
  EXPECT_EQ(res.status, 404);
  EXPECT_FALSE(res.ok());
}

TEST_F(HttpServerFixture, SseStreamsEvents) {
  PhHttpClient client(loopbackUrl(server.port()));
  client.setReadTimeout(5);

  std::string collected;
  const int status =
      client.getStream("/events", [&](const char *data, size_t len) {
        collected.append(data, len);
        return true;
      });

  EXPECT_EQ(status, 200);
  int count = 0;
  for (size_t pos = collected.find("data: "); pos != std::string::npos;
       pos = collected.find("data: ", pos + 1)) {
    ++count;
  }
  EXPECT_EQ(count, 3);
}

TEST_F(HttpServerFixture, PostStreamHandsOverTheBody) {
  PhHttpClient client(loopbackUrl(server.port()));
  client.setReadTimeout(5);
  const std::string sent(1 << 20, 'x'); // more than one piece
  std::string received;
  int pieces = 0;
  const int status =
      client.postStream("/echo", sent, "application/octet-stream",
                        [&](const char *data, size_t length) {
                          received.append(data, length);
                          ++pieces;
                          return true;
                        });
  EXPECT_EQ(status, 200);
  EXPECT_EQ(received, sent);
  EXPECT_GT(pieces, 1);
}

// An error's body is not the data: it is kept apart, for the message.
TEST_F(HttpServerFixture, PostStreamKeepsAnErrorBodyApart) {
  PhHttpClient client(loopbackUrl(server.port()));
  client.setReadTimeout(5);
  bool handed = false;
  std::string error;
  const int status = client.postStream(
      "/missing", "x", "text/plain",
      [&](const char *, size_t) {
        handed = true;
        return true;
      },
      {}, &error);
  EXPECT_EQ(status, 404);
  EXPECT_FALSE(handed);
}

// Stopping partway is the caller's choice, not a failed request.
TEST_F(HttpServerFixture, PostStreamStopsWhenTold) {
  PhHttpClient client(loopbackUrl(server.port()));
  client.setReadTimeout(5);
  int pieces = 0;
  const int status = client.postStream(
      "/echo", std::string(1 << 20, 'x'), "application/octet-stream",
      [&](const char *, size_t) { return ++pieces < 1; });
  EXPECT_EQ(status, 200);
  EXPECT_EQ(pieces, 1);
}

} // namespace
