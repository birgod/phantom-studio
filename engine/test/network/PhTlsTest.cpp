#include "network/PhEndpoint.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhHttpServer.hpp"
#include "network/PhIpAddress.hpp"
#include "PhTestCertificates.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// HTTPS through cpp-httplib and Mbed TLS, end to end on the loopback: the
// server presents a certificate, the client verifies it. Since Mbed TLS 4
// every TLS connection draws its randomness from one process-wide PSA
// generator, which is only safe across threads because the mbedtls recipe
// turns threading on -- so these also make requests from several threads at
// once.
namespace {

namespace fs = std::filesystem;

class TlsServerFixture : public ::testing::Test {
protected:
  fs::path dir =
      fs::temp_directory_path() /
      ("ph-tls-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  std::string certPath;
  PhHttpServer server;

  void SetUp() override {
    fs::create_directories(dir);
    certPath = write("cert.pem", kCertificate);
    const std::string keyPath = write("key.pem", kPrivateKey);
    server.get("/hello",
               [](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
                 reply.set(200, "world", "text/plain");
               });
    ASSERT_TRUE(server.enableTls(certPath, keyPath));
    ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
    ASSERT_NE(server.port(), 0);
  }

  void TearDown() override {
    server.stop();
    std::error_code ec;
    fs::remove_all(dir, ec);
  }

  std::string write(const std::string &name, const char *contents) {
    const fs::path path = dir / name;
    std::ofstream(path, std::ios::binary) << contents;
    return path.string();
  }

  std::string url() const {
    return "https://127.0.0.1:" + std::to_string(server.port());
  }

  PhHttpClient trustingClient() const {
    PhHttpClient client(url());
    client.setReadTimeout(5);
    client.setCaCertPath(certPath);
    return client;
  }
};

} // namespace

TEST_F(TlsServerFixture, AVerifiedRequestGoesThrough) {
  PhHttpClient client = trustingClient();
  const auto res = client.get("/hello");
  EXPECT_EQ(res.status, 200);
  EXPECT_EQ(res.body, "world");
}

// Verification is on by default: a server whose certificate the client cannot
// chain to a CA it trusts is not talked to.
TEST_F(TlsServerFixture, AnUntrustedCertificateIsRefused) {
  PhHttpClient client(url());
  client.setReadTimeout(5);
  client.setCaCertPath(write("other.pem", kOtherCertificate));
  EXPECT_EQ(client.get("/hello").status, 0);
}

// Several clients at once, each its own handshakes: the PSA generator and its
// locks are exercised from every thread together.
TEST_F(TlsServerFixture, ManyThreadsTalkTlsAtOnce) {
  constexpr int kThreads = 8;
  constexpr int kRequests = 5;
  std::atomic<int> succeeded{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t)
    threads.emplace_back([&] {
      for (int i = 0; i < kRequests; ++i) {
        PhHttpClient client = trustingClient();
        const auto res = client.get("/hello");
        if (res.status == 200 && res.body == "world")
          ++succeeded;
      }
    });
  for (auto &thread : threads)
    thread.join();
  EXPECT_EQ(succeeded.load(), kThreads * kRequests);
}
