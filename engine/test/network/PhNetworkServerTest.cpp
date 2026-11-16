#include "network/PhNetworkServer.hpp"

#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhSocketPoller.hpp"
#include "network/PhUdpSocket.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <string>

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

TEST(PhNetworkServer, InitializeFinalizeIdempotent) {
  PhNetworkServer server;
  ASSERT_TRUE(server.initialize());
  server.finalize();
  server.finalize(); // second call is a no-op
}
