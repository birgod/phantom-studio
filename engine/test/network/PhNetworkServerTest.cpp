#include "network/PhNetworkServer.hpp"

#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhSocketPoller.hpp"
#include "network/PhUdpSocket.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

TEST(PhNetworkServer, UdpReadinessCallback) {
  PhNetworkServer server;
  ASSERT_TRUE(server.initialize());

  PhUdpSocket receiver;
  ASSERT_TRUE(receiver.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
  const uint16_t port = receiver.localEndpoint().port();
  ASSERT_NE(port, 0);

  std::promise<std::string> got;
  auto future = got.get_future();
  std::atomic<bool> delivered{false};

  server.watch(receiver.handle(), PhSocketPoller::Read, [&](uint32_t) {
    char buf[64] = {};
    PhEndpoint from;
    const long n = receiver.receiveFrom(buf, sizeof(buf), from);
    if (n > 0 && !delivered.exchange(true)) {
      server.unwatch(receiver.handle());
      got.set_value(std::string(buf, static_cast<size_t>(n)));
    }
  });

  PhUdpSocket sender;
  const std::string payload = "ping";
  ASSERT_EQ(sender.sendTo(payload.data(), payload.size(),
                          PhEndpoint(PhIpAddress::loopback(), port)),
            static_cast<long>(payload.size()));

  ASSERT_EQ(future.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  EXPECT_EQ(future.get(), "ping");

  server.finalize();
}

// More groups than a socket may have on Linux; each is heard once however many
// want it, and no longer once nobody does.
TEST(PhNetworkServer, MulticastGroupsAreJoinedForTheirSubscribers) {
  PhNetworkServer server;
  ASSERT_TRUE(server.initialize());
  const PhIpAddress here = PhIpAddress::loopback();
  const auto group = [](int i) {
    const uint8_t bytes[4] = {239, 255, 77, static_cast<uint8_t>(i)};
    return PhIpAddress::fromBytes(PhIpAddress::Family::IPv4, bytes);
  };
  uint16_t port = 0;
  {
    PhUdpSocket free;
    ASSERT_TRUE(free.bind(PhEndpoint(PhIpAddress::any(), 0)));
    port = free.localEndpoint().port();
  }
  std::mutex mutex;
  std::vector<std::string> heard;
  const auto keep = [&](const std::string &data, const PhEndpoint &) {
    std::lock_guard lock(mutex);
    heard.push_back(data);
  };
  const auto count = [&] {
    std::lock_guard lock(mutex);
    return heard.size();
  };
  const auto hasCount = [&](size_t wanted) {
    for (int i = 0; i < 400 && count() < wanted; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    return count() == wanted;
  };
  const auto first = server.subscribeUdp(port, keep);
  const auto second =
      server.subscribeUdp(port, [](const std::string &, const PhEndpoint &) {});
  ASSERT_TRUE(first && second);
  for (int i = 0; i < 50; ++i)
    ASSERT_TRUE(server.joinUdpMulticast(first, group(i), here)) << i;
  EXPECT_TRUE(server.joinUdpMulticast(first, group(0), here));
  EXPECT_TRUE(server.joinUdpMulticast(second, group(0), here));
  EXPECT_FALSE(server.joinUdpMulticast(first, here, here)) << "no group";
  EXPECT_FALSE(server.joinUdpMulticast(999, group(0), here));

  PhUdpSocket sender;
  ASSERT_TRUE(sender.open());
  ASSERT_TRUE(sender.setMulticastInterface(here));
  const auto send = [&](int i) {
    const std::string text = std::to_string(i);
    return sender.sendTo(text.data(), text.size(), PhEndpoint(group(i), port));
  };
  for (int i = 0; i < 50; ++i)
    ASSERT_GT(send(i), 0);
  EXPECT_TRUE(hasCount(50)) << count();

  // The other leaves; then this one, and what comes back joins again.
  server.unsubscribeUdp(second);
  ASSERT_GT(send(0), 0);
  EXPECT_TRUE(hasCount(51)) << count();
  server.unsubscribeUdp(first);
  const auto again = server.subscribeUdp(port, keep);
  ASSERT_TRUE(server.joinUdpMulticast(again, group(49), here));
  ASSERT_GT(send(3), 0);
  ASSERT_GT(send(49), 0);
  EXPECT_TRUE(hasCount(52)) << count();
  server.finalize();
}

TEST(PhNetworkServer, InitializeFinalizeIdempotent) {
  PhNetworkServer server;
  ASSERT_TRUE(server.initialize());
  server.finalize();
  server.finalize(); // second call is a no-op
}
