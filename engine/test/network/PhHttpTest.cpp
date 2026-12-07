#include "network/PhEndpoint.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhHttpServer.hpp"
#include "network/PhHttpSseSink.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTcpListener.hpp"
#include "network/PhTcpSocket.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <stop_token>
#include <string>
#include <thread>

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

// --- Asking again, cancelling, proxies --------------------------------------

using namespace std::chrono_literals;

PhHttpClient::RetryPolicy quickRetries(int retries) {
  PhHttpClient::RetryPolicy policy;
  policy.retries = retries;
  policy.firstDelay = 10ms;
  return policy;
}

class HttpRetryFixture : public ::testing::Test {
protected:
  PhHttpServer server;
  std::atomic<int> hits{0};
  // The first `busy` answers are 503; then 200.
  std::atomic<int> busy{0};
  std::string retryAfter;
  std::atomic<bool> released{false};

  void SetUp() override {
    auto flaky = [this](const PhHttpServer::Request &,
                        PhHttpServer::Reply &reply) {
      if (++hits <= busy) {
        reply.set(retryAfter.empty() ? 503 : 429, "busy", "text/plain");
        if (!retryAfter.empty())
          reply.headers.emplace_back("Retry-After", retryAfter);
        return;
      }
      reply.set(200, "done", "text/plain");
    };
    server.get("/flaky", flaky);
    server.post("/flaky", flaky);
    server.get("/slow", [this](const PhHttpServer::Request &,
                               PhHttpServer::Reply &reply) {
      for (int i = 0; i < 500 && !released; ++i)
        std::this_thread::sleep_for(10ms);
      reply.set(200, "late", "text/plain");
    });
    ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  }

  void TearDown() override {
    released = true;
    server.stop();
  }

  PhHttpClient client() {
    PhHttpClient client(loopbackUrl(server.port()));
    client.setReadTimeout(10);
    return client;
  }
};

TEST_F(HttpRetryFixture, AsksABusyServerAgainUntilItAnswers) {
  busy = 2;
  PhHttpClient http = client();
  http.setRetryPolicy(quickRetries(3));
  const auto response = http.get("/flaky");
  EXPECT_EQ(response.status, 200);
  EXPECT_EQ(response.attempts, 3);
  EXPECT_EQ(hits, 3);
}

TEST_F(HttpRetryFixture, GivesTheLastAnswerWhenTheTriesRunOut) {
  busy = 100;
  PhHttpClient http = client();
  http.setRetryPolicy(quickRetries(2));
  const auto response = http.get("/flaky");
  EXPECT_EQ(response.status, 503);
  EXPECT_EQ(response.attempts, 3);
}

TEST_F(HttpRetryFixture, WithoutAPolicyItAsksOnce) {
  busy = 1;
  const auto response = client().get("/flaky");
  EXPECT_EQ(response.status, 503);
  EXPECT_EQ(hits, 1);
}

// A POST sent twice may do its work twice.
TEST_F(HttpRetryFixture, APostIsAskedAgainOnlyWhenTheCallerSaysSo) {
  busy = 1;
  PhHttpClient http = client();
  http.setRetryPolicy(quickRetries(3));
  EXPECT_EQ(http.post("/flaky", "x", "text/plain").status, 503);
  EXPECT_EQ(hits, 1);

  hits = 0;
  auto policy = quickRetries(3);
  policy.unsafeToo = true;
  http.setRetryPolicy(policy);
  EXPECT_EQ(http.post("/flaky", "x", "text/plain").status, 200);
  EXPECT_EQ(hits, 2);
}

TEST_F(HttpRetryFixture, WaitsAsLongAsRetryAfterSays) {
  busy = 1;
  retryAfter = "1";
  PhHttpClient http = client();
  http.setRetryPolicy(quickRetries(1));
  const auto start = std::chrono::steady_clock::now();
  EXPECT_EQ(http.get("/flaky").status, 200);
  EXPECT_GE(std::chrono::steady_clock::now() - start, 900ms);
}

TEST_F(HttpRetryFixture, ARetryAfterPastTheLongestIsTheAnswer) {
  busy = 1;
  retryAfter = "3600";
  PhHttpClient http = client();
  http.setRetryPolicy(quickRetries(3));
  const auto response = http.get("/flaky");
  EXPECT_EQ(response.status, 429);
  EXPECT_EQ(response.header("retry-after"), "3600");
  EXPECT_EQ(response.attempts, 1);
}

// No answer is worth asking again too.
TEST(PhHttpRetry, AsksAgainWhenNothingAnswers) {
  PhHttpServer closed;
  ASSERT_TRUE(closed.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  const uint16_t port = closed.port();
  closed.stop();
  PhHttpClient http(loopbackUrl(port));
  http.setConnectionTimeout(1);
  http.setRetryPolicy(quickRetries(2));
  const auto response = http.get("/");
  EXPECT_EQ(response.status, 0);
  EXPECT_EQ(response.attempts, 3);
}

TEST_F(HttpRetryFixture, CancelEndsARequestInFlight) {
  PhHttpClient http = client();
  std::thread canceller([&] {
    std::this_thread::sleep_for(200ms);
    http.cancel();
  });
  const auto start = std::chrono::steady_clock::now();
  const auto response = http.get("/slow");
  canceller.join();
  EXPECT_EQ(response.status, 0);
  EXPECT_EQ(response.error, "Canceled");
  EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
  EXPECT_TRUE(http.cancelled());
  // And every call after.
  EXPECT_EQ(http.get("/flaky").error, "Canceled");
  EXPECT_EQ(hits, 0);
}

TEST_F(HttpRetryFixture, CancelEndsAWaitBetweenTries) {
  busy = 100;
  PhHttpClient http = client();
  auto policy = quickRetries(5);
  policy.firstDelay = 20s;
  http.setRetryPolicy(policy);
  std::thread canceller([&] {
    std::this_thread::sleep_for(200ms);
    http.cancel();
  });
  const auto start = std::chrono::steady_clock::now();
  const auto response = http.get("/flaky");
  canceller.join();
  EXPECT_EQ(response.error, "Canceled");
  EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
  EXPECT_EQ(hits, 1);
}

TEST_F(HttpRetryFixture, AStopTokenCancels) {
  PhHttpClient http = client();
  std::stop_source stop;
  http.setStopToken(stop.get_token());
  std::thread stopper([&] {
    std::this_thread::sleep_for(200ms);
    stop.request_stop();
  });
  const auto response = http.get("/slow");
  stopper.join();
  EXPECT_EQ(response.error, "Canceled");

  // One already asked cancels at once.
  PhHttpClient later = client();
  later.setStopToken(stop.get_token());
  EXPECT_TRUE(later.cancelled());
}

// A proxy that answers one request and keeps what it was sent.
class FakeProxy {
public:
  FakeProxy() {
    _listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    _thread = std::thread([this] {
      auto socket = _listener.accept();
      if (!socket)
        return;
      socket->setBlocking(true);
      char buffer[4096];
      while (_request.find("\r\n\r\n") == std::string::npos) {
        const long n = socket->receive(buffer, sizeof(buffer));
        if (n <= 0)
          return;
        _request.append(buffer, static_cast<size_t>(n));
      }
      const std::string reply = "HTTP/1.1 200 OK\r\nContent-Length: "
                                "7\r\nConnection: close\r\n\r\nproxied";
      socket->sendAll(reply.data(), reply.size());
    });
  }
  ~FakeProxy() {
    if (_thread.joinable())
      _thread.join();
  }

  uint16_t port() const { return _listener.localEndpoint().port(); }
  // After the answer.
  std::string request() {
    _thread.join();
    return _request;
  }

private:
  PhTcpListener _listener;
  std::thread _thread;
  std::string _request;
};

TEST(PhHttpProxy, GoesThroughTheProxyItIsGiven) {
  FakeProxy proxy;
  PhHttpClient http("http://example.invalid");
  http.setReadTimeout(5);
  http.setProxy("http://ann:pa%20ss@127.0.0.1:" + std::to_string(proxy.port()));
  const auto response = http.get("/hello");
  EXPECT_EQ(response.status, 200);
  EXPECT_EQ(response.body, "proxied");
  const std::string request = proxy.request();
  EXPECT_TRUE(request.starts_with("GET http://example.invalid/hello "))
      << request;
  // "ann:pa ss"
  EXPECT_NE(request.find("Proxy-Authorization: Basic YW5uOnBhIHNz"),
            std::string::npos)
      << request;
}

class ProxyEnvironment : public ::testing::Test {
protected:
  void SetUp() override { clear(); }
  void TearDown() override { clear(); }

  static void clear() {
    for (const char *name : {"https_proxy", "HTTPS_PROXY", "http_proxy",
                             "HTTP_PROXY", "no_proxy", "NO_PROXY"})
      set(name, nullptr);
  }
  static void set(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value)
      setenv(name, value, 1);
    else
      unsetenv(name);
#endif
  }
};

TEST_F(ProxyEnvironment, ProxyForFollowsTheScheme) {
  EXPECT_EQ(phProxyFor("https://api.example.com/v1"), "");
  set("HTTPS_PROXY", "http://secure:3128");
  set("http_proxy", "http://plain:3128");
  EXPECT_EQ(phProxyFor("https://api.example.com/v1"), "http://secure:3128");
  EXPECT_EQ(phProxyFor("http://api.example.com"), "http://plain:3128");
  // The lower case wins, as curl has it.
  set("https_proxy", "http://lower:3128");
  EXPECT_EQ(phProxyFor("https://api.example.com"), "http://lower:3128");
}

TEST_F(ProxyEnvironment, NoProxyAndThisMachineGoDirect) {
  set("HTTPS_PROXY", "http://proxy:3128");
  set("NO_PROXY", "internal.example, .corp.example:443");
  EXPECT_EQ(phProxyFor("https://internal.example/x"), "");
  EXPECT_EQ(phProxyFor("https://api.internal.example"), "");
  EXPECT_EQ(phProxyFor("https://git.corp.example"), "");
  EXPECT_EQ(phProxyFor("https://notinternal.example"), "http://proxy:3128");
  EXPECT_EQ(phProxyFor("https://127.0.0.1:8443"), "");
  EXPECT_EQ(phProxyFor("https://localhost"), "");
  EXPECT_EQ(phProxyFor("https://[::1]:8443"), "");
  set("NO_PROXY", "*");
  EXPECT_EQ(phProxyFor("https://api.example.com"), "");
}

} // namespace
