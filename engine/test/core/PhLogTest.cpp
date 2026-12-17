#include "core/PhLog.hpp"

#include <chrono>
#include <memory>
#include <mutex>
#include <string>

#include <gtest/gtest.h>

namespace {

struct CapturedMessage {
  PhLog::Level level = PhLog::Level::Info;
  std::string file;
  int line = 0;
  std::string text;
  std::chrono::system_clock::time_point time;
};

class CaptureSink : public PhLog::Sink {
public:
  CapturedMessage last() {
    std::lock_guard lock(_mutex);
    return _last;
  }

  void write(const PhLog::Record &record) override {
    std::lock_guard lock(_mutex);
    _last.level = record.level;
    _last.file = std::string(record.file);
    _last.line = record.line;
    _last.text = std::string(record.message);
    _last.time = record.time;
  }

private:
  std::mutex _mutex;
  CapturedMessage _last;
};

} // namespace

TEST(PhLogTest, MacrosCarryTheCallingLine) {
  auto sink = std::make_shared<CaptureSink>();
  PhLog::addSink(sink);

  const auto before = std::chrono::system_clock::now();
  const int line = __LINE__ + 1;
  PH_LOG_WARN("value {}", 42);

  EXPECT_EQ(sink->last().text, "value 42");
  EXPECT_EQ(sink->last().level, PhLog::Level::Warn);
  EXPECT_EQ(sink->last().line, line);
  EXPECT_NE(sink->last().file.find("PhLogTest.cpp"), std::string::npos);
  EXPECT_GE(sink->last().time, before);
}

TEST(PhLogTest, LogAtCarriesTheGivenPlace) {
  auto sink = std::make_shared<CaptureSink>();
  PhLog::addSink(sink);

  PhLog::logAt(PhLog::Level::Error, "/project/assets/scripts/Spinner.py", 12,
               "boom");

  EXPECT_EQ(sink->last().text, "boom");
  EXPECT_EQ(sink->last().level, PhLog::Level::Error);
  EXPECT_EQ(sink->last().file, "/project/assets/scripts/Spinner.py");
  EXPECT_EQ(sink->last().line, 12);

  // No place at all: nothing for the Log panel to open.
  PhLog::logAt(PhLog::Level::Info, nullptr, 7, "nowhere");
  EXPECT_EQ(sink->last().text, "nowhere");
  EXPECT_EQ(sink->last().file, "");
  EXPECT_EQ(sink->last().line, 0);
}

// A message with no arguments is not a format: its braces are its own, as
// they were when spdlog took the call.
TEST(PhLogTest, AMessageWithoutArgumentsIsTakenAsItIs) {
  auto sink = std::make_shared<CaptureSink>();
  PhLog::addSink(sink);

  PH_LOG_INFO("{\"key\": 1} {{}}");
  EXPECT_EQ(sink->last().text, "{\"key\": 1} {{}}");

  const std::string built = "built {} at runtime";
  PH_LOG_INFO(built);
  EXPECT_EQ(sink->last().text, built);

  PH_LOG_INFO("escaped {{}} with {}", 1);
  EXPECT_EQ(sink->last().text, "escaped {} with 1");
}

// A width is an argument, so only the run can refuse it -- and a log call is
// never what throws.
TEST(PhLogTest, AMessageThatCannotBeFormattedIsStillLogged) {
  auto sink = std::make_shared<CaptureSink>();
  PhLog::addSink(sink);

  const int width = -1;
  EXPECT_NO_THROW(PH_LOG_WARN("padded {:{}}", 7, width));
  EXPECT_NE(sink->last().text.find("could not format"), std::string::npos)
      << sink->last().text;
  EXPECT_NE(sink->last().text.find("padded {:{}}"), std::string::npos);
  EXPECT_EQ(sink->last().level, PhLog::Level::Warn);
}

TEST(PhLogTest, LevelsAreNamedAsTheLogFileNamesThem) {
  EXPECT_EQ(PhLog::levelName(PhLog::Level::Trace), "trace");
  EXPECT_EQ(PhLog::levelName(PhLog::Level::Warn), "warning");
  EXPECT_EQ(PhLog::levelName(PhLog::Level::Error), "error");
  EXPECT_EQ(PhLog::levelName(PhLog::Level::Critical), "critical");
}

TEST(PhLogTest, CategoryFollowsModuleNaming) {
  EXPECT_EQ(PhLog::categoryOf("/r/engine/src/math/PhVector.cpp"), "Math");
  EXPECT_EQ(PhLog::categoryOf("/r/engine/src/ai/PhAiServer.cpp"), "AI");
  // Layers group one folder down; their own files keep the layer's name.
  EXPECT_EQ(PhLog::categoryOf("/r/engine/src/device/rfid/PhRfidAccess.cpp"),
            "RFID");
  EXPECT_EQ(PhLog::categoryOf("/r/engine/src/device/sensor/PhSensors.cpp"),
            "Sensor");
  EXPECT_EQ(PhLog::categoryOf("/r/engine/src/device/PhDeviceService.hpp"),
            "Device");
  EXPECT_EQ(PhLog::categoryOf("/r/engine/src/serial/PhSerialPort.cpp"),
            "Serial");
  EXPECT_EQ(PhLog::categoryOf("/r/engine/src/device/pin/PhPinAccess.cpp"),
            "Pin");
  EXPECT_EQ(PhLog::categoryOf("/r/engine/src/device/actuator/PhActuator.cpp"),
            "Actuator");
  EXPECT_EQ(PhLog::categoryOf("/r/engine/src/gpu/PhGpuDevice.cpp"), "Gpu");
  EXPECT_EQ(PhLog::categoryOf("/r/engine/src/scene/PhScene.cpp"), "Scene");
  EXPECT_EQ(PhLog::categoryOf(
                "/r/engine/src/scene/3d/components/physics/PhRigidBody.cpp"),
            "Scene3d");
  EXPECT_EQ(PhLog::categoryOf("/r/engine/src/scene/graph/nodes/math/PhX.cpp"),
            "SceneGraph");
  EXPECT_EQ(PhLog::categoryOf("/r/engine/src/graph/nodes/math/PhX.cpp"),
            "Graph");
  EXPECT_EQ(
      PhLog::categoryOf(
          "/r/engine/src/scene/composite/components/PhTextLayerComponent.cpp"),
      "SceneComposite");
  EXPECT_EQ(PhLog::categoryOf("/r/engine/src/PhEngine.cpp"), "Engine");
  EXPECT_EQ(PhLog::categoryOf("C:\\r\\plugins\\PhantomNDI\\src\\PhNdi.cpp"),
            "NDI");
  EXPECT_EQ(PhLog::categoryOf("/r/editor/src/log/PhLogPanelModel.cpp"),
            "Editor");
  EXPECT_EQ(PhLog::categoryOf("/project/assets/scripts/Spinner.py"), "");
}
