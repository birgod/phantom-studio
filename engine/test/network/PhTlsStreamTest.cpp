#include "network/PhTlsStream.hpp"

#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTcpListener.hpp"
#include "network/PhTcpSocket.hpp"
#include "PhTestCertificates.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <string>
#include <thread>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

namespace {

namespace fs = std::filesystem;

// One connection on the loopback: the server's side runs `serve` on its own
// thread, the test is the client.
class TlsStreamFixture : public ::testing::Test {
protected:
  fs::path dir =
      fs::temp_directory_path() /
      ("ph-tls-stream-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  PhTcpListener listener;
  std::jthread server;

  void SetUp() override {
    fs::create_directories(dir);
    ASSERT_TRUE(listener.listen(PhEndpoint(PhIpAddress::loopback(), 0)));
  }

  void TearDown() override {
    if (server.joinable())
      server.join();
    std::error_code ec;
    fs::remove_all(dir, ec);
  }

  uint16_t port() const { return listener.localEndpoint().port(); }

  std::string write(const std::string &name, const char *contents) {
    const fs::path path = dir / name;
    std::ofstream(path, std::ios::binary) << contents;
    return path.string();
  }

  void serve(std::function<void(PhTlsStream &)> talk) {
    server = std::jthread([this, talk = std::move(talk)] {
      PhTlsStream stream;
      stream.adopt(listener.accept());
      talk(stream);
    });
  }

  // TLS from the start with `cert`, then each line read is sent back.
  void serveEcho(const char *cert, const char *key) {
    const std::string certPath = write("server-cert.pem", cert);
    const std::string keyPath = write("server-key.pem", key);
    serve([certPath, keyPath](PhTlsStream &stream) {
      if (!stream.startServerTls(certPath, keyPath, 5s))
        return;
      std::string line;
      while (stream.readLine(line, 5s))
        stream.write(line + "\r\n");
    });
  }
};

} // namespace

TEST_F(TlsStreamFixture, AVerifiedConnectionCarriesLines) {
  serveEcho(kCertificate, kPrivateKey);
  PhTlsStream client;
  ASSERT_TRUE(client.connect("127.0.0.1", port(), 5s)) << client.error();
  ASSERT_TRUE(client.startClientTls({true, write("ca.pem", kCertificate)}, 5s))
      << client.error();
  EXPECT_TRUE(client.isTls());
  ASSERT_TRUE(client.write("hello\r\nsecond line\r\n"));
  std::string line;
  ASSERT_TRUE(client.readLine(line, 5s)) << client.error();
  EXPECT_EQ(line, "hello");
  ASSERT_TRUE(client.readLine(line, 5s)) << client.error();
  EXPECT_EQ(line, "second line");
  client.close();
}

TEST_F(TlsStreamFixture, AHostNameIsCheckedThroughTheHandshake) {
  serveEcho(kCertificate, kPrivateKey);
  PhTlsStream client;
  ASSERT_TRUE(client.connect("localhost", port(), 5s)) << client.error();
  ASSERT_TRUE(client.startClientTls({true, write("ca.pem", kCertificate)}, 5s))
      << client.error();
  ASSERT_TRUE(client.write("by name\r\n"));
  std::string line;
  ASSERT_TRUE(client.readLine(line, 5s));
  EXPECT_EQ(line, "by name");
  client.close();
}

TEST_F(TlsStreamFixture, AnUntrustedCertificateIsRefused) {
  serveEcho(kCertificate, kPrivateKey);
  PhTlsStream client;
  ASSERT_TRUE(client.connect("127.0.0.1", port(), 5s));
  EXPECT_FALSE(
      client.startClientTls({true, write("ca.pem", kOtherCertificate)}, 5s));
  EXPECT_NE(client.error().find("not trusted"), std::string::npos)
      << client.error();
  EXPECT_FALSE(client.isTls());
  client.close();
}

// A certificate the client trusts, but for another name: refused for an
// address (checked after the handshake) and for a name (in it).
TEST_F(TlsStreamFixture, ACertificateForAnotherHostIsRefusedByAddress) {
  serveEcho(kElsewhereCertificate, kElsewherePrivateKey);
  PhTlsStream client;
  ASSERT_TRUE(client.connect("127.0.0.1", port(), 5s));
  EXPECT_FALSE(client.startClientTls(
      {true, write("ca.pem", kElsewhereCertificate)}, 5s));
  EXPECT_NE(client.error().find("not for 127.0.0.1"), std::string::npos)
      << client.error();
  client.close();
}

TEST_F(TlsStreamFixture, ACertificateForAnotherHostIsRefusedByName) {
  serveEcho(kElsewhereCertificate, kElsewherePrivateKey);
  PhTlsStream client;
  ASSERT_TRUE(client.connect("localhost", port(), 5s));
  EXPECT_FALSE(client.startClientTls(
      {true, write("ca.pem", kElsewhereCertificate)}, 5s));
  EXPECT_FALSE(client.error().empty());
  client.close();
}

TEST_F(TlsStreamFixture, VerificationCanBeTurnedOff) {
  serveEcho(kElsewhereCertificate, kElsewherePrivateKey);
  PhTlsStream client;
  ASSERT_TRUE(client.connect("127.0.0.1", port(), 5s));
  ASSERT_TRUE(client.startClientTls({false, ""}, 5s)) << client.error();
  ASSERT_TRUE(client.write("anyway\r\n"));
  std::string line;
  ASSERT_TRUE(client.readLine(line, 5s));
  EXPECT_EQ(line, "anyway");
  client.close();
}

TEST_F(TlsStreamFixture, StartTlsUpgradesATalkBegunInTheClear) {
  const std::string certPath = write("server-cert.pem", kCertificate);
  const std::string keyPath = write("server-key.pem", kPrivateKey);
  serve([certPath, keyPath](PhTlsStream &stream) {
    stream.write("220 ready\r\n");
    std::string line;
    if (!stream.readLine(line, 5s) || line != "STARTTLS")
      return;
    stream.write("220 go ahead\r\n");
    if (!stream.startServerTls(certPath, keyPath, 5s))
      return;
    stream.write("250 secure\r\n");
    stream.readLine(line, 5s); // until the client is done
  });

  PhTlsStream client;
  ASSERT_TRUE(client.connect("127.0.0.1", port(), 5s));
  std::string line;
  ASSERT_TRUE(client.readLine(line, 5s));
  EXPECT_EQ(line, "220 ready");
  EXPECT_FALSE(client.isTls());
  ASSERT_TRUE(client.write("STARTTLS\r\n"));
  ASSERT_TRUE(client.readLine(line, 5s));
  ASSERT_EQ(line, "220 go ahead");
  ASSERT_TRUE(client.startClientTls({true, write("ca.pem", kCertificate)}, 5s))
      << client.error();
  ASSERT_TRUE(client.readLine(line, 5s)) << client.error();
  EXPECT_EQ(line, "250 secure");
  client.write("bye\r\n");
  client.close();
}

// STARTTLS: what the server said in the clear and the client had not taken
// yet is not read after TLS starts. A man in the middle could have put it
// there (CVE-2011-0411 and its kin).
TEST_F(TlsStreamFixture, BytesBufferedBeforeTlsAreNotReadAfter) {
  const std::string certPath = write("server-cert.pem", kCertificate);
  const std::string keyPath = write("server-key.pem", kPrivateKey);
  serve([certPath, keyPath](PhTlsStream &stream) {
    // The go-ahead and a forged line in one segment, as a man in the middle
    // would append it.
    stream.write("220 go ahead\r\n250 forged\r\n");
    if (!stream.startServerTls(certPath, keyPath, 5s))
      return;
    stream.write("250 secure\r\n");
    std::string line;
    stream.readLine(line, 5s);
  });

  PhTlsStream client;
  ASSERT_TRUE(client.connect("127.0.0.1", port(), 5s));
  std::string line;
  ASSERT_TRUE(client.readLine(line, 5s));
  ASSERT_EQ(line, "220 go ahead");
  ASSERT_TRUE(client.startClientTls({true, write("ca.pem", kCertificate)}, 5s))
      << client.error();
  ASSERT_TRUE(client.readLine(line, 5s)) << client.error();
  EXPECT_EQ(line, "250 secure");
  client.write("bye\r\n");
  client.close();
}

TEST_F(TlsStreamFixture, AReadGivesUpAfterItsTimeout) {
  std::promise<void> done;
  // The server's own copy: it is joined in TearDown, after this body's locals
  // are gone (macOS aborts a wait on a destroyed future).
  serve([finished = done.get_future().share()](PhTlsStream &) {
    finished.wait();
  });
  PhTlsStream client;
  ASSERT_TRUE(client.connect("127.0.0.1", port(), 5s));
  char byte;
  const auto start = std::chrono::steady_clock::now();
  EXPECT_EQ(client.read(&byte, 1, 100ms), -1);
  EXPECT_TRUE(client.timedOut());
  EXPECT_LT(std::chrono::steady_clock::now() - start, 3s);
  done.set_value();
}

TEST_F(TlsStreamFixture, ShutdownWakesAReadThatWaitsForGood) {
  std::promise<void> done;
  // The server's own copy: it is joined in TearDown, after this body's locals
  // are gone (macOS aborts a wait on a destroyed future).
  serve([finished = done.get_future().share()](PhTlsStream &) {
    finished.wait();
  });
  PhTlsStream client;
  ASSERT_TRUE(client.connect("127.0.0.1", port(), 5s));
  std::thread stopper([&client] {
    std::this_thread::sleep_for(100ms);
    client.shutdown();
  });
  std::string line;
  const auto start = std::chrono::steady_clock::now();
  EXPECT_FALSE(client.readLine(line, PhTlsStream::kForever));
  EXPECT_LT(std::chrono::steady_clock::now() - start, 3s);
  stopper.join();
  done.set_value();
}

TEST_F(TlsStreamFixture, LinesAndExactReadsSpanWhatArrivesInPieces) {
  serve([](PhTlsStream &stream) {
    for (const char *piece : {"fir", "st\r\nsec", "ond\nab", "cdef"}) {
      stream.write(piece);
      std::this_thread::sleep_for(20ms);
    }
    std::string line;
    stream.readLine(line, 5s);
  });
  PhTlsStream client;
  ASSERT_TRUE(client.connect("127.0.0.1", port(), 5s));
  std::string line;
  ASSERT_TRUE(client.readLine(line, 5s));
  EXPECT_EQ(line, "first");
  ASSERT_TRUE(client.readLine(line, 5s));
  EXPECT_EQ(line, "second");
  char bytes[6] = {};
  ASSERT_TRUE(client.readExact(bytes, 6, 5s));
  EXPECT_EQ(std::string(bytes, 6), "abcdef");
  client.write("bye\r\n");
}

TEST_F(TlsStreamFixture, ALineTooLongIsRefused) {
  serve([](PhTlsStream &stream) {
    // Not string + "\r\n": GCC 14 takes that append for a write past the
    // short-string buffer (-Wstringop-overflow).
    std::string tooLong(302, 'x');
    tooLong[300] = '\r';
    tooLong[301] = '\n';
    stream.write(tooLong);
    std::string line;
    stream.readLine(line, 5s);
  });
  PhTlsStream client;
  ASSERT_TRUE(client.connect("127.0.0.1", port(), 5s));
  std::string line;
  EXPECT_FALSE(client.readLine(line, 5s, 100));
  EXPECT_NE(client.error().find("too long"), std::string::npos);
  client.write("bye\r\n");
}

TEST(PhTlsStream, AClosedPortIsRefused) {
  uint16_t port = 0;
  {
    PhTcpListener listener;
    ASSERT_TRUE(listener.listen(PhEndpoint(PhIpAddress::loopback(), 0)));
    port = listener.localEndpoint().port();
  }
  PhTlsStream client;
  EXPECT_FALSE(client.connect("127.0.0.1", port, 5s));
  EXPECT_EQ(client.error(), "connection refused");
}

TEST(PhTlsStream, AnUnknownHostSaysSo) {
  PhTlsStream client;
  EXPECT_FALSE(client.connect("no-such-host.invalid", 25, 5s));
  EXPECT_NE(client.error().find("no-such-host.invalid"), std::string::npos);
}
