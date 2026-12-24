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

namespace {

using Received = PhWebSocket::Received;
using namespace std::chrono_literals;

// A WebSocket whose other end is a plain connection, to say on it what no
// PhWebSocket would.
class RawPeer {
public:
  RawPeer() {
    PhTcpListener listener;
    listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    auto accepted = std::async(std::launch::async,
                               [&] { return ws.accept(listener.accept()); });
    raw.connect("127.0.0.1", listener.localEndpoint().port(), 5s);
    raw.write("GET / HTTP/1.1\r\nSec-WebSocket-Key: x\r\n\r\n", 5s);
    std::string line;
    do
      isOpen = raw.readLine(line, 5s);
    while (isOpen && !line.empty());
    isOpen = accepted.get() && isOpen;
  }

  // The start of a frame that says it has `size` bytes, and `payload` of it.
  void say(uint8_t head, uint8_t size, std::string_view payload = {}) {
    std::string frame{static_cast<char>(head), static_cast<char>(size)};
    raw.write(frame.append(payload), 5s);
  }

  PhWebSocket ws;
  PhTlsStream raw;
  bool isOpen = false;
};

// Answers one request with `answer`, whatever it is.
class OneAnswer {
public:
  explicit OneAnswer(std::string answer) {
    _listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    _thread = std::jthread([this, answer = std::move(answer)] {
      PhTlsStream stream;
      stream.adopt(_listener.accept());
      std::string line;
      while (stream.readLine(line, 5s) && !line.empty()) {
      }
      stream.write(answer, 5s);
      stream.readLine(line, 5s); // until the client goes
    });
  }
  std::string url() const {
    return "ws://127.0.0.1:" +
           std::to_string(_listener.localEndpoint().port()) + "/";
  }

private:
  PhTcpListener _listener;
  std::jthread _thread;
};

} // namespace

TEST(PhWebSocket, WaitsNoLongerThanItIsTold) {
  RawPeer peer;
  ASSERT_TRUE(peer.isOpen);
  PhWebSocket::Message msg;
  EXPECT_EQ(peer.ws.receive(msg, 0ms), Received::Nothing);
  EXPECT_EQ(peer.ws.receive(msg, 50ms), Received::Nothing);
  EXPECT_TRUE(peer.ws.isConnected());

  peer.say(0x81, 2, "hi");
  ASSERT_EQ(peer.ws.receive(msg, 5s), Received::Message);
  EXPECT_EQ(msg.data, "hi");
}

// The timeout passes between two frames of one message, with a ping among them.
TEST(PhWebSocket, KeepsTheStartOfAMessageOverATimeout) {
  RawPeer peer;
  ASSERT_TRUE(peer.isOpen);
  PhWebSocket::Message msg;
  peer.say(0x01, 3, "one"); // not the last
  EXPECT_EQ(peer.ws.receive(msg, 50ms), Received::Nothing);
  peer.say(0x89, 0); // a ping
  EXPECT_EQ(peer.ws.receive(msg, 50ms), Received::Nothing);
  peer.say(0x80, 3, "two");
  ASSERT_EQ(peer.ws.receive(msg, 5s), Received::Message);
  EXPECT_EQ(msg.data, "onetwo");
  EXPECT_FALSE(msg.binary);
}

// The length is the other end's word for it: no memory is had for it.
TEST(PhWebSocket, RefusesAMessageThatIsTooLarge) {
  RawPeer peer;
  ASSERT_TRUE(peer.isOpen);
  peer.say(0x82, 127, std::string("\x7f\xff\xff\xff\xff\xff\xff\xff", 8));
  PhWebSocket::Message msg;
  EXPECT_EQ(peer.ws.receive(msg, 5s), Received::Closed);
  EXPECT_NE(peer.ws.error().find("larger than"), std::string::npos)
      << peer.ws.error();
  EXPECT_FALSE(peer.ws.isConnected());
}

TEST(PhWebSocket, CountsAllFramesOfAMessageForItsSize) {
  RawPeer peer;
  ASSERT_TRUE(peer.isOpen);
  peer.ws.setMaxMessageSize(5);
  PhWebSocket::Message msg;
  peer.say(0x81, 5, "whole");
  ASSERT_EQ(peer.ws.receive(msg, 5s), Received::Message);
  EXPECT_EQ(msg.data, "whole");
  peer.say(0x01, 3, "one");
  peer.say(0x80, 3, "two");
  EXPECT_EQ(peer.ws.receive(msg, 5s), Received::Closed);
}

TEST(PhWebSocket, SaysWhyTheOtherEndClosed) {
  RawPeer peer;
  ASSERT_TRUE(peer.isOpen);
  peer.say(0x88, 5,
           "\x03\xe9"
           "bye"); // 1001
  PhWebSocket::Message msg;
  EXPECT_FALSE(peer.ws.receive(msg));
  EXPECT_EQ(peer.ws.error(), "closed by the other end (1001: bye)");
}

// One thread sends as fast as it can while the other end goes away and the
// receiving one lets the connection go.
TEST(PhWebSocket, ClosesUnderASender) {
  for (int i = 0; i < 20; ++i) {
    RawPeer peer;
    ASSERT_TRUE(peer.isOpen);
    std::jthread sender([&] {
      const std::string text(100000, 'x');
      while (peer.ws.sendText(text)) {
      }
    });
    std::this_thread::sleep_for(2ms);
    peer.raw.close();
    PhWebSocket::Message msg;
    EXPECT_EQ(peer.ws.receive(msg, 5s), Received::Closed);
  }
}

TEST(PhWebSocket, SaysWhatAServerAnswersInstead) {
  {
    OneAnswer server("HTTP/1.1 404 Not Found\r\nX-Room: 101 \r\n\r\n");
    PhWebSocket ws;
    EXPECT_FALSE(ws.connect(server.url()));
    EXPECT_EQ(ws.error(), "the server answers HTTP/1.1 404 Not Found");
  }
  OneAnswer server("HTTP/1.1 101 Switching Protocols\r\n\r\n");
  PhWebSocket ws;
  EXPECT_FALSE(ws.connect(server.url()));
  EXPECT_EQ(ws.error(), "the server does not speak WebSocket");
}

TEST(PhWebSocket, GivesUpOnAServerThatSaysNothing) {
  PhTcpListener listener;
  ASSERT_TRUE(listener.listen(PhEndpoint(PhIpAddress::loopback(), 0)));
  PhWebSocket ws;
  ws.setConnectTimeout(100ms);
  EXPECT_FALSE(ws.connect("ws://127.0.0.1:" +
                          std::to_string(listener.localEndpoint().port())));
  EXPECT_EQ(ws.error(), "timed out");
}

TEST(PhWebSocket, RejectsBadPorts) {
  for (const char *url :
       {"ws://127.0.0.1:abc/", "ws://127.0.0.1:/", "ws://127.0.0.1:0/",
        "ws://127.0.0.1:80x/", "ws://127.0.0.1:99999999999/", "ws://[::1]:x/",
        "ws://[::1]80/", "ws:///"}) {
    PhWebSocket ws;
    EXPECT_FALSE(ws.connect(url)) << url;
    EXPECT_NE(ws.error().find("not a ws://"), std::string::npos) << url;
  }
}
