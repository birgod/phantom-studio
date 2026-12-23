#include "network/PhHttpRouter.hpp"

#include "network/PhEndpoint.hpp"
#include "network/PhHttpAccess.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTcpListener.hpp"
#include "network/PhWebSocket.hpp"

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

uint16_t freeTcpPort() {
  PhTcpListener listener;
  listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
  return listener.localEndpoint().port();
}

PhEndpoint loopback(uint16_t port) {
  return PhEndpoint(PhIpAddress::loopback(), port);
}

PhHttpServer::Handler answering(std::string body) {
  return [body](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
    reply.set(200, body);
  };
}

PhHttpClient clientOn(uint16_t port) {
  PhHttpClient client("http://127.0.0.1:" + std::to_string(port));
  client.setReadTimeout(5);
  return client;
}

template <typename Condition> bool eventually(Condition condition) {
  for (int i = 0; i < 200; ++i) {
    if (condition())
      return true;
    std::this_thread::sleep_for(10ms);
  }
  return condition();
}

} // namespace

TEST(PhHttpRouterTest, RoutesOfTwoOwnersShareAPort) {
  PhHttpRouter router;
  const uint16_t port = freeTcpPort();
  std::string why;
  const auto a = router.add(loopback(port), "/a", {"GET"}, answering("A"), why);
  const auto b = router.add(loopback(port), "/b", {"GET"}, answering("B"), why);
  ASSERT_NE(a, 0u) << why;
  ASSERT_NE(b, 0u) << why;
  EXPECT_EQ(router.port(a), port);

  auto client = clientOn(port);
  EXPECT_EQ(client.get("/a").body, "A");
  EXPECT_EQ(client.get("/b").body, "B");

  router.remove(a);
  EXPECT_EQ(client.get("/a").status, 404);
  EXPECT_EQ(client.get("/b").body, "B");

  // The last route going frees the port.
  router.remove(b);
  PhTcpListener listener;
  EXPECT_TRUE(listener.listen(loopback(port)));
}

TEST(PhHttpRouterTest, APathAndMethodHaveOneOwner) {
  PhHttpRouter router;
  const uint16_t port = freeTcpPort();
  std::string why;
  const auto first =
      router.add(loopback(port), "/hook", {"POST"}, answering("1"), why);
  ASSERT_NE(first, 0u) << why;
  EXPECT_EQ(
      router.add(loopback(port), "/hook", {"GET", "POST"}, answering("2"), why),
      0u);
  EXPECT_NE(why.find("/hook"), std::string::npos) << why;
  // Another method on the path is another route.
  const auto reading =
      router.add(loopback(port), "/hook", {"GET"}, answering("read"), why);
  EXPECT_NE(reading, 0u) << why;

  auto client = clientOn(port);
  EXPECT_EQ(client.post("/hook", "", "text/plain").body, "1");
  EXPECT_EQ(client.get("/hook").body, "read");
  router.remove(first);
  router.remove(reading);
}

TEST(PhHttpRouterTest, SaysWhichMethodsAPathTakes) {
  PhHttpRouter router;
  std::string why;
  const auto route =
      router.add(loopback(0), "/only-get", {"GET"}, answering("ok"), why);
  ASSERT_NE(route, 0u) << why;
  auto client = clientOn(router.port(route));
  const auto posted = client.post("/only-get", "x", "text/plain");
  EXPECT_EQ(posted.status, 405);
  EXPECT_EQ(posted.header("Allow"), "GET");
  EXPECT_EQ(client.get("/elsewhere").status, 404);
  router.remove(route);
}

TEST(PhHttpRouterTest, ABodyOverItsRoutesLimitIsRefused) {
  PhHttpRouter router;
  std::string why;
  std::atomic<int> handled{0};
  const auto route = router.add(
      loopback(0), "/small", {"POST"},
      [&](const PhHttpServer::Request &request, PhHttpServer::Reply &reply) {
        ++handled;
        reply.set(200, std::to_string(request.body.size()));
      },
      why, 16);
  ASSERT_NE(route, 0u) << why;
  auto client = clientOn(router.port(route));
  EXPECT_EQ(client.post("/small", std::string(16, 'x'), "text/plain").body,
            "16");
  EXPECT_EQ(client.post("/small", std::string(17, 'x'), "text/plain").status,
            413);
  EXPECT_EQ(handled, 1);
  router.remove(route);
}

TEST(PhHttpRouterTest, APortServedWithoutTlsTakesNoRouteWithIt) {
  PhHttpRouter router;
  std::string why;
  const auto plain =
      router.add(loopback(0), "/a", {"GET"}, answering("A"), why);
  ASSERT_NE(plain, 0u) << why;
  EXPECT_EQ(router.add(loopback(router.port(plain)), "/b", {"GET"},
                       answering("B"), why, PhHttpServer::kDefaultMaxBodySize,
                       {"cert.pem", "key.pem"}),
            0u);
  EXPECT_NE(why.find("not HTTPS"), std::string::npos) << why;
  router.remove(plain);
}

TEST(PhHttpRouterTest, APortAnotherProgramHasIsSaidSo) {
  PhTcpListener other;
  ASSERT_TRUE(other.listen(loopback(0)));
  PhHttpRouter router;
  std::string why;
  EXPECT_EQ(router.add(loopback(other.localEndpoint().port()), "/a", {"GET"},
                       answering("A"), why),
            0u);
  EXPECT_NE(why.find("cannot be served"), std::string::npos) << why;
}

TEST(PhHttpRouterTest, RemovingWaitsForTheHandlersRunning) {
  PhHttpRouter router;
  std::string why;
  std::atomic<bool> started{false};
  std::atomic<bool> finished{false};
  const auto route = router.add(
      loopback(0), "/slow", {"POST"},
      [&](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
        started = true;
        std::this_thread::sleep_for(300ms);
        finished = true;
        reply.set(200, "done");
      },
      why);
  ASSERT_NE(route, 0u) << why;
  const uint16_t port = router.port(route);
  std::thread caller(
      [port] { clientOn(port).post("/slow", "", "text/plain"); });
  ASSERT_TRUE(eventually([&] { return started.load(); }));
  router.remove(route);
  EXPECT_TRUE(finished);
  caller.join();
}

TEST(PhHttpRouterTest, RemovingEndsItsStreams) {
  PhHttpRouter router;
  std::string why;
  std::atomic<bool> streaming{false};
  const auto route = router.addStream(
      loopback(0), "/live", "text/plain",
      [&](const PhHttpServer::Request &, PhHttpServer::StreamWriter &write) {
        streaming = true;
        while (write("x", 1))
          std::this_thread::sleep_for(10ms);
      },
      why);
  ASSERT_NE(route, 0u) << why;
  const uint16_t port = router.port(route);
  std::thread watcher([port] {
    clientOn(port).getStream("/live",
                             [](const char *, size_t) { return true; });
  });
  ASSERT_TRUE(eventually([&] { return streaming.load(); }));
  const auto before = std::chrono::steady_clock::now();
  router.remove(route);
  EXPECT_LT(std::chrono::steady_clock::now() - before, 2s);
  watcher.join();
}

TEST(PhHttpRouterTest, AHandlerKnowsWhoAsked) {
  PhHttpRouter router;
  std::string why;
  std::string from;
  const auto route = router.add(
      loopback(0), "/who", {"GET"},
      [&](const PhHttpServer::Request &request, PhHttpServer::Reply &reply) {
        from = request.remoteAddress;
        reply.set(200, "");
      },
      why);
  ASSERT_NE(route, 0u) << why;
  clientOn(router.port(route)).get("/who");
  EXPECT_EQ(from, "127.0.0.1");
  router.remove(route);
}

TEST(PhHttpRouterTest, APatternServesThePathsItMatchesAfterThoseWrittenOut) {
  PhHttpRouter router;
  std::string why;
  const auto any =
      router.add(loopback(0), "/hls/.+", {"GET"}, answering("pattern"), why);
  ASSERT_NE(any, 0u) << why;
  const uint16_t port = router.port(any);
  const auto exact = router.add(loopback(port), "/hls/index.m3u8", {"GET"},
                                answering("exact"), why);
  ASSERT_NE(exact, 0u) << why;
  EXPECT_EQ(
      router.add(loopback(port), "/broken/(", {"GET"}, answering(""), why), 0u);

  auto client = clientOn(port);
  EXPECT_EQ(client.get("/hls/segment1.ts").body, "pattern");
  EXPECT_EQ(client.get("/hls/index.m3u8").body, "exact");
  EXPECT_EQ(client.get("/hls/").status, 404);
  router.remove(exact);
  router.remove(any);
}

TEST(PhHttpRouterTest, AWebSocketIsServedNextToAPage) {
  PhHttpRouter router;
  const uint16_t port = freeTcpPort();
  std::string why;
  ASSERT_NE(router.add(loopback(port), "/.*", {"GET"}, answering("page"), why),
            0u)
      << why;
  std::atomic<bool> open{true};
  std::atomic<int> running{0};
  using Socket = PhHttpServer::Socket;
  const auto sockets = router.addSocket(
      loopback(port), "/.*",
      [&](const PhHttpServer::Request &request, PhHttpServer::Reply &reply) {
        if (open && request.path == "/live")
          return true;
        reply.set(403, "no");
        return false;
      },
      [&](const PhHttpServer::Request &request, Socket &socket) {
        ++running;
        socket.sendText(request.path);
        std::string message;
        for (;;) {
          const auto received = socket.receive(message, 10ms);
          if (received == Socket::Received::Closed)
            break;
          if (received == Socket::Received::Text)
            socket.sendText("said " + message);
          else if (received == Socket::Received::Binary)
            socket.sendBinary(message);
        }
        --running;
      },
      why);
  ASSERT_NE(sockets, 0u) << why;

  const std::string url = "ws://127.0.0.1:" + std::to_string(port);
  PhWebSocket client;
  ASSERT_TRUE(client.connect(url + "/live"));
  PhWebSocket::Message message;
  ASSERT_TRUE(client.receive(message));
  EXPECT_EQ(message.data, "/live");
  // Quiet for a while, it stays.
  std::this_thread::sleep_for(100ms);
  ASSERT_TRUE(client.sendText("this"));
  ASSERT_TRUE(client.receive(message));
  EXPECT_EQ(message.data, "said this");
  const std::string bytes("a\0b", 3);
  ASSERT_TRUE(client.sendBinary(bytes.data(), bytes.size()));
  ASSERT_TRUE(client.receive(message));
  EXPECT_TRUE(message.binary);
  EXPECT_EQ(message.data, bytes);
  EXPECT_EQ(clientOn(port).get("/live").body, "page");

  // Refused before it is one.
  EXPECT_FALSE(PhWebSocket().connect(url + "/other"));
  open = false;
  EXPECT_FALSE(PhWebSocket().connect(url + "/live"));

  // The route gone, so are its sockets, and soon.
  const auto before = std::chrono::steady_clock::now();
  router.remove(sockets);
  EXPECT_EQ(running, 0);
  EXPECT_LT(std::chrono::steady_clock::now() - before, 2s);
  EXPECT_FALSE(client.receive(message));
  EXPECT_FALSE(PhWebSocket().connect(url + "/live"));
  EXPECT_EQ(clientOn(port).get("/").body, "page");
}

TEST(PhHttpAccessTest, ANameOfTheInternetIsNoLocalOne) {
  const auto asks = [](const std::string &host) {
    PhHttpServer::Request request;
    request.headers["Host"] = host;
    return phAsksByLocalName(request);
  };
  for (const char *host : {"127.0.0.1:8109", "192.168.0.7", "[::1]:8109",
                           "localhost:8109", "studio", "studio.LOCAL:8109"})
    EXPECT_TRUE(asks(host)) << host;
  for (const char *host : {"example.com:8109", "local.example.com", ".local",
                           "", "127.0.0.1.example.com"})
    EXPECT_FALSE(asks(host)) << host;
}
