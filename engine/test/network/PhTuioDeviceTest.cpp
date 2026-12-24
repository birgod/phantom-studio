// A TUIO Receiver as a device, and TUIO Send to it, over the loopback.

#include "core/PhHostClock.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/network/PhTuioSendNode.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhNetworkServer.hpp"
#include "network/PhTuio.hpp"
#include "network/PhUdpSocket.hpp"
#include "resource/device/PhSensorPlaybackResource.hpp"
#include "resource/device/PhSensorRecorderResource.hpp"
#include "resource/device/PhTuioReceiverResource.hpp"

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

uint16_t freeUdpPort() {
  PhUdpSocket socket;
  socket.bind(PhEndpoint(PhIpAddress::loopback(), 0));
  return socket.localEndpoint().port();
}

bool eventually(const std::function<bool()> &done,
                std::chrono::milliseconds most = 5s) {
  const auto end = std::chrono::steady_clock::now() + most;
  while (!done()) {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(5ms);
  }
  return true;
}

struct PhTuioDeviceTest : testing::Test {
  PhNetworkServer server;
  std::shared_ptr<PhTuioReceiverResource> receiver =
      std::make_shared<PhTuioReceiverResource>();
  PhUdpSocket socket;
  uint16_t port = 0;

  void SetUp() override {
    ASSERT_TRUE(server.initialize());
    port = freeUdpPort();
    receiver->setNetworkServer(&server);
    receiver->setPort(port);
    receiver->enable();
    ASSERT_TRUE(says("nothing heard")) << receiver->status().message;
    socket.open();
  }
  void TearDown() override {
    while (receiver->isEnabled())
      receiver->disable();
    server.finalize();
  }
  bool says(const std::string &text) {
    return eventually([&] {
      return receiver->status().message.find(text) != std::string::npos;
    });
  }
  void send(PhTuioWriter &writer, const std::vector<PhTuioThing> &things) {
    for (const auto &packet : writer.frame(things, PhHostClock::now()))
      socket.sendTo(packet.data(), packet.size(),
                    PhEndpoint(PhIpAddress::loopback(), port));
  }
  std::vector<PhTrackedObject> objects(const std::string &sensor) const {
    const auto frame = receiver->find<PhObjectSensor>(sensor)->latest();
    return frame ? frame->objects : std::vector<PhTrackedObject>{};
  }
  bool has(const std::string &sensor, size_t count) {
    return eventually([&] { return objects(sensor).size() == count; });
  }
};

PhTuioThing thingAt(int session, float x, float y) {
  PhTuioThing thing;
  thing.session = session;
  thing.position = {x, y};
  return thing;
}

} // namespace

TEST_F(PhTuioDeviceTest, FingersAndMarkersAreOnTheSurface) {
  receiver->setAreaMin({-1.0f, 2.0f}); // hung on a wall, y down it
  receiver->setAreaMax({1.0f, 0.0f});
  PhTuioWriter fingers(PhTuioProfile::Cursors, "frame@test");
  PhTuioWriter markers(PhTuioProfile::Objects, "frame@test");
  send(fingers, {thingAt(1, 0.25f, 0.25f), thingAt(2, 1.0f, 1.0f)});
  ASSERT_TRUE(has("Touches", 2));
  const auto touches = objects("Touches");
  EXPECT_FLOAT_EQ(touches[0].position.x(), -0.5f);
  EXPECT_FLOAT_EQ(touches[0].position.z(), 1.5f);
  EXPECT_TRUE(touches[0].label.empty());
  EXPECT_TRUE(objects("Markers").empty());

  PhTuioThing marker = thingAt(3, 0.5f, 0.5f);
  marker.marker = 17;
  send(markers, {marker});
  ASSERT_TRUE(has("Markers", 1));
  EXPECT_EQ(objects("Markers")[0].label, "17");
  EXPECT_NE(objects("Markers")[0].id, touches[0].id);
  EXPECT_TRUE(says("From frame@test: 2 touches, 1 marker."))
      << receiver->status().message;

  send(fingers, {thingAt(2, 1.0f, 1.0f)});
  ASSERT_TRUE(has("Touches", 1));
  EXPECT_EQ(objects("Touches")[0].id, touches[1].id);
}

TEST_F(PhTuioDeviceTest, WhoGoesQuietOrIsNotFollowedHasNothingThere) {
  PhTuioWriter writer(PhTuioProfile::Cursors, "frame@test");
  receiver->setTimeout(0.2);
  send(writer, {thingAt(1, 0.5f, 0.5f)});
  ASSERT_TRUE(has("Touches", 1));
  EXPECT_TRUE(has("Touches", 0)) << "it said nothing more";

  receiver->setTimeout(0.0);
  send(writer, {thingAt(1, 0.5f, 0.5f)});
  ASSERT_TRUE(has("Touches", 1));
  std::this_thread::sleep_for(300ms);
  EXPECT_EQ(objects("Touches").size(), 1u);

  receiver->setSource("another");
  EXPECT_TRUE(has("Touches", 0));
  send(writer, {thingAt(1, 0.5f, 0.5f)});
  EXPECT_TRUE(says("There is frame@test")) << receiver->status().message;
  EXPECT_TRUE(objects("Touches").empty());

  receiver->setSource("frame");
  send(writer, {thingAt(1, 0.5f, 0.5f)});
  ASSERT_TRUE(has("Touches", 1));
  receiver->disable();
  EXPECT_TRUE(objects("Touches").empty()) << "switched off";
}

TEST_F(PhTuioDeviceTest, ASendNodeIsHeard) {
  PhTuioSendNode node;
  node.setPort(port);
  node.setProfile(PhTuioProfile::Objects);
  node.setSource("show");
  node.setAreaMin({0.0f, 0.0f});
  node.setAreaMax({4.0f, 2.0f});
  node.onStart();

  auto frame = std::make_shared<PhObjectFrame>();
  PhTrackedObject object;
  object.id = 5;
  object.label = "8";
  object.position = PhVector3f(1.0f, 0.0f, 1.0f);
  frame->objects = {object};
  object.id = 6;
  object.position = PhVector3f(5.0f, 0.0f, 1.0f); // beside it
  frame->objects.push_back(object);
  node.findInput("frame")->setValue(PhVariant(frame));
  node.process();
  EXPECT_TRUE(node.findOutput("success")->value().toBool());
  const auto sent = node.findOutput("sent")->revision();
  ASSERT_TRUE(has("Markers", 1));
  EXPECT_FLOAT_EQ(objects("Markers")[0].position.x(), 0.25f);
  EXPECT_FLOAT_EQ(objects("Markers")[0].position.z(), 0.5f);
  EXPECT_EQ(objects("Markers")[0].label, "8");
  EXPECT_TRUE(says("From show@127.0.0.1")) << receiver->status().message;

  // Nothing new is not sent, until a second has gone by.
  node.process();
  EXPECT_EQ(node.findOutput("sent")->revision(), sent);
  EXPECT_TRUE(eventually([&] {
    node.process();
    return node.findOutput("sent")->revision() != sent;
  }));

  // As others: the marker is gone, and a finger there.
  node.setProfile(PhTuioProfile::Cursors);
  EXPECT_TRUE(has("Markers", 0));
  node.process();
  EXPECT_TRUE(has("Touches", 1));
  node.onStop();
  EXPECT_TRUE(has("Touches", 0)) << "stopped";
  // Started again at once, it goes on counting: nothing it says is late.
  node.onStart();
  node.process();
  EXPECT_TRUE(has("Touches", 1));
  node.onStop();
}

// Fingers recorded as they came, and heard again with no tracker there.
TEST_F(PhTuioDeviceTest, FingersAreRecordedAndPlayedBack) {
  PhTuioWriter fingers(PhTuioProfile::Cursors, "frame@test");
  send(fingers, {thingAt(1, 0.25f, 0.5f)});
  ASSERT_TRUE(has("Touches", 1)); // down before the take begins
  PhSensorRecorderResource recorder;
  recorder.setDevice(PhRef<PhSensorSourceResource>(receiver));
  recorder.setPath("user://fingers.mcap");
  recorder.startRecording();
  ASSERT_TRUE(recorder.isRecording()) << recorder.status().message;
  std::this_thread::sleep_for(50ms);
  send(fingers, {thingAt(1, 0.25f, 0.5f), thingAt(2, 0.75f, 0.5f)});
  ASSERT_TRUE(has("Touches", 2));
  std::this_thread::sleep_for(50ms);
  send(fingers, {});
  ASSERT_TRUE(has("Touches", 0));
  recorder.stopRecording();
  receiver->disable();

  PhSensorPlaybackResource playback;
  playback.setPath("user://fingers.mcap");
  playback.setRepeat(false);
  const auto touches = playback.find<PhObjectSensor>("Touches");
  ASSERT_TRUE(touches) << playback.status().message;
  EXPECT_TRUE(playback.find<PhObjectSensor>("Markers"));
  playback.enable();
  std::vector<PhObjectSensor::FramePtr> heard;
  uint64_t seen = 0;
  eventually([&] {
    const uint64_t now = touches->frameCount();
    for (const auto &frame : touches->since(seen))
      heard.push_back(frame);
    seen = now;
    return playback.status().message.find("end") != std::string::npos;
  });
  ASSERT_GE(heard.size(), 3u) << playback.status().message;
  ASSERT_EQ(heard.front()->objects.size(), 1u);
  EXPECT_FLOAT_EQ(heard.front()->objects[0].position.x(), 0.25f);
  size_t most = 0;
  for (const auto &frame : heard)
    most = std::max(most, frame->objects.size());
  EXPECT_EQ(most, 2u);
  EXPECT_TRUE(heard.back()->objects.empty());
  playback.disable();
}
