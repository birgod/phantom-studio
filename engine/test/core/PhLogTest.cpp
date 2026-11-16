#include "core/PhLog.hpp"

#include <mutex>

#include <gtest/gtest.h>
#include <spdlog/sinks/base_sink.h>

namespace {

struct CapturedMessage {
  std::string file;
  int line = 0;
  std::string text;
};

class CaptureSink : public spdlog::sinks::base_sink<std::mutex> {
public:
  CapturedMessage last;

protected:
  void sink_it_(const spdlog::details::log_msg &msg) override {
    last.file = msg.source.filename ? msg.source.filename : "";
    last.line = msg.source.line;
    last.text.assign(msg.payload.data(), msg.payload.size());
  }
  void flush_() override {}
};

} // namespace

TEST(PhLogTest, MacrosCarryTheCallingLine) {
  auto sink = std::make_shared<CaptureSink>();
  PhLog::addSink(sink);

  const int line = __LINE__ + 1;
  PH_LOG_WARN("value {}", 42);

  EXPECT_EQ(sink->last.text, "value 42");
  EXPECT_EQ(sink->last.line, line);
  EXPECT_NE(sink->last.file.find("PhLogTest.cpp"), std::string::npos);
}

TEST(PhLogTest, LogAtCarriesTheGivenPlace) {
  auto sink = std::make_shared<CaptureSink>();
  PhLog::addSink(sink);

  PhLog::logAt(spdlog::level::err, "/project/assets/scripts/Spinner.py", 12,
               "boom");

  EXPECT_EQ(sink->last.text, "boom");
  EXPECT_EQ(sink->last.file, "/project/assets/scripts/Spinner.py");
  EXPECT_EQ(sink->last.line, 12);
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
