#include <os/PhFilePath.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <serialization/PhArchive.hpp>
#include "PhDdsDomain.hpp"
#include "PhDdsIdl.hpp"
#include "PhDdsJson.hpp"
#include "PhDdsNodes.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <random>
#include <string>
#include <thread>

#include <fastdds/dds/domain/DomainParticipant.hpp>
#include <fastdds/dds/domain/DomainParticipantFactory.hpp>
#include <fastdds/dds/publisher/DataWriter.hpp>
#include <fastdds/dds/publisher/Publisher.hpp>
#include <fastdds/dds/topic/Topic.hpp>
#include <fastdds/dds/topic/TypeSupport.hpp>
#include <fastdds/dds/xtypes/dynamic_types/DynamicDataFactory.hpp>
#include <fastdds/dds/xtypes/dynamic_types/DynamicPubSubType.hpp>
#include <gtest/gtest.h>

using namespace eprosima::fastdds::dds;
namespace fs = std::filesystem;

namespace {

// Steps `step` until `done`, a few milliseconds apart, for at most `seconds`
// (discovery between two participants takes a moment).
bool stepUntil(const std::function<void()> &step,
               const std::function<bool()> &done, int seconds = 10) {
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (std::chrono::steady_clock::now() < until) {
    step();
    if (done())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}

// What a text output holds; empty while it holds nothing yet.
std::string text(PhGraphNode &node, const char *output) {
  const PhVariant &value = node.findOutput(output)->value();
  return value.isString() ? value.toString() : std::string();
}

// A domain no other run of these tests is on at the same time, mostly.
uint32_t freshDomain() {
  static const uint32_t base = [] {
    std::random_device random;
    return 100 + random() % 100;
  }();
  static uint32_t next = 0;
  return base + next++;
}

const char *kPoseIdl = R"(
module phtest {
  struct Vec3 { double x; double y; double z; };
  enum Mode { IDLE, RUNNING };
  struct Pose {
    string frame;
    Vec3 position;
    sequence<Vec3> path;
    Mode mode;
    long count;
  };
};
)";

class Scratch {
public:
  Scratch() {
    std::random_device random;
    _root = fs::temp_directory_path() /
            ("phantom-dds-test-" + std::to_string(random()));
    fs::create_directories(_root);
  }
  ~Scratch() {
    std::error_code ec;
    fs::remove_all(_root, ec);
  }
  std::string write(const std::string &relative, const std::string &text) {
    const fs::path path = _root / relative;
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
    return PhFilePath::toUtf8(path);
  }

private:
  fs::path _root;
};

DynamicType::_ref_type poseType(Scratch &scratch) {
  std::vector<DynamicType::_ref_type> types;
  std::string error;
  EXPECT_TRUE(PhDdsIdl::load(scratch.write("pose.idl", kPoseIdl), types, error))
      << error;
  for (const auto &type : types)
    if (type->get_name().to_string() == "phtest::Pose")
      return type;
  return nullptr;
}

// Another program on the domain: a participant of its own, writing samples
// of a type it announces.
class OtherProgram {
public:
  OtherProgram(uint32_t domain, const std::string &topic,
               const DynamicType::_ref_type &type)
      : _type(type) {
    auto factory = DomainParticipantFactory::get_instance();
    _participant = factory->create_participant(domain, PARTICIPANT_QOS_DEFAULT);
    TypeSupport support(new DynamicPubSubType(type));
    support.register_type(_participant);
    _topic = _participant->create_topic(topic, support.get_type_name(),
                                        TOPIC_QOS_DEFAULT);
    _publisher = _participant->create_publisher(PUBLISHER_QOS_DEFAULT);
    _writer = _publisher->create_datawriter(_topic, DATAWRITER_QOS_DEFAULT);
  }
  ~OtherProgram() {
    _participant->delete_contained_entities();
    DomainParticipantFactory::get_instance()->delete_participant(_participant);
  }
  bool write(const std::string &json) {
    DynamicData::_ref_type sample;
    std::string error;
    if (!PhDdsJson::fromJson(PhArchive::fromJson(json), _type, sample, error))
      return false;
    return _writer->write(&sample) == RETCODE_OK;
  }

private:
  DynamicType::_ref_type _type;
  DomainParticipant *_participant = nullptr;
  Topic *_topic = nullptr;
  Publisher *_publisher = nullptr;
  DataWriter *_writer = nullptr;
};

class ShutdownAtExit : public ::testing::Environment {
public:
  void TearDown() override { PhDdsDomain::shutdown(); }
};
const auto *kShutdown =
    ::testing::AddGlobalTestEnvironment(new ShutdownAtExit());

} // namespace

TEST(PhDdsIdl, IncludesAreFoundBesideAndAboveTheFile) {
  Scratch scratch;
  scratch.write("share/geo/msg/Point.idl",
                "module geo { module msg { struct Point { double x; double y; "
                "}; }; };\n");
  scratch.write("share/geo/msg/Unit.idl",
                "module geo { module msg { enum Unit { METRE, FOOT }; }; };\n");
  const std::string path = scratch.write(
      "share/nav/msg/Goal.idl",
      "#include \"geo/msg/Point.idl\"\n"
      "#include \"geo/msg/Point.idl\"\n" // twice: read once
      "#include <geo/msg/Unit.idl>\n"
      "module nav { module msg { struct Goal { geo::msg::Point where; "
      "geo::msg::Unit unit; string label; }; }; };\n");
  std::vector<DynamicType::_ref_type> types;
  std::string error;
  ASSERT_TRUE(PhDdsIdl::load(path, types, error)) << error;
  ASSERT_FALSE(types.empty());
  EXPECT_EQ(types.back()->get_name().to_string(), "nav::msg::Goal");
  EXPECT_EQ(types.back()->get_member_count(), 3u);

  const std::string broken =
      scratch.write("share/nav/msg/Broken.idl", "#include \"none/Here.idl\"\n");
  EXPECT_FALSE(PhDdsIdl::load(broken, types, error));
  EXPECT_NE(error.find("none/Here.idl"), std::string::npos) << error;
}

TEST(PhDdsJson, MembersLeftOutTakeTheirDefaults) {
  Scratch scratch;
  auto type = poseType(scratch);
  ASSERT_TRUE(type);
  // A pin's text where a number goes, an enum by its value, a sequence
  // element with only one member said.
  const auto given = PhArchive::fromJson(
      R"({"position": {"x": 1.5}, "path": [{"y": 2}], "mode": 1,
          "count": "7"})");
  DynamicData::_ref_type sample;
  std::string error;
  ASSERT_TRUE(PhDdsJson::fromJson(given, type, sample, error)) << error;
  PhArchive back;
  ASSERT_TRUE(PhDdsJson::toJson(sample, back, error)) << error;
  EXPECT_EQ(back["frame"], "");
  EXPECT_DOUBLE_EQ(back["position"]["x"].asDouble(), 1.5);
  EXPECT_DOUBLE_EQ(back["position"]["y"].asDouble(), 0.0);
  ASSERT_EQ(back["path"].size(), 1u);
  EXPECT_DOUBLE_EQ(back["path"][0]["x"].asDouble(), 0.0);
  EXPECT_DOUBLE_EQ(back["path"][0]["y"].asDouble(), 2.0);
  // Fast DDS's IDL parser scopes enum literals; either name is taken.
  EXPECT_EQ(back["mode"], "phtest::RUNNING");
  EXPECT_EQ(back["count"], 7);
  ASSERT_TRUE(PhDdsJson::fromJson(PhArchive::fromJson(R"({"mode": "IDLE"})"),
                                  type, sample, error))
      << error;
  EXPECT_FALSE(PhDdsJson::fromJson(PhArchive::fromJson(R"({"mode": "PAUSED"})"),
                                   type, sample, error));

  // Nothing at all is a sample at its defaults.
  ASSERT_TRUE(PhDdsJson::fromJson(nullptr, type, sample, error)) << error;
  EXPECT_EQ(PhDdsJson::defaults(type)["mode"], "phtest::IDLE");
}

TEST(PhDdsJson, AMemberTheTypeDoesNotHaveIsAnError) {
  Scratch scratch;
  auto type = poseType(scratch);
  ASSERT_TRUE(type);
  DynamicData::_ref_type sample;
  std::string error;
  EXPECT_FALSE(PhDdsJson::fromJson(
      PhArchive::fromJson(R"({"position": {"w": 1}})"), type, sample, error));
  EXPECT_NE(error.find("\"w\""), std::string::npos) << error;
  EXPECT_NE(error.find("position"), std::string::npos) << error;
  EXPECT_FALSE(PhDdsJson::fromJson(PhArchive::fromJson(R"({"count": "many"})"),
                                   type, sample, error));
  EXPECT_NE(error.find("count"), std::string::npos) << error;
}

// A 64-bit member keeps every digit both ways: past INT64_MAX, and past what a
// double holds exactly.
TEST(PhDdsJson, A64BitMemberKeepsEveryDigit) {
  Scratch scratch;
  std::vector<DynamicType::_ref_type> types;
  std::string error;
  ASSERT_TRUE(PhDdsIdl::load(
      scratch.write("stamp.idl", "module phtest { struct Stamp { "
                                 "unsigned long long id; long long offset; "
                                 "}; };\n"),
      types, error))
      << error;
  DynamicType::_ref_type type;
  for (const auto &each : types)
    if (each->get_name().to_string() == "phtest::Stamp")
      type = each;
  ASSERT_TRUE(type);
  // Out of a sample: Fast DDS writes every digit, and so do we after it.
  constexpr uint64_t kId = std::numeric_limits<uint64_t>::max() - 1;
  constexpr int64_t kOffset = std::numeric_limits<int64_t>::min() + 1;
  DynamicData::_ref_type data =
      DynamicDataFactory::get_instance()->create_data(type);
  ASSERT_TRUE(data);
  ASSERT_EQ(data->set_uint64_value(data->get_member_id_by_name("id"), kId),
            RETCODE_OK);
  ASSERT_EQ(
      data->set_int64_value(data->get_member_id_by_name("offset"), kOffset),
      RETCODE_OK);
  PhArchive out;
  ASSERT_TRUE(PhDdsJson::toJson(data, out, error)) << error;
  DynamicDataFactory::get_instance()->delete_data(data);
  EXPECT_EQ(out["id"].as<uint64_t>(), kId) << out.toJson();
  EXPECT_EQ(out["offset"].asInt(), kOffset) << out.toJson();
  EXPECT_EQ(PhDdsJson::toVariant(out["id"]).toUInt64(), kId);

  // Into one: Fast DDS's reader takes a uint64 only up to INT64_MAX (it reads
  // the number signed), so that is as far as this goes.
  constexpr uint64_t kLargest = std::numeric_limits<int64_t>::max();
  DynamicData::_ref_type sample;
  ASSERT_TRUE(PhDdsJson::fromJson(
      PhArchive::object({{"id", kLargest}, {"offset", kOffset}}), type, sample,
      error))
      << error;
  PhArchive back;
  ASSERT_TRUE(PhDdsJson::toJson(sample, back, error)) << error;
  EXPECT_EQ(back["id"].as<uint64_t>(), kLargest) << back.toJson();
  EXPECT_EQ(back["offset"].asInt(), kOffset) << back.toJson();
}
TEST(PhDdsJson, PathsReachIntoObjectsAndLists) {
  PhArchive json = PhArchive::fromJson(
      R"({"header": {"frame_id": "map"}, "poses": [{"x": 1}, {"x": 2}]})");
  ASSERT_TRUE(PhDdsJson::find(json, "header.frame_id"));
  EXPECT_EQ(*PhDdsJson::find(json, "header.frame_id"), "map");
  EXPECT_EQ(*PhDdsJson::find(json, "poses[1].x"), 2);
  EXPECT_FALSE(PhDdsJson::find(json, "poses[2].x"));
  EXPECT_FALSE(PhDdsJson::find(json, "header.stamp"));

  std::string error;
  PhArchive made;
  ASSERT_TRUE(PhDdsJson::assign(made, "linear.x", 0.5, error)) << error;
  ASSERT_TRUE(PhDdsJson::assign(made, "values[2]", 3, error)) << error;
  EXPECT_EQ(made["linear"]["x"], 0.5);
  ASSERT_EQ(made["values"].size(), 3u);
  EXPECT_TRUE(made["values"][0].isNull());
  EXPECT_FALSE(PhDdsJson::assign(made, "linear.x.y", 1, error));

  EXPECT_TRUE(PhDdsJson::toVariant(PhArchive(2.5)).isReal());
  EXPECT_EQ(PhDdsJson::toVariant(PhArchive("a")).toString(), "a");
  EXPECT_EQ(PhDdsJson::toVariant(PhArchive::array({1, 2})).toString(), "[1,2]");
}

TEST(PhDdsDomain, ARosNameFindsItsMessageInTheIdl) {
  Scratch scratch;
  const std::string idl = scratch.write(
      "share/std_msgs/msg/String.idl",
      "module std_msgs { module msg { struct String { string data; }; }; };\n");
  std::string error;
  auto domain = PhDdsDomain::acquire(freshDomain(), error);
  ASSERT_TRUE(domain) << error;
  DynamicType::_ref_type type;
  ASSERT_TRUE(domain->resolveType(
      {"rt/chatter", "std_msgs::msg::dds_::String_", idl}, type, error))
      << error;
  EXPECT_EQ(type->get_name().to_string(), "std_msgs::msg::dds_::String_");
  EXPECT_EQ(type->get_member_count(), 1u);

  // Without an IDL, a type no one has announced cannot be had.
  EXPECT_FALSE(domain->resolveType({"rt/none", "", ""}, type, error));
  EXPECT_NE(error.find("rt/none"), std::string::npos) << error;
}

TEST(PhDdsNodes, BytesGoFromSendToReceive) {
  const int domain = static_cast<int>(freshDomain());
  PhDdsReceiveNode receiver;
  receiver.setDomain(domain);
  receiver.setTopic("phtest/bytes");
  receiver.setQos("reliable");
  receiver.setQueue(true);
  receiver.onStart();
  PhDdsSendNode sender;
  sender.setDomain(domain);
  sender.setTopic("phtest/bytes");
  sender.onStart();
  ASSERT_EQ(sender.getStatus(), "sending on phtest/bytes");

  const std::string payload("b\0y\xfftes", 7);
  sender.findInput("data")->setValue(PhVariant(payload));
  std::string got;
  ASSERT_TRUE(stepUntil(
      [&] {
        sender.process();
        receiver.process();
      },
      [&] {
        got = text(receiver, "data");
        return !got.empty();
      }))
      << receiver.getStatus();
  EXPECT_EQ(got, payload);
  receiver.onStop();
  sender.onStop();
}

TEST(PhDdsNodes, ASubscriberLearnsTheTypeFromAnotherProgram) {
  Scratch scratch;
  auto type = poseType(scratch);
  ASSERT_TRUE(type);
  const uint32_t domain = freshDomain();
  OtherProgram other(domain, "phtest/pose", type);

  PhDdsSubscribeNode subscriber;
  subscriber.setDomain(static_cast<int>(domain));
  subscriber.setTopic("phtest/pose");
  subscriber.setFields({"position.y", "mode", "frame"});
  subscriber.onStart();
  ASSERT_TRUE(subscriber.findOutput("position.y"));
  ASSERT_TRUE(stepUntil(
      [&] {
        other.write(R"({"frame": "map", "position": {"y": 4.25},
                         "mode": "RUNNING"})");
        subscriber.process();
      },
      [&] { return !text(subscriber, "message").empty(); }))
      << subscriber.getStatus();
  EXPECT_EQ(subscriber.getStatus(),
            "subscribed to phtest/pose as phtest::Pose");
  EXPECT_DOUBLE_EQ(subscriber.findOutput("position.y")->value().toDouble(),
                   4.25);
  EXPECT_EQ(text(subscriber, "mode"), "phtest::RUNNING");
  EXPECT_EQ(text(subscriber, "frame"), "map");

  // The topic is listed with its type.
  EXPECT_NE(subscriber.getTopicListStr().find("phtest/pose  (phtest::Pose"),
            std::string::npos)
      << subscriber.getTopicListStr();
  subscriber.onStop();
}

TEST(PhDdsNodes, APublisherWithAnIdlReachesASubscriberHere) {
  Scratch scratch;
  const std::string idl = scratch.write("pose.idl", kPoseIdl);
  const int domain = static_cast<int>(freshDomain());

  PhDdsPublishNode publisher;
  publisher.setDomain(domain);
  publisher.setTopic("phtest/goal");
  publisher.setIdl(idl);
  publisher.setType("phtest::Pose");
  publisher.setFields({"position.x"});
  const std::string shape = publisher.getMessageTemplate();
  EXPECT_NE(shape.find("\"path\""), std::string::npos) << shape;
  publisher.onStart();

  // No type, no IDL: the type the publisher here uses.
  PhDdsSubscribeNode subscriber;
  subscriber.setDomain(domain);
  subscriber.setTopic("phtest/goal");
  subscriber.setQos("reliable");
  subscriber.onStart();

  publisher.findInput("message")->setValue(PhVariant(R"({"count": 3})"));
  publisher.findInput("position.x")->setValue(PhVariant(2.0));
  PhArchive got;
  ASSERT_TRUE(stepUntil(
      [&] {
        publisher.process();
        subscriber.process();
      },
      [&] {
        const std::string message = text(subscriber, "message");
        if (message.empty())
          return false;
        got = PhArchive::fromJson(message);
        return true;
      }))
      << publisher.getStatus() << " / " << subscriber.getStatus();
  EXPECT_EQ(got["count"], 3);
  EXPECT_DOUBLE_EQ(got["position"]["x"].asDouble(), 2.0);
  EXPECT_TRUE(text(publisher, "error").empty());

  // A message that does not fit fails, and says why.
  publisher.findInput("message")->setValue(PhVariant(R"({"colour": 1})"));
  publisher.process();
  EXPECT_NE(text(publisher, "error").find("colour"), std::string::npos);
  publisher.onStop();
  subscriber.onStop();
}

// With ROS 2 on this machine: `ros2 run demo_nodes_cpp talker` running (and
// ROS_DOMAIN_ID, if set, the same here). Run with
// --gtest_also_run_disabled_tests.
TEST(PhDdsRos, DISABLED_ASubscriberHearsARosTalker) {
  const char *rosDomain = std::getenv("ROS_DOMAIN_ID");
  PhDdsSubscribeNode subscriber;
  subscriber.setDomain(rosDomain ? std::atoi(rosDomain) : 0);
  subscriber.setTopic("rt/chatter");
  subscriber.setFields({"data"});
  subscriber.onStart();
  ASSERT_TRUE(stepUntil([&] { subscriber.process(); },
                        [&] { return !text(subscriber, "data").empty(); }, 20))
      << subscriber.getStatus();
  std::cout << subscriber.getStatus() << "\n"
            << text(subscriber, "message") << "\n";
  EXPECT_NE(text(subscriber, "data").find("Hello"), std::string::npos);
  subscriber.onStop();
}

// With `ros2 run demo_nodes_cpp listener` running: it should print what
// comes, the type taken from the listener's own announcement.
TEST(PhDdsRos, DISABLED_APublisherReachesARosListener) {
  const char *rosDomain = std::getenv("ROS_DOMAIN_ID");
  PhDdsPublishNode publisher;
  publisher.setDomain(rosDomain ? std::atoi(rosDomain) : 0);
  publisher.setTopic("rt/chatter");
  publisher.onStart();
  int published = 0;
  ASSERT_TRUE(stepUntil(
      [&] {
        publisher.findInput("message")->setValue(
            PhVariant(R"({"data": "Hello from Phantom Studio )" +
                      std::to_string(published) + "\"}"));
        publisher.process();
        if (text(publisher, "error").empty())
          ++published;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
      },
      [&] { return published >= 10; }, 30))
      << publisher.getStatus();
  std::cout << publisher.getStatus() << "\n";
  publisher.onStop();
}
