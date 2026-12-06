#include "network/PhWebSocket.hpp"

#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTcpListener.hpp"
#include "network/PhTcpSocket.hpp"
#include "network/PhTlsStream.hpp"
#include "PhTestCertificates.hpp"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

// Runs a one-connection WebSocket echo server on a background thread.
class EchoServer {
public:
  bool start() {
    if (!_listener.listen(PhEndpoint(PhIpAddress::loopback(), 0))) {
      return false;
    }
    _port = _listener.localEndpoint().port();
    _thread = std::jthread([this] { run(); });
    return _port != 0;
  }

  uint16_t port() const { return _port; }
  void join() { _thread.join(); }

private:
  void run() {
    auto conn = _listener.accept();
    if (!conn) {
      return;
    }
    PhWebSocket server;
    if (!server.accept(std::move(conn))) {
      return;
    }
    PhWebSocket::Message msg;
    while (server.receive(msg)) {
      if (msg.binary) {
        server.sendBinary(msg.data.data(), msg.data.size());
      } else {
        server.sendText(msg.data);
      }
    }
  }

  PhTcpListener _listener;
  std::jthread _thread;
  uint16_t _port = 0;
};

} // namespace

TEST(PhWebSocket, TextEcho) {
  EchoServer server;
  ASSERT_TRUE(server.start());

  PhWebSocket client;
  ASSERT_TRUE(
      client.connect("ws://127.0.0.1:" + std::to_string(server.port()) + "/"));
  ASSERT_TRUE(client.isConnected());

  ASSERT_TRUE(client.sendText("hello"));
  PhWebSocket::Message msg;
  ASSERT_TRUE(client.receive(msg));
  EXPECT_FALSE(msg.binary);
  EXPECT_EQ(msg.data, "hello");

  client.close();
  server.join();
}

TEST(PhWebSocket, BinaryEcho) {
  EchoServer server;
  ASSERT_TRUE(server.start());

  PhWebSocket client;
  ASSERT_TRUE(
      client.connect("ws://127.0.0.1:" + std::to_string(server.port()) + "/"));

  const unsigned char payload[] = {1, 2, 3, 0, 5, 255};
  ASSERT_TRUE(client.sendBinary(payload, sizeof(payload)));
  PhWebSocket::Message msg;
  ASSERT_TRUE(client.receive(msg));
  EXPECT_TRUE(msg.binary);
  ASSERT_EQ(msg.data.size(), sizeof(payload));
  EXPECT_EQ(0, std::memcmp(msg.data.data(), payload, sizeof(payload)));

  client.close();
  server.join();
}

TEST(PhWebSocket, ExtendedLengthMessage) {
  EchoServer server;
  ASSERT_TRUE(server.start());

  PhWebSocket client;
  ASSERT_TRUE(
      client.connect("ws://127.0.0.1:" + std::to_string(server.port()) + "/"));

  const std::string big(5000, 'x'); // exercises 16-bit extended length
  ASSERT_TRUE(client.sendText(big));
  PhWebSocket::Message msg;
  ASSERT_TRUE(client.receive(msg));
  EXPECT_EQ(msg.data, big);

  client.close();
  server.join();
}

TEST(PhWebSocket, RejectsBadScheme) {
  PhWebSocket client;
  EXPECT_FALSE(client.connect("http://127.0.0.1:9/"));
}

namespace {

// A TLS server that takes one connection and hands back the first line said
// in it: whether the client got as far as speaking over TLS.
class TlsLineServer {
public:
  explicit TlsLineServer(const std::filesystem::path &dir) {
    std::filesystem::create_directories(dir);
    _cert = write(dir / "cert.pem", kCertificate);
    _key = write(dir / "key.pem", kPrivateKey);
    _listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    _thread = std::jthread([this, done = std::move(_promise)]() mutable {
      PhTlsStream stream;
      stream.adopt(_listener.accept());
      std::string line;
      if (stream.startServerTls(_cert, _key, std::chrono::seconds(5)))
        stream.readLine(line, std::chrono::seconds(5));
      done.set_value(line);
    });
  }

  uint16_t port() const { return _listener.localEndpoint().port(); }
  std::string firstLine() { return _line.get(); }
  const std::string &cert() const { return _cert; }

private:
  static std::string write(const std::filesystem::path &path,
                           const char *contents) {
    std::ofstream(path, std::ios::binary) << contents;
    return path.string();
  }

  PhTcpListener _listener;
  std::string _cert;
  std::string _key;
  std::promise<std::string> _promise;
  std::future<std::string> _line = _promise.get_future();
  std::jthread _thread;
};

std::filesystem::path scratch(const char *name) {
  return std::filesystem::temp_directory_path() /
         (std::string(name) + "-" +
          std::to_string(
              std::chrono::steady_clock::now().time_since_epoch().count()));
}

} // namespace

// wss:// verifies the server like HTTPS does: a certificate this machine does
// not trust is refused before anything is said.
TEST(PhWebSocket, SecureConnectionsAreVerified) {
  const auto dir = scratch("ph-wss-refused");
  {
    TlsLineServer server(dir);
    PhWebSocket ws;
    EXPECT_FALSE(
        ws.connect("wss://127.0.0.1:" + std::to_string(server.port()) + "/"));
    EXPECT_NE(ws.error().find("not trusted"), std::string::npos) << ws.error();
    EXPECT_EQ(server.firstLine(), "");
  }
  std::filesystem::remove_all(dir);
}

TEST(PhWebSocket, SecureConnectionsTrustTheAuthorityGiven) {
  const auto dir = scratch("ph-wss-trusted");
  {
    TlsLineServer server(dir);
    PhWebSocket ws;
    ws.setCaCertPath(server.cert());
    std::thread client([&] {
      ws.connect("wss://127.0.0.1:" + std::to_string(server.port()) + "/chat");
    });
    EXPECT_EQ(server.firstLine(), "GET /chat HTTP/1.1");
    client.join();
  }
  std::filesystem::remove_all(dir);
}
