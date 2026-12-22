#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhSocketPoller.hpp"
#include "network/PhTcpListener.hpp"
#include "network/PhTcpSocket.hpp"
#include "network/PhUdpSocket.hpp"

#include <atomic>
#include <chrono>
#include <thread>

#include <gtest/gtest.h>

TEST(PhIpAddress, ParseIPv4) {
  auto a = PhIpAddress::fromString("127.0.0.1");
  ASSERT_TRUE(a.has_value());
  EXPECT_EQ(a->family(), PhIpAddress::Family::IPv4);
  EXPECT_EQ(a->toString(), "127.0.0.1");
}

TEST(PhIpAddress, ParseIPv6) {
  auto a = PhIpAddress::fromString("::1");
  ASSERT_TRUE(a.has_value());
  EXPECT_EQ(a->family(), PhIpAddress::Family::IPv6);
  EXPECT_EQ(a->toString(), "::1");
}

TEST(PhIpAddress, RejectsInvalid) {
  EXPECT_FALSE(PhIpAddress::fromString("not.an.ip").has_value());
}

TEST(PhTcpSocket, LoopbackSendReceive) {
  PhTcpListener listener;
  ASSERT_TRUE(listener.listen(PhEndpoint(PhIpAddress::loopback(), 0)));
  const uint16_t port = listener.localEndpoint().port();
  ASSERT_NE(port, 0);

  PhTcpSocket client;
  ASSERT_TRUE(client.connect(PhEndpoint(PhIpAddress::loopback(), port)));

  auto server = listener.accept();
  ASSERT_NE(server, nullptr);

  const char msg[] = "hello";
  ASSERT_TRUE(client.sendAll(msg, sizeof(msg)));

  char buf[16] = {};
  const long n = server->receive(buf, sizeof(buf));
  ASSERT_EQ(n, static_cast<long>(sizeof(msg)));
  EXPECT_STREQ(buf, "hello");
}

// shutdown() is how blocking readers are stopped: it must wake a receive on
// another thread even while the peer keeps its end open (Winsock does not by
// itself).
TEST(PhTcpSocket, ShutdownWakesBlockedReceive) {
  PhTcpListener listener;
  ASSERT_TRUE(listener.listen(PhEndpoint(PhIpAddress::loopback(), 0)));
  PhTcpSocket client;
  ASSERT_TRUE(client.connect(
      PhEndpoint(PhIpAddress::loopback(), listener.localEndpoint().port())));
  auto server = listener.accept();
  ASSERT_NE(server, nullptr);

  std::atomic<bool> returned{false};
  std::thread reader([&] {
    char buf[16];
    client.receive(buf, sizeof(buf));
    returned = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  client.shutdown();
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!returned && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_TRUE(returned);
  if (!returned)
    server->close(); // let the reader go so the test can end
  reader.join();
}

// Closing a listener does not wake its accept() on Linux: a server's
// destructor that relied on it hung joining its accept thread.
TEST(PhTcpListener, WakeReturnsABlockedAccept) {
  PhTcpListener listener;
  ASSERT_TRUE(listener.listen(PhEndpoint(PhIpAddress::any(), 0)));
  const uint16_t port = listener.localEndpoint().port();
  std::atomic<bool> returned{false};
  std::thread acceptor([&] {
    listener.accept();
    returned = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  listener.wake();
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!returned && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_TRUE(returned);
  if (!returned) { // let the acceptor go so the test can end
    PhTcpSocket release;
    release.connect(PhEndpoint(PhIpAddress::loopback(), port));
  }
  acceptor.join();
}

TEST(PhUdpSocket, LoopbackSendReceive) {
  PhUdpSocket receiver;
  ASSERT_TRUE(receiver.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
  const uint16_t port = receiver.localEndpoint().port();
  ASSERT_NE(port, 0);

  PhUdpSocket sender;
  const char msg[] = "ping";
  const PhEndpoint to(PhIpAddress::loopback(), port);
  ASSERT_EQ(sender.sendTo(msg, sizeof(msg), to),
            static_cast<long>(sizeof(msg)));

  char buf[16] = {};
  PhEndpoint from;
  const long n = receiver.receiveFrom(buf, sizeof(buf), from);
  ASSERT_EQ(n, static_cast<long>(sizeof(msg)));
  EXPECT_STREQ(buf, "ping");
}

TEST(PhUdpSocket, MulticastInterface) {
  PhUdpSocket socket;
  EXPECT_FALSE(socket.setMulticastInterface(PhIpAddress::loopback()));
  ASSERT_TRUE(socket.open());
  EXPECT_TRUE(socket.setMulticastInterface(PhIpAddress::loopback()));
  EXPECT_FALSE(socket.setMulticastInterface(
      PhIpAddress::loopback(PhIpAddress::Family::IPv6)));
}

TEST(PhSocketPoller, DetectsReadable) {
  PhTcpListener listener;
  ASSERT_TRUE(listener.listen(PhEndpoint(PhIpAddress::loopback(), 0)));
  const uint16_t port = listener.localEndpoint().port();

  PhTcpSocket client;
  ASSERT_TRUE(client.connect(PhEndpoint(PhIpAddress::loopback(), port)));
  auto server = listener.accept();
  ASSERT_NE(server, nullptr);

  const char msg[] = "x";
  ASSERT_TRUE(client.sendAll(msg, sizeof(msg)));

  PhSocketPoller poller;
  poller.add(*server, PhSocketPoller::Read);

  std::vector<PhSocketPoller::Entry> ready;
  const int r = poller.poll(1000, ready);
  ASSERT_GE(r, 1);
  ASSERT_EQ(ready.size(), 1u);
  EXPECT_TRUE(ready[0].events & PhSocketPoller::Read);
}
