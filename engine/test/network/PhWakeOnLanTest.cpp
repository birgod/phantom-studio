#include "network/PhWakeOnLan.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/nodes/network/PhWakeOnLanNode.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhUdpSocket.hpp"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// All on the loopback: PhWakeOnLan::broadcast() is not called, it would go out
// on the networks of whoever runs this.

namespace {

const PhWakeOnLan::Mac kMac{0x01, 0x23, 0x45, 0x67, 0x89, 0xab};

class Listener {
public:
  Listener() {
    EXPECT_TRUE(_socket.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
  }
  uint16_t port() const { return _socket.localEndpoint().port(); }
  // The next datagram; empty when none comes.
  std::vector<uint8_t> next(std::chrono::milliseconds most) {
    if (!_socket.waitReadable(most))
      return {};
    std::vector<uint8_t> bytes(1024);
    PhEndpoint from;
    const long size = _socket.receiveFrom(bytes.data(), bytes.size(), from);
    bytes.resize(size > 0 ? static_cast<size_t>(size) : 0);
    return bytes;
  }

private:
  PhUdpSocket _socket;
};

struct WakeOnLanNodeTest : ::testing::Test {
  void SetUp() override {
    node.setAddress("127.0.0.1");
    node.setPort(listener.port());
    node.startNode();
  }
  void TearDown() override { node.stopNode(); }

  std::string error() const {
    return node.findOutput("error")->value().toString();
  }
  bool fired(const char *output) const {
    return node.findOutput(output)->value().isValid();
  }

  Listener listener;
  PhWakeOnLanNode node;
};

} // namespace

TEST(PhWakeOnLan, ReadsTheWaysAMacAddressIsWritten) {
  for (const char *text :
       {"01:23:45:67:89:ab", "01-23-45-67-89-AB", "0123.4567.89ab",
        "0123456789aB", "  01:23:45:67:89:ab "})
    EXPECT_EQ(PhWakeOnLan::parseMac(text), kMac) << text;
  for (const char *text :
       {"", "01:23:45:67:89", "01:23:45:67:89:ag", "01:23-45:67:89:ab",
        "01 23 45 67 89 ab", "0123:4567:89ab", "0123456789abc",
        "01:23:45:67:89:ab:cd", "0:123:45:67:89:ab"})
    EXPECT_EQ(PhWakeOnLan::parseMac(text), std::nullopt) << text;
}

TEST(PhWakeOnLan, APacketIsSixOnesAndTheAddressSixteenTimes) {
  const std::vector<uint8_t> packet = PhWakeOnLan::packet(kMac);
  ASSERT_EQ(packet.size(), 102u);
  for (size_t i = 0; i < 6; ++i)
    EXPECT_EQ(packet[i], 0xff) << i;
  for (size_t i = 6; i < packet.size(); ++i)
    EXPECT_EQ(packet[i], kMac[(i - 6) % 6]) << i;
}

TEST_F(WakeOnLanNodeTest, WakesEveryComputerInTheList) {
  node.setMacAddresses({"01:23:45:67:89:ab", "02-00-00-00-00-01"});
  node.process();
  EXPECT_EQ(error(), "");
  EXPECT_TRUE(fired("done"));
  EXPECT_FALSE(fired("failed"));

  int first = 0;
  int second = 0;
  for (int i = 0; i < 6; ++i) {
    const auto got = listener.next(std::chrono::seconds(5));
    if (got == PhWakeOnLan::packet(kMac))
      ++first;
    if (got == PhWakeOnLan::packet({0x02, 0, 0, 0, 0, 0x01}))
      ++second;
  }
  EXPECT_EQ(first, 3) << "each more than once: UDP may lose one";
  EXPECT_EQ(second, 3);
}

TEST_F(WakeOnLanNodeTest, AWrongAddressDoesNotKeepTheOthersAsleep) {
  node.setMacAddresses({"the door", "01:23:45:67:89:ab"});
  node.process();
  EXPECT_NE(error().find("'the door'"), std::string::npos) << error();
  EXPECT_EQ(node.failureMessage(), error());
  EXPECT_TRUE(fired("failed"));
  EXPECT_FALSE(fired("done"));
  EXPECT_EQ(listener.next(std::chrono::seconds(5)), PhWakeOnLan::packet(kMac));
}

TEST_F(WakeOnLanNodeTest, SaysWhatIsMissing) {
  node.process();
  EXPECT_NE(error().find("MAC address"), std::string::npos) << error();

  node.setMacAddresses({"01:23:45:67:89:ab"});
  node.setAddress("lobby");
  node.process();
  EXPECT_NE(error().find("'lobby'"), std::string::npos) << error();
  EXPECT_FALSE(fired("done"));
  EXPECT_TRUE(listener.next(std::chrono::milliseconds(50)).empty());
}
