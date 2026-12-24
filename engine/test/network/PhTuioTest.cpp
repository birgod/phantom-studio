// TUIO: what a tracker sends read, late, twice or cut off; made and read back;
// and laid on a plane.

#include "network/PhTuio.hpp"

#include "network/PhOsc.hpp"

#include <cmath>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int64_t kMs = 1'000'000;
constexpr float kPi = std::numbers::pi_v<float>;
const std::string kHere = "10.0.0.5";

PhOscMessage say(const std::string &profile, const std::string &command,
                 std::initializer_list<PhVariant> arguments = {}) {
  PhOscMessage message;
  message.address = "/tuio/" + profile;
  message.arguments.emplace_back(command);
  for (const PhVariant &argument : arguments)
    message.arguments.push_back(argument);
  return message;
}

std::string bundle(std::initializer_list<PhOscMessage> messages) {
  return phOscEncodeBundle(std::vector<PhOscMessage>(messages));
}

// A frame of one finger, as reacTIVision and the like send it.
std::string finger(int sequence, int session, float x, float y, float vx = 0.0f,
                   float vy = 0.0f) {
  return bundle({say("2Dcur", "source", {"table@10.0.0.5"}),
                 say("2Dcur", "alive", {session}),
                 say("2Dcur", "set", {session, x, y, vx, vy, 0.0f}),
                 say("2Dcur", "fseq", {sequence})});
}

std::string nobody(int sequence) {
  return bundle({say("2Dcur", "source", {"table@10.0.0.5"}),
                 say("2Dcur", "alive"), say("2Dcur", "fseq", {sequence})});
}

PhTuioThing thingAt(int session, float x, float y) {
  PhTuioThing thing;
  thing.session = session;
  thing.position = {x, y};
  return thing;
}

} // namespace

TEST(PhTuioReader, AFingerComesMovesAndGoes) {
  PhTuioReader reader;
  const auto news = reader.take(finger(1, 7, 0.25f, 0.5f), kHere, 0);
  EXPECT_TRUE(news.touches);
  EXPECT_FALSE(news.markers);
  auto touches = reader.touches(0);
  ASSERT_EQ(touches.size(), 1u);
  EXPECT_EQ(touches[0].session, 7);
  EXPECT_FLOAT_EQ(touches[0].position.x(), 0.25f);
  EXPECT_FLOAT_EQ(touches[0].position.y(), 0.5f);
  EXPECT_EQ(reader.sources(), std::vector<std::string>{"table@10.0.0.5"});
  const int id = touches[0].id;

  reader.take(finger(2, 7, 0.5f, 0.5f, 2.0f, 0.0f), kHere, 100 * kMs);
  touches = reader.touches(100 * kMs);
  ASSERT_EQ(touches.size(), 1u);
  EXPECT_EQ(touches[0].id, id);
  EXPECT_FLOAT_EQ(touches[0].velocity.x(), 2.0f);
  EXPECT_EQ(touches[0].firstNs, 0);

  // Alive and not told of: where it was, and not at the speed it had.
  reader.take(bundle({say("2Dcur", "source", {"table@10.0.0.5"}),
                      say("2Dcur", "alive", {7}), say("2Dcur", "fseq", {3})}),
              kHere, 1100 * kMs);
  touches = reader.touches(1100 * kMs);
  ASSERT_EQ(touches.size(), 1u);
  EXPECT_FLOAT_EQ(touches[0].position.x(), 0.5f);
  EXPECT_FLOAT_EQ(touches[0].velocity.x(), 0.0f);

  EXPECT_TRUE(reader.take(nobody(4), kHere, 1200 * kMs).touches);
  EXPECT_TRUE(reader.touches(1200 * kMs).empty());
  // The same session again is another finger.
  reader.take(finger(5, 7, 0.1f, 0.1f), kHere, 1300 * kMs);
  ASSERT_EQ(reader.touches(1300 * kMs).size(), 1u);
  EXPECT_NE(reader.touches(1300 * kMs)[0].id, id);
}

TEST(PhTuioReader, WorksOutASpeedNobodySent) {
  PhTuioReader reader;
  reader.take(finger(1, 1, 0.2f, 0.5f), kHere, 0);
  reader.take(finger(2, 1, 0.3f, 0.45f), kHere, 100 * kMs);
  auto touches = reader.touches(100 * kMs);
  ASSERT_EQ(touches.size(), 1u);
  EXPECT_NEAR(touches[0].velocity.x(), 1.0f, 1e-4f);
  EXPECT_NEAR(touches[0].velocity.y(), -0.5f, 1e-4f);
  reader.take(finger(3, 1, 0.3f, 0.45f), kHere, 200 * kMs);
  EXPECT_FLOAT_EQ(reader.touches(200 * kMs)[0].velocity.x(), 0.0f);
}

// A packet overtaken by another is dropped; one said again is not, and neither
// is a tracker that was started again and counts from the start.
TEST(PhTuioReader, LatePacketsRepeatsAndRestarts) {
  PhTuioReader reader;
  reader.take(finger(50, 1, 0.5f, 0.5f), kHere, 0);
  EXPECT_FALSE(reader.take(nobody(49), kHere, 5 * kMs).touches);
  EXPECT_EQ(reader.touches(5 * kMs).size(), 1u);

  EXPECT_TRUE(reader.take(finger(-1, 1, 0.6f, 0.5f), kHere, 10 * kMs).touches);
  EXPECT_FLOAT_EQ(reader.touches(10 * kMs)[0].position.x(), 0.6f);
  EXPECT_FALSE(reader.take(nobody(48), kHere, 15 * kMs).touches)
      << "a repeat does not start the count again";

  // Soon after, but far behind.
  reader.take(finger(5000, 1, 0.5f, 0.5f), kHere, 20 * kMs);
  EXPECT_TRUE(reader.take(nobody(1), kHere, 30 * kMs).touches);
  // Not far behind, but long after.
  reader.take(finger(20, 2, 0.5f, 0.5f), kHere, 40 * kMs);
  EXPECT_TRUE(reader.take(nobody(2), kHere, 3000 * kMs).touches);
  EXPECT_TRUE(reader.touches(3000 * kMs).empty());
}

// A frame may come in more bundles than one, each with all that are alive.
TEST(PhTuioReader, AFrameInParts) {
  PhTuioReader reader;
  reader.take(bundle({say("2Dcur", "alive", {1, 2}),
                      say("2Dcur", "set", {1, 0.1f, 0.1f, 0.0f, 0.0f, 0.0f}),
                      say("2Dcur", "fseq", {9})}),
              kHere, 0);
  EXPECT_EQ(reader.touches(0).size(), 1u) << "2 is nowhere yet";
  reader.take(bundle({say("2Dcur", "alive", {1, 2}),
                      say("2Dcur", "set", {2, 0.2f, 0.2f, 0.0f, 0.0f, 0.0f}),
                      say("2Dcur", "fseq", {9})}),
              kHere, 0);
  EXPECT_EQ(reader.touches(0).size(), 2u);
  // Or as messages on their own.
  EXPECT_FALSE(
      reader.take(phOscEncode(say("2Dcur", "alive", {2})), kHere, 0).touches);
  EXPECT_EQ(reader.touches(0).size(), 2u) << "not before the frame is complete";
  EXPECT_TRUE(
      reader.take(phOscEncode(say("2Dcur", "fseq", {10})), kHere, 0).touches);
  EXPECT_EQ(reader.touches(0).size(), 1u);
}

TEST(PhTuioReader, MarkersAndBlobs) {
  PhTuioReader reader;
  auto news = reader.take(
      bundle({say("2Dobj", "alive", {3}),
              say("2Dobj", "set",
                  {3, 42, 0.5f, 0.25f, kPi / 2, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f}),
              say("2Dobj", "fseq", {1})}),
      kHere, 0);
  EXPECT_TRUE(news.markers);
  EXPECT_FALSE(news.touches);
  const auto markers = reader.markers(0);
  ASSERT_EQ(markers.size(), 1u);
  EXPECT_EQ(markers[0].marker, 42);
  EXPECT_FLOAT_EQ(markers[0].angle, kPi / 2);
  EXPECT_FLOAT_EQ(markers[0].velocity.y(), 0.2f);
  EXPECT_FLOAT_EQ(markers[0].turning, 0.3f);
  EXPECT_FLOAT_EQ(markers[0].acceleration, 0.4f);
  EXPECT_FLOAT_EQ(markers[0].turningAcceleration, 0.5f);
  EXPECT_TRUE(reader.touches(0).empty());

  // One finger told of twice, as a finger and as a blob, is one.
  reader.take(bundle({say("2Dcur", "alive", {8}),
                      say("2Dcur", "set", {8, 0.5f, 0.5f, 0.0f, 0.0f, 0.0f}),
                      say("2Dcur", "fseq", {1}), say("2Dblb", "alive", {8}),
                      say("2Dblb", "set",
                          {8, 0.51f, 0.5f, 1.0f, 0.1f, 0.2f, 0.02f, 0.0f, 0.0f,
                           0.0f, 0.0f, 0.0f}),
                      say("2Dblb", "fseq", {1})}),
              kHere, 0);
  auto touches = reader.touches(0);
  ASSERT_EQ(touches.size(), 1u);
  EXPECT_FLOAT_EQ(touches[0].position.x(), 0.5f);
  EXPECT_FLOAT_EQ(touches[0].size.y(), 0.2f);
  EXPECT_FLOAT_EQ(touches[0].angle, 1.0f);
  const int id = touches[0].id;
  // Not a finger any more, but still there.
  reader.take(bundle({say("2Dcur", "alive"), say("2Dcur", "fseq", {2})}), kHere,
              0);
  touches = reader.touches(0);
  ASSERT_EQ(touches.size(), 1u);
  EXPECT_EQ(touches[0].id, id);
  EXPECT_FLOAT_EQ(touches[0].position.x(), 0.51f);
}

TEST(PhTuioReader, TrackersAreToldApartAndChosen) {
  const auto from = [](const std::string &source, float x) {
    return bundle({say("2Dcur", "source", {source}), say("2Dcur", "alive", {1}),
                   say("2Dcur", "set", {1, x, 0.5f, 0.0f, 0.0f, 0.0f}),
                   say("2Dcur", "fseq", {1})});
  };
  PhTuioReader reader;
  reader.take(from("left@10.0.0.1", 0.1f), "10.0.0.1", 0);
  reader.take(from("right", 0.9f), "10.0.0.2", 0); // it says no address
  auto touches = reader.touches(0);
  ASSERT_EQ(touches.size(), 2u);
  EXPECT_NE(touches[0].id, touches[1].id);
  EXPECT_EQ(reader.sources(),
            (std::vector<std::string>{"left@10.0.0.1", "right@10.0.0.2"}));

  reader.setSource("right");
  touches = reader.touches(0);
  ASSERT_EQ(touches.size(), 1u);
  EXPECT_FLOAT_EQ(touches[0].position.x(), 0.9f);
  EXPECT_FALSE(reader.take(from("left@10.0.0.1", 0.1f), "10.0.0.1", 0).touches);
  EXPECT_EQ(reader.others(), std::vector<std::string>{"left@10.0.0.1"});
  reader.setSource("10.0.0.1");
  EXPECT_TRUE(reader.touches(0).empty());
  EXPECT_TRUE(reader.take(from("left@10.0.0.1", 0.1f), "10.0.0.1", 0).touches);

  // Gone quiet, it has let go of everything.
  EXPECT_FALSE(reader.expire(900 * kMs, 1000 * kMs).touches);
  EXPECT_TRUE(reader.expire(1100 * kMs, 1000 * kMs).touches);
  EXPECT_TRUE(reader.touches(1100 * kMs).empty());
  EXPECT_TRUE(reader.sources().empty());
}

TEST(PhTuioReader, NonsenseIsPassedOver) {
  PhTuioReader reader;
  EXPECT_FALSE(reader.take("", kHere, 0).touches);
  EXPECT_FALSE(reader.take("not OSC at all", kHere, 0).touches);
  const std::string whole = finger(1, 1, 0.5f, 0.5f);
  for (size_t length = 0; length < whole.size(); ++length)
    reader.take(whole.substr(0, length), kHere, 0);
  reader.reset();
  const float nan = std::numeric_limits<float>::quiet_NaN();
  reader.take(bundle({say("2Dcur", "alive", {1, 2, 3, 4, 5, "six"}),
                      say("2Dcur", "set", {1, nan, 0.5f, 0.0f, 0.0f, 0.0f}),
                      say("2Dcur", "set", {2, 1e30f, 0.5f, 0.0f, 0.0f, 0.0f}),
                      say("2Dcur", "set", {3, 0.5f}), say("2Dcur", "set"),
                      say("2Dcur", "set", {"4", "0.5", "0.5"}),
                      say("2Dcur", "set", {5, 0.5f, 0.5f}),
                      say("2Dcur", "set", {9, 0.5f, 0.5f, 0.0f, 0.0f, 0.0f}),
                      say("3Dcur", "alive", {1}), say("2Dcur", "fseq", {1})}),
              kHere, 0);
  const auto touches = reader.touches(0);
  ASSERT_EQ(touches.size(), 1u) << "one with a place, and no speed";
  EXPECT_EQ(touches[0].session, 5);
}

TEST(PhTuioWriter, SaysAllThatIsThere) {
  PhTuioWriter writer(PhTuioProfile::Cursors, "stage@10.0.0.9");
  const std::vector<PhTuioThing> things = {thingAt(4, 0.25f, 0.75f)};
  const auto packets = writer.frame(things, 0);
  ASSERT_EQ(packets.size(), 1u);
  std::vector<PhOscMessage> messages;
  ASSERT_TRUE(phOscDecode(packets[0], messages));
  ASSERT_EQ(messages.size(), 4u);
  for (const PhOscMessage &message : messages)
    EXPECT_EQ(message.address, "/tuio/2Dcur");
  EXPECT_EQ(phOscFormatArguments(messages[0].arguments),
            "source stage@10.0.0.9");
  EXPECT_EQ(phOscFormatArguments(messages[1].arguments), "alive 4");
  ASSERT_EQ(messages[2].arguments.size(), 7u) << "set s x y X Y m";
  EXPECT_TRUE(messages[2].arguments[1].isInt32());
  EXPECT_TRUE(messages[2].arguments[2].isFloat());
  EXPECT_FLOAT_EQ(messages[2].arguments[3].toFloat(), 0.75f);
  EXPECT_EQ(phOscFormatArguments(messages[3].arguments), "fseq 1");

  // Nothing there is said as well.
  const auto none = writer.frame({}, 10 * kMs);
  ASSERT_EQ(none.size(), 1u);
  messages.clear();
  ASSERT_TRUE(phOscDecode(none[0], messages));
  ASSERT_EQ(messages.size(), 3u);
  EXPECT_EQ(phOscFormatArguments(messages[1].arguments), "alive");
  EXPECT_EQ(phOscFormatArguments(messages[2].arguments), "fseq 2");
}

TEST(PhTuioWriter, EachProfileHasItsValues) {
  const auto count = [](PhTuioProfile profile) {
    PhTuioWriter writer(profile);
    const std::vector<PhTuioThing> things = {thingAt(1, 0.5f, 0.5f)};
    std::vector<PhOscMessage> messages;
    phOscDecode(writer.frame(things, 0).at(0), messages);
    return messages.at(1).arguments.size() - 1; // but for "set"
  };
  EXPECT_EQ(count(PhTuioProfile::Cursors), 6u);  // s x y X Y m
  EXPECT_EQ(count(PhTuioProfile::Objects), 10u); // s i x y a X Y A m r
  EXPECT_EQ(count(PhTuioProfile::Blobs), 12u);   // s x y a w h f X Y A m r
}

TEST(PhTuioWriter, IsReadBack) {
  PhTuioWriter writer(PhTuioProfile::Objects, "stage");
  PhTuioReader reader;
  PhTuioThing thing = thingAt(3, 0.5f, 0.5f);
  thing.marker = 12;
  thing.angle = 2.0f * kPi - 0.1f;
  thing.velocity = {0.3f, 0.4f};
  for (const auto &packet : writer.frame(std::vector{thing}, 1000 * kMs))
    reader.take(packet, kHere, 1000 * kMs);
  thing.angle = 0.1f; // on past 0
  thing.velocity = {0.6f, 0.8f};
  for (const auto &packet : writer.frame(std::vector{thing}, 1500 * kMs))
    EXPECT_TRUE(reader.take(packet, kHere, 1500 * kMs).markers);
  const auto markers = reader.markers(1500 * kMs);
  ASSERT_EQ(markers.size(), 1u);
  EXPECT_EQ(markers[0].marker, 12);
  EXPECT_NEAR(markers[0].angle, 0.1f, 1e-5f);
  EXPECT_NEAR(markers[0].acceleration, 1.0f, 1e-4f); // 0.5 to 1 in 0.5 s
  EXPECT_NEAR(markers[0].turning, 0.2f / (2.0f * kPi) / 0.5f, 1e-4f);
  EXPECT_NEAR(markers[0].turningAcceleration, 0.2f / (2.0f * kPi) / 0.25f,
              1e-3f);
}

TEST(PhTuioWriter, ManyGoInPacketsThatFit) {
  PhTuioWriter writer(PhTuioProfile::Blobs, "stage");
  std::vector<PhTuioThing> things;
  for (int i = 0; i < 100; ++i)
    things.push_back(thingAt(i, 0.01f * static_cast<float>(i), 0.5f));
  const auto packets = writer.frame(things, 0);
  EXPECT_GT(packets.size(), 1u);
  PhTuioReader reader;
  for (const std::string &packet : packets) {
    EXPECT_LE(packet.size(), 1400u);
    reader.take(packet, kHere, 0);
  }
  EXPECT_EQ(reader.touches(0).size(), 100u);
  // So many that their numbers alone are more than that.
  things.clear();
  for (int i = 0; i < 400; ++i)
    things.push_back(thingAt(i, 0.5f, 0.5f));
  const auto large = writer.frame(things, 0);
  EXPECT_LT(large.size(), 60u) << "not one for each";
  for (const std::string &packet : large)
    reader.take(packet, kHere, 0);
  EXPECT_EQ(reader.touches(0).size(), 400u);
}

TEST(PhTuioArea, LaysASurfaceOnAPlaneAndBack) {
  PhTuioThing thing = thingAt(5, 0.25f, 0.5f);
  thing.marker = 9;
  thing.velocity = {0.5f, -0.25f};
  thing.size = {0.1f, 0.2f};
  thing.angle = 0.5f;
  // A floor 4 by 2 metres, as it is, mirrored, upside down and both.
  for (const float x : {1.0f, -1.0f})
    for (const float z : {1.0f, -1.0f}) {
      SCOPED_TRACE(testing::Message() << x << " " << z);
      PhTuioArea area;
      area.min = {-2.0f * x, -1.0f * z};
      area.max = {2.0f * x, 1.0f * z};
      PhTrackedObject object = area.object(thing);
      EXPECT_NEAR(object.position.x(), -1.0f * x, 1e-5f);
      EXPECT_NEAR(object.position.z(), 0.0f, 1e-5f);
      EXPECT_NEAR(object.velocity.x(), 2.0f * x, 1e-5f);
      EXPECT_NEAR(object.velocity.z(), -0.5f * z, 1e-5f);
      EXPECT_NEAR(object.width, 0.4f, 1e-5f);
      EXPECT_NEAR(object.depth, 0.4f, 1e-5f);
      EXPECT_EQ(object.motion, PhObjectMotion::Moving);
      // A node so turned has its x this way.
      EXPECT_NEAR(std::cos(object.yaw), x * std::cos(0.5f), 1e-5f);
      EXPECT_NEAR(-std::sin(object.yaw), z * std::sin(0.5f), 1e-5f);

      object.id = 5;
      object.label = "9";
      const auto back = area.thing(object);
      ASSERT_TRUE(back);
      EXPECT_EQ(back->session, 5);
      EXPECT_EQ(back->marker, 9);
      EXPECT_NEAR(back->position.x(), 0.25f, 1e-5f);
      EXPECT_NEAR(back->angle, 0.5f, 1e-5f);
      EXPECT_NEAR(back->velocity.y(), -0.25f, 1e-5f);
      EXPECT_NEAR(back->size.y(), 0.2f, 1e-5f);
      EXPECT_NEAR(back->area, 0.02f, 1e-5f);
    }
}

TEST(PhTuioArea, WhatIsBesideTheSurfaceIsNotOnIt) {
  PhTuioArea area;
  PhTrackedObject object;
  object.position = PhVector3f(1.2f, 0.0f, 0.5f);
  EXPECT_FALSE(area.thing(object));
  object.position = PhVector3f(0.5f, 3.0f, 0.5f);
  object.label = "person 2";
  const auto thing = area.thing(object);
  ASSERT_TRUE(thing) << "its height is no matter";
  EXPECT_EQ(thing->marker, 0);
  area.max = area.min;
  EXPECT_FALSE(area.thing(object));
}
