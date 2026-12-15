#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhNetworkServer.hpp"
#include "network/PhSocketPoller.hpp"
#include "network/PhUdpSocket.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/network/PhUdpReceiveNode.hpp"
#include "scene/graph/nodes/network/PhUdpSendNode.hpp"

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

uint16_t freeUdpPort() {
  PhUdpSocket socket;
  socket.bind(PhEndpoint(PhIpAddress::loopback(), 0));
  return socket.localEndpoint().port();
}

void sendDatagram(uint16_t port, const std::string &message) {
  PhUdpSocket socket;
  socket.sendTo(message.data(), message.size(),
                PhEndpoint(PhIpAddress::loopback(), port));
}

} // namespace

// Isolation: does the poller wake on a datagram arriving DURING a blocking
// poll (not merely report already-pending data)?
TEST(PhSocketPollerUdp, WakesOnArrivalDuringBlock) {
  PhUdpSocket receiver;
  ASSERT_TRUE(receiver.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
  receiver.setBlocking(false);
  const uint16_t port = receiver.localEndpoint().port();

  PhSocketPoller poller;
  poller.add(receiver, PhSocketPoller::Read);

  std::thread sender([port] {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    sendDatagram(port, "x");
  });

  const auto t0 = std::chrono::steady_clock::now();
  std::vector<PhSocketPoller::Entry> ready;
  const int r = poller.poll(3000, ready);
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - t0)
                           .count();
  sender.join();

  EXPECT_GE(r, 1);
  EXPECT_LT(elapsed, 1500); // should wake ~100ms, not at the 3000ms timeout
}

// Two subscribers on the same port (i.e. two scenes) both receive the datagram
// from a single shared socket.
TEST(PhNetworkServerUdp, MultiSubscriberSamePort) {
  PhNetworkServer server;
  ASSERT_TRUE(server.initialize());
  const uint16_t port = freeUdpPort();

  std::atomic<int> countA{0};
  std::atomic<int> countB{0};
  std::mutex mutex;
  std::string dataA, dataB;

  const auto subA =
      server.subscribeUdp(port, [&](const std::string &d, const PhEndpoint &) {
        {
          std::lock_guard<std::mutex> lock(mutex);
          dataA = d;
        }
        ++countA;
      });
  const auto subB =
      server.subscribeUdp(port, [&](const std::string &d, const PhEndpoint &) {
        {
          std::lock_guard<std::mutex> lock(mutex);
          dataB = d;
        }
        ++countB;
      });
  ASSERT_NE(subA, 0u);
  ASSERT_NE(subB, 0u);

  sendDatagram(port, "hello");

  for (int i = 0; i < 200 && (countA.load() == 0 || countB.load() == 0); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_GE(countA.load(), 1);
  EXPECT_GE(countB.load(), 1);
  {
    std::lock_guard<std::mutex> lock(mutex);
    EXPECT_EQ(dataA, "hello");
    EXPECT_EQ(dataB, "hello");
  }

  server.unsubscribeUdp(subA);
  server.unsubscribeUdp(subB);
  server.finalize();
}

TEST(PhUdpReceiveNode, PortPropertyIsInteger) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("UdpReceiveNode");
  ASSERT_NE(type, nullptr);
  PhPropertyInfo *prop = type->getProperty("port");
  ASSERT_NE(prop, nullptr);

  PhUdpReceiveNode node;
  node.setPort(5000);
  const PhVariant value = prop->getValue(&node);
  EXPECT_TRUE(value.isInteger())
      << "valueType=" << static_cast<int>(value.getValueType());
}

TEST(PhUdpReceiveNode, OutputsReceivedPacket) {
  PhNetworkServer server;
  ASSERT_TRUE(server.initialize());
  const uint16_t port = freeUdpPort();

  PhUdpReceiveNode node;
  node.setNetworkServer(&server);
  node.setPort(port);
  node.sceneStart();

  sendDatagram(port, "packet42");

  std::string out;
  for (int i = 0; i < 200; ++i) {
    node.process();
    auto outputs = node.getOutputs();
    if (!outputs.empty() && outputs[0]->value().isString()) {
      out = outputs[0]->value().toString();
    }
    if (out == "packet42") {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_EQ(out, "packet42");

  node.sceneStop();
  server.finalize();
}

TEST(PhUdpSendNode, SendsWhenExecuted) {
  PhUdpSocket receiver;
  ASSERT_TRUE(receiver.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
  receiver.setBlocking(false);
  const uint16_t port = receiver.localEndpoint().port();

  PhUdpSendNode node;
  EXPECT_EQ(node.executionPolicy(), PhGraphExecutionPolicy::OnExecute);
  ASSERT_GT(node.getInputs().size(), 1u);
  EXPECT_TRUE(node.getInputs()[0]->isExec());
  EXPECT_TRUE(node.getInputs()[1]->isData());
  node.setAddress("127.0.0.1");
  node.setPort(port);
  node.sceneStart();

  int triggerPulse = 0;
  auto feed = [&](const std::string &s) {
    node.getInputs()[1]->setValue(PhVariant(s));
    node.getInputs()[0]->setValue(PhVariant(std::to_string(++triggerPulse)));
    node.process();
  };
  auto waitRecv = [&](std::string &out) -> bool {
    for (int i = 0; i < 100; ++i) {
      char buf[64];
      PhEndpoint from;
      const long n = receiver.receiveFrom(buf, sizeof(buf), from);
      if (n > 0) {
        out.assign(buf, static_cast<size_t>(n));
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
  };
  std::string got;
  feed("hello");
  ASSERT_TRUE(waitRecv(got));
  EXPECT_EQ(got, "hello");
  ASSERT_GT(node.getOutputs().size(), 2u);
  EXPECT_TRUE(node.getOutputs()[0]->value().toBool());
  EXPECT_EQ(node.getOutputs()[1]->value().toInteger(), 1);
  EXPECT_FALSE(node.getOutputs()[2]->value().isValid());

  // An explicit exec trigger sends again even when the payload is unchanged.
  feed("hello");
  ASSERT_TRUE(waitRecv(got));
  EXPECT_EQ(got, "hello");
  EXPECT_EQ(node.getOutputs()[1]->value().toInteger(), 2);

  feed("world");
  ASSERT_TRUE(waitRecv(got));
  EXPECT_EQ(got, "world");
  EXPECT_EQ(node.getOutputs()[1]->value().toInteger(), 3);

  node.sceneStop();
}

TEST(PhUdpSendNode, FailedExecPulsesOnEmptyPayload) {
  PhUdpSocket receiver;
  ASSERT_TRUE(receiver.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
  receiver.setBlocking(false);
  const uint16_t port = receiver.localEndpoint().port();

  PhUdpSendNode node;
  node.setAddress("127.0.0.1");
  node.setPort(port);
  node.sceneStart();

  node.getInputs()[1]->setValue(PhVariant(std::string()));
  node.getInputs()[0]->setValue(PhVariant(std::string("go")));
  node.process();

  ASSERT_GT(node.getOutputs().size(), 2u);
  EXPECT_FALSE(node.getOutputs()[0]->value().toBool());
  EXPECT_EQ(node.getOutputs()[1]->value().toInteger(), 0);
  EXPECT_EQ(node.getOutputs()[2]->value().toInteger(), 1);

  node.sceneStop();
}
