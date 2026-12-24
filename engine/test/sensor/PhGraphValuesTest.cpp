// Numbers of a graph as a sensor: published, recorded, and read again as what
// they were.

#include "PhEngine.hpp"
#include "core/PhColor.hpp"
#include "device/sensor/PhValues.hpp"
#include "graph/PhChannels.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/device/PhPublishValuesNode.hpp"
#include "graph/nodes/device/PhValuesSensorNode.hpp"
#include "graph/nodes/math/PhMathNode.hpp"
#include "math/PhVector.hpp"
#include "os/PhFilePath.hpp"
#include "resource/device/PhGraphValuesResource.hpp"
#include "resource/device/PhSensorPlaybackResource.hpp"
#include "resource/device/PhSensorRecorderResource.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using Names = std::vector<std::string>;

bool eventually(const std::function<bool()> &done) {
  const auto end = std::chrono::steady_clock::now() + 6s;
  while (!done()) {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(2ms);
  }
  return true;
}

double numberAt(const PhGraphNode &node, const char *pin) {
  return node.findOutput(pin)->value().toReal();
}

template <typename T> T the(const PhGraphNode &node, const char *pin) {
  const auto value = node.findOutput(pin)->value().getAs<T>();
  EXPECT_TRUE(value) << pin;
  return value ? *value : T();
}

} // namespace

TEST(PhGraphValues, SeveralNodesMakeOneSample) {
  auto device = std::make_shared<PhGraphValuesResource>();
  const auto sensor = device->find<PhValuesSensor>();
  ASSERT_TRUE(sensor);
  PhPublishValuesNode one;
  one.setInputNames("fader, both");
  one.setDevice(PhRef<PhGraphValuesResource>(device));
  one.findInput("fader")->setValue(PhVariant(0.5));
  one.findInput("both")->setValue(PhVariant(1.0));
  one.process();
  EXPECT_EQ(sensor->latest()->names, (Names{"fader", "both"}));
  {
    PhPublishValuesNode two;
    two.setInputNames("both level");
    two.setDevice(PhRef<PhGraphValuesResource>(device));
    two.findInput("both")->setValue(PhVariant(2.0));
    two.findInput("level")->setValue(PhVariant(3.0));
    two.process();
    EXPECT_EQ(sensor->latest()->names, (Names{"fader", "both", "level"}));
    EXPECT_EQ(sensor->latest()->values, (std::vector<double>{0.5, 2.0, 3.0}));
  }
  // It is gone, and what it said with it.
  EXPECT_EQ(sensor->latest()->names, (Names{"fader", "both"}));
  EXPECT_EQ(sensor->latest()->values, (std::vector<double>{0.5, 1.0}));
  const uint64_t samples = sensor->frameCount();
  one.process(); // the same again is a sample as well
  EXPECT_EQ(sensor->frameCount(), samples + 1);
  one.setDevice({});
  EXPECT_EQ(sensor->frameCount(), samples + 1);
  one.process();
  EXPECT_EQ(sensor->frameCount(), samples + 1);
}

TEST(PhGraphValues, AreRecordedAndComeBackAsWhatTheyWere) {
  auto device = std::make_shared<PhGraphValuesResource>();
  PhPublishValuesNode publish;
  publish.setInputNames("held, position, uv, tint");
  publish.setDevice(PhRef<PhGraphValuesResource>(device));
  const auto touch = [&](bool held, float x) {
    publish.findInput("held")->setValue(PhVariant(held));
    publish.findInput("position")
        ->setValue(PhVariant(std::make_shared<PhVector3f>(x, 0.5f, -2.0f)));
    publish.findInput("uv")->setValue(
        PhVariant(std::make_shared<PhVector2f>(x, 0.25f)));
    publish.findInput("tint")->setValue(
        PhVariant(std::make_shared<PhColor>(1.0f, 0.5f, 0.25f, 0.75f)));
    publish.process();
  };

  const std::string file = PhFilePath::toUtf8(
      std::filesystem::path(testing::TempDir()) / "phantom graph values.mcap");
  PhSensorRecorderResource recorder;
  recorder.setDevice(PhRef<PhSensorSourceResource>(device));
  recorder.setPath(file);
  recorder.startRecording();
  ASSERT_TRUE(recorder.isRecording()) << recorder.status().message;
  for (int i = 0; i <= 20; ++i) {
    touch(i >= 5 && i < 15, 0.05f * static_cast<float>(i));
    std::this_thread::sleep_for(5ms);
  }
  EXPECT_TRUE(eventually([&] { return device->isStreaming(); }))
      << device->status().message;
  recorder.stopRecording();
  EXPECT_NE(recorder.status().message.find("21 samples"), std::string::npos)
      << recorder.status().message;

  // To open in other tools, as PhSensorRecordingTest has it.
  if (const char *dump = std::getenv("PHANTOM_SENSOR_RECORDING_DUMP"))
    std::filesystem::copy_file(
        PhFilePath::fromUtf8(file),
        std::filesystem::path(dump) / "graph values.mcap",
        std::filesystem::copy_options::overwrite_existing);

  auto playback = std::make_shared<PhSensorPlaybackResource>();
  playback->setPath(file);
  playback->setRepeat(false);
  PhValuesSensorNode read;
  read.setDevice(PhRef<PhSensorSourceResource>(playback));
  read.setOutputNames("held position uv tint");
  read.process();
  EXPECT_EQ(read.status().severity, PhSeverity::Info);
  playback->enable();
  std::vector<double> held;
  float farthest = 0.0f;
  ASSERT_TRUE(eventually([&] {
    read.process();
    if (read.findOutput("held")->value().isValid()) {
      if (const double now = numberAt(read, "held");
          held.empty() || held.back() != now)
        held.push_back(now);
      farthest = the<PhVector3f>(read, "position").x();
    }
    return playback->status().message.find("end") != std::string::npos;
  })) << playback->status().message;
  read.process();
  EXPECT_EQ(held, (std::vector<double>{0.0, 1.0, 0.0})); // down once, and up
  EXPECT_FLOAT_EQ(farthest, 1.0f);
  EXPECT_EQ(read.status().severity, PhSeverity::Ok) << read.status().message;
  const auto position = the<PhVector3f>(read, "position");
  EXPECT_FLOAT_EQ(position.y(), 0.5f);
  EXPECT_FLOAT_EQ(position.z(), -2.0f);
  EXPECT_FLOAT_EQ(the<PhVector2f>(read, "uv").y(), 0.25f);
  const auto tint = the<PhColor>(read, "tint");
  EXPECT_FLOAT_EQ(tint.b, 0.25f);
  EXPECT_FLOAT_EQ(tint.a, 0.75f);
  const auto all = read.findOutput("values")->value().getAs<PhChannels>();
  ASSERT_TRUE(all);
  EXPECT_EQ(all->size(), 10u);
  EXPECT_DOUBLE_EQ(all->value("uv.y").value_or(0.0), 0.25);
  playback->disable();
  std::filesystem::remove(PhFilePath::fromUtf8(file));
}

TEST(PhGraphValues, ANameThatIsNotThereIsToldAndNoneOfTheNodesOwnIsTaken) {
  auto device = std::make_shared<PhGraphValuesResource>();
  const Names names{"a"};
  const std::vector<double> values{4.0};
  device->publish(&names, names, values);
  PhValuesSensorNode read;
  read.setDevice(PhRef<PhSensorSourceResource>(device));
  read.setOutputNames("a, values, b, a");
  const uint64_t received = read.findOutput("received")->revision();
  read.process();
  EXPECT_DOUBLE_EQ(numberAt(read, "a"), 4.0);
  EXPECT_FALSE(read.findOutput("b")->value().isValid());
  EXPECT_TRUE(read.findOutput("values")->value().getAs<PhChannels>());
  EXPECT_EQ(read.outputs().size(), 5u);
  EXPECT_EQ(read.status().severity, PhSeverity::Warning);
  EXPECT_NE(read.status().message.find("b"), std::string::npos);
  EXPECT_EQ(read.findOutput("received")->revision(), received + 1);
  read.process();
  EXPECT_EQ(read.findOutput("received")->revision(), received + 1);

  // A pin that is named again is the one it was.
  const PhGraphPort *pin = read.findOutput("a");
  read.setOutputNames("b");
  EXPECT_EQ(read.findOutput("a"), nullptr);
  read.setOutputNames("b a");
  EXPECT_EQ(read.findOutput("a"), pin);
}

// In graphs that play: one publishes for as long as it does, another reads.
TEST(PhGraphValues, AGraphThatStopsPublishesNoMore) {
  auto device = std::make_shared<PhGraphValuesResource>();
  PhGraphScene scene;
  auto *publish = static_cast<PhPublishValuesNode *>(
      scene.graph().addNode(std::make_shared<PhPublishValuesNode>()));
  auto *read = static_cast<PhValuesSensorNode *>(
      scene.graph().addNode(std::make_shared<PhValuesSensorNode>()));
  publish->setInputNames("level");
  publish->findInput("level")->setValue(PhVariant(0.25));
  publish->setDevice(PhRef<PhGraphValuesResource>(device));
  read->setDevice(PhRef<PhSensorSourceResource>(device));
  read->setOutputNames("level");
  scene.load();
  scene.start();
  EXPECT_TRUE(device->isEnabled());
  for (int i = 0; i < 3; ++i)
    scene.update(0.01);
  EXPECT_DOUBLE_EQ(numberAt(*read, "level"), 0.25);
  EXPECT_TRUE(eventually([&] { return device->isStreaming(); }));
  scene.stop();
  EXPECT_TRUE(eventually([&] {
    return device->status().message.find("Nothing is published") !=
           std::string::npos;
  })) << device->status().message;
  EXPECT_TRUE(eventually([&] { return !device->isStreaming(); }));
  scene.unload();
}

TEST(PhGraphValues, ASavedGraphKeepsTheWiresOfItsNamedPins) {
  PhGraphScene scene;
  PhGraph &graph = scene.graph();
  auto *read = static_cast<PhValuesSensorNode *>(
      graph.addNode(std::make_shared<PhValuesSensorNode>()));
  auto *math = graph.addNode(std::make_shared<PhMathNode>());
  auto *publish = static_cast<PhPublishValuesNode *>(
      graph.addNode(std::make_shared<PhPublishValuesNode>()));
  read->setOutputNames("position.x, held");
  publish->setInputNames("twice");
  ASSERT_TRUE(graph.connectByPortNames(read, "position.x", math, "a"));
  ASSERT_TRUE(graph.connectByPortNames(math, "out", publish, "twice"));
  const auto file =
      std::filesystem::path(testing::TempDir()) / "phantom graph values.scene";
  ASSERT_TRUE(scene.saveToFile(file.string()));
  PhGraphScene opened;
  ASSERT_TRUE(opened.loadFromFile(file.string()));
  std::filesystem::remove(file);
  ASSERT_EQ(opened.graph().connections().size(), 2u);
  const auto *again = opened.graph().findNode(read->id());
  ASSERT_TRUE(again);
  EXPECT_EQ(again->outputs().size(), 5u);
  EXPECT_EQ(opened.graph().connections().front()->fromPort(),
            again->findOutput("position.x"));
}
