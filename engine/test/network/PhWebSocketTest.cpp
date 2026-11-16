#include "network/PhWebSocket.hpp"

#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTcpListener.hpp"
#include "network/PhTcpSocket.hpp"

#include <cstring>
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
