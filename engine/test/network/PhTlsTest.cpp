#include "network/PhEndpoint.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhHttpServer.hpp"
#include "network/PhIpAddress.hpp"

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

// Self-signed for 127.0.0.1 and localhost (cpp-httplib matches the host
// against subjectAltName only), valid until 2126. For these tests only.
constexpr const char *kCertificate = R"(-----BEGIN CERTIFICATE-----
MIIBojCCAUegAwIBAgIUfEskpGm2I26/hra6xw090pxL2kAwCgYIKoZIzj0EAwIw
FzEVMBMGA1UEAwwMUGhhbnRvbSB0ZXN0MCAXDTI2MTAzMTEwNTQ1OFoYDzIxMjYx
MDA3MTA1NDU4WjAXMRUwEwYDVQQDDAxQaGFudG9tIHRlc3QwWTATBgcqhkjOPQIB
BggqhkjOPQMBBwNCAAS/uONyPzjNOJYmB5cimvC0zA60P3fgrr+0qb7JNrB1aCCc
qzLBI+8U1v2dDgDMiZzWTX5PM0Q8xe04YdCgcTkno28wbTAdBgNVHQ4EFgQUMoUY
TBCw2ZBq/i1mHp/QGBQRJz8wHwYDVR0jBBgwFoAUMoUYTBCw2ZBq/i1mHp/QGBQR
Jz8wGgYDVR0RBBMwEYcEfwAAAYIJbG9jYWxob3N0MA8GA1UdEwEB/wQFMAMBAf8w
CgYIKoZIzj0EAwIDSQAwRgIhAKSYhiQ13pyOIGX9qp6F5OJeW3MLYHTaF+Qkv6Vr
RNoSAiEAtXntKv+/lHS2wKiLE/BxFGCbiswnq/M+eCZyd26iI+4=
-----END CERTIFICATE-----
)";

constexpr const char *kPrivateKey = R"(-----BEGIN PRIVATE KEY-----
MIGHAgEAMBMGByqGSM49AgEGCCqGSM49AwEHBG0wawIBAQQgjztMjDG0ZGY0cssm
KBEqWOg9fwVWIlR0/1+h9TTLTj2hRANCAAS/uONyPzjNOJYmB5cimvC0zA60P3fg
rr+0qb7JNrB1aCCcqzLBI+8U1v2dDgDMiZzWTX5PM0Q8xe04YdCgcTkn
-----END PRIVATE KEY-----
)";

// Another self-signed certificate, for the same names: a CA the server's
// certificate does not chain to.
constexpr const char *kOtherCertificate = R"(-----BEGIN CERTIFICATE-----
MIIBmjCCAT+gAwIBAgIUZkq4O7oa+uZqP+Ae8eoU1SsEspswCgYIKoZIzj0EAwIw
EzERMA8GA1UEAwwIU3RyYW5nZXIwIBcNMjYxMDMxMTA1NTQyWhgPMjEyNjEwMDcx
MDU1NDJaMBMxETAPBgNVBAMMCFN0cmFuZ2VyMFkwEwYHKoZIzj0CAQYIKoZIzj0D
AQcDQgAE3iyQsi+UIJ+5CSZvIyaSa0cL2jXAeYa/46lR1txSSrxBq1PR6mnJD9yQ
6ok1Zrv7Ese+ZHOsDQGPUI+FfW0YqKNvMG0wHQYDVR0OBBYEFK4bnOVkf3P04+2K
ip8Zy/NZ4IIwMB8GA1UdIwQYMBaAFK4bnOVkf3P04+2Kip8Zy/NZ4IIwMBoGA1Ud
EQQTMBGHBH8AAAGCCWxvY2FsaG9zdDAPBgNVHRMBAf8EBTADAQH/MAoGCCqGSM49
BAMCA0kAMEYCIQC5pgs07egEpNrKu3w3VHzZrGZ4YkiOVPi8osUu6GafMgIhAIex
wBPCWzQvH8PDu8c+qv42tQlUVltYfs9H+Aq6KDJz
-----END CERTIFICATE-----
)";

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
