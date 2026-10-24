#include <PhDepthColorizeNode.hpp>
#include <PhDepthToPointCloudNode.hpp>
#include <PhDeviceResource.hpp>
#include <PhGraphPort.hpp>
#include <PhImage.hpp>
#include <PhMediaResource.hpp>
#include <PhMediaSource.hpp>
#include <PhPropertyInfo.hpp>
#include <PhSensorComponent3d.hpp>
#include <PhSensorNodes.hpp>
#include <PhSensorOps.hpp>
#include <PhSensorVideoResource.hpp>
#include <PhSensors.hpp>
#include <PhTensor.hpp>
#include <PhTensorOps.hpp>
#include <PhTypeChain.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <PhVideoCameraResource.hpp>
#include <chrono>
#include <cmath>
#include <gtest/gtest.h>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace {

// What a plugin writes: a device resource that declares its sensors and
// publishes into them. Driven by hand here, so every sample is known.
class TestDevice : public PhDeviceResource {
public:
  std::shared_ptr<PhCameraSensor> color =
      std::make_shared<PhCameraSensor>("Color");
  std::shared_ptr<PhCameraSensor> infrared =
      std::make_shared<PhCameraSensor>("Infrared 1");
  std::shared_ptr<PhDepthSensor> depth =
      std::make_shared<PhDepthSensor>("Depth");
  std::shared_ptr<PhImuSensor> imu =
      std::make_shared<PhImuSensor>("IMU", /*history=*/64);
  std::shared_ptr<PhRangeSensor> range =
      std::make_shared<PhRangeSensor>("Beam");
  std::shared_ptr<PhLaserScanSensor> lidar =
      std::make_shared<PhLaserScanSensor>("Scanner");
  int enables = 0;
  int disables = 0;

  TestDevice() { setSensors({color, infrared, depth, imu, range, lidar}); }

  void dropLidar() { setSensors({color, infrared, depth, imu, range}); }

  // A 4x2 depth image: 1 m everywhere but one pixel with no reading.
  void publishDepth(float metres = 1.0f, bool withColor = false) {
    PhDepthFrame frame;
    auto image = std::make_shared<PhImage>(4, 2, PhPixelFormat::R32F);
    auto *values = reinterpret_cast<float *>(image->data());
    for (int i = 0; i < 8; ++i)
      values[i] = metres;
    values[0] = 0.0f;
    frame.depth = image;
    frame.intrinsics.width = 4;
    frame.intrinsics.height = 2;
    frame.intrinsics.fx = frame.intrinsics.fy = 2.0f;
    frame.intrinsics.cx = 2.0f;
    frame.intrinsics.cy = 1.0f;
    frame.maxRange = 10.0f;
    if (withColor) {
      auto rgb = std::make_shared<PhImage>(4, 2, PhPixelFormat::RGB8);
      rgb->fill(255, 0, 0);
      frame.color = rgb;
    }
    depth->publish(std::move(frame));
  }

  void publishColor() {
    PhCameraFrame frame;
    auto image = std::make_shared<PhImage>(4, 2, PhPixelFormat::RGB8);
    image->fill(10, 20, 30);
    frame.image = image;
    frame.intrinsics = PhSensorIntrinsics::fromFovY(4, 2, 1.0f);
    color->publish(std::move(frame));
  }

protected:
  void onEnable() override {
    ++enables;
    setStreaming(true);
  }
  void onDisable() override {
    ++disables;
    setStreaming(false);
  }
};

std::shared_ptr<PhDeviceResource>
asDevice(const std::shared_ptr<TestDevice> &device) {
  return device;
}

// A live video input -- what a webcam asset is -- driven by hand.
class TestVideo : public PhMediaResource {
public:
  class Capture : public PhMediaSource {
  public:
    bool open() override { return true; }
    void close() override {}
    bool isOpen() const override { return true; }
    uint64_t frameCount() const override {
      std::lock_guard<std::mutex> lock(_mutex);
      return _count;
    }
    PhVideoFrame acquireFrame() override {
      std::lock_guard<std::mutex> lock(_mutex);
      return _frame;
    }
    // A new RGBA8 frame, as a camera publishes one.
    std::shared_ptr<const PhImage> push(int width, int height) {
      auto image =
          std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
      image->fill(1, 2, 3, 255);
      std::lock_guard<std::mutex> lock(_mutex);
      _frame = phVideoFrameFromImage(image);
      ++_count;
      return image;
    }

  private:
    mutable std::mutex _mutex;
    PhVideoFrame _frame;
    uint64_t _count = 0;
  };

  std::shared_ptr<Capture> capture = std::make_shared<Capture>();
  bool active = false;

  std::shared_ptr<PhMediaSource> openSource() override {
    return active ? capture : nullptr;
  }
  bool isPositioned() const override { return false; }

  // Another camera chosen: a new capture, announced the way a webcam asset
  // announces it.
  void swapCapture() {
    capture = std::make_shared<Capture>();
    notifyPropertyChanged("deviceName");
  }

protected:
  void onEnable() override { active = true; }
  void onDisable() override { active = false; }
};

// A kind the engine does not ship, defined the way a plugin defines one: a
// sample type with its name, and the views that suit it.
struct TestThermalFrame {
  static constexpr const char *kKind = "Thermal";
  PhSensorStamp stamp;
  std::shared_ptr<const PhImage> image; // RGBA8 false colour
};

std::shared_ptr<const PhImage> phSensorPicture(const TestThermalFrame &frame,
                                               const PhSensorViewParams &) {
  return frame.image;
}

struct TestSonarFrame {
  static constexpr const char *kKind = "Sonar";
  PhSensorStamp stamp;
  std::vector<float> echoes; // metres, straight ahead
};

std::shared_ptr<PhPointCloud> phSensorPoints(const TestSonarFrame &frame,
                                             const PhSensorViewParams &) {
  std::vector<PhPointCloud::Point> points;
  for (float echo : frame.echoes) {
    PhPointCloud::Point point;
    point.position = PhVector3f(0.0f, 0.0f, echo);
    points.push_back(point);
  }
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPoints(points);
  return cloud;
}

// A device with whatever sensors a test hands it.
class AnyDevice : public PhDeviceResource {
public:
  void declare(std::vector<std::shared_ptr<PhSensor>> sensors) {
    setSensors(std::move(sensors));
  }
};

template <typename Pred> bool waitFor(Pred pred) {
  for (int i = 0; i < 400; ++i) {
    if (pred())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return pred();
}

} // namespace

// ── Sensors ──────────────────────────────────────────────────────────────

TEST(PhSensor, PublishesStampsAndCounts) {
  PhRangeSensor sensor("Beam");
  EXPECT_EQ(sensor.kind(), "Range");
  EXPECT_EQ(sensor.frameCount(), 0u);
  EXPECT_EQ(sensor.latest(), nullptr);

  PhRangeFrame frame;
  frame.range = 1.5f;
  sensor.publish(frame);
  ASSERT_TRUE(sensor.latest());
  EXPECT_FLOAT_EQ(sensor.latest()->range, 1.5f);
  EXPECT_NE(sensor.latest()->stamp.hostTimeNs, 0); // filled in for the producer
  EXPECT_EQ(sensor.frameCount(), 1u);
}

TEST(PhSensor, KeepsTheHistoryItWasAskedFor) {
  PhImuSensor imu("IMU", 3);
  for (int i = 0; i < 5; ++i) {
    PhImuFrame frame;
    frame.accel = PhVector3f(static_cast<float>(i), 0.0f, 0.0f);
    frame.hasAccel = true;
    imu.publish(frame);
  }
  // Samples 3..5 kept; asking since 3 gives 4 and 5.
  const auto recent = imu.since(3);
  ASSERT_EQ(recent.size(), 2u);
  EXPECT_FLOAT_EQ(recent[0]->accel.x(), 3.0f);
  EXPECT_FLOAT_EQ(recent[1]->accel.x(), 4.0f);
  EXPECT_EQ(imu.since(0).size(), 3u);
}

TEST(PhSensor, CastsByKindNotByModule) {
  std::shared_ptr<PhSensor> sensor = std::make_shared<PhDepthSensor>("Depth");
  EXPECT_TRUE(phSensorCast<PhDepthSensor>(sensor));
  EXPECT_FALSE(phSensorCast<PhCameraSensor>(sensor));
}

TEST(PhDeviceResource, FindsSensorsByTypeAndName) {
  auto device = std::make_shared<TestDevice>();
  EXPECT_EQ(device->find<PhCameraSensor>(), device->color); // first camera
  EXPECT_EQ(device->find<PhCameraSensor>("Infrared 1"), device->infrared);
  EXPECT_EQ(device->find<PhCameraSensor>("Depth"), nullptr); // wrong type
  EXPECT_EQ(device->getSensorListStr(PhCameraSensor::kKind),
            "Color\nInfrared 1");
  EXPECT_EQ(device->getSensorNames()[5], "LaserScan/Scanner");
  EXPECT_EQ(device->getSensorNames().size(), 6u);

  const uint64_t version = device->getSensorsVersion();
  device->dropLidar();
  EXPECT_GT(device->getSensorsVersion(), version);
  EXPECT_EQ(device->find<PhLaserScanSensor>(), nullptr);
}

TEST(PhDeviceResource, StreamsWhileAnythingUsesIt) {
  auto device = std::make_shared<TestDevice>();
  device->enable();
  device->enable();
  EXPECT_EQ(device->enables, 1); // one stream for every user
  EXPECT_TRUE(device->isStreaming());
  device->disable();
  EXPECT_EQ(device->disables, 0);
  device->disable();
  EXPECT_EQ(device->disables, 1);
  EXPECT_FALSE(device->isStreaming());
}

TEST(PhDeviceResource, BaseTypeIsNotCreatable) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("DeviceResource");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->getConstructorCount(), 0u);
}

// ── Conversions ──────────────────────────────────────────────────────────

TEST(PhSensorIntrinsics, DeprojectAndProjectAreInverse) {
  const PhSensorIntrinsics k = PhSensorIntrinsics::fromFovY(640, 480, 1.0f);
  EXPECT_FLOAT_EQ(k.cx, 319.5f); // pixel centres at whole coordinates
  EXPECT_FLOAT_EQ(k.fx, k.fy);
  const PhVector3f p = k.deproject(100.0f, 50.0f, 2.5f);
  EXPECT_FLOAT_EQ(p.z(), 2.5f);
  const PhVector2f uv = k.project(p);
  EXPECT_NEAR(uv.x(), 100.0f, 1e-3f);
  EXPECT_NEAR(uv.y(), 50.0f, 1e-3f);
}

TEST(PhSensorOps, DepthDeprojectsIntoTheChosenAxes) {
  PhImage depth(4, 4, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth.data());
  for (int i = 0; i < 16; ++i)
    values[i] = 1.0f;
  values[0] = 0.0f;  // no reading
  values[15] = 9.0f; // beyond the cut below

  PhSensorIntrinsics k;
  k.width = 4;
  k.height = 4;
  k.fx = k.fy = 2.0f;
  k.cx = k.cy = 2.0f;

  PhSensorOps::PointCloudParams params;
  params.maxDepth = 5.0f;
  params.axes = PhSensorAxes::Optical;
  PhPointCloud optical =
      PhSensorOps::depthToPointCloud(depth, k, nullptr, params);
  ASSERT_EQ(optical.getPointCount(), 14u);
  // Pixel (1, 0) is the first kept: its centre is (1, 0), as OpenCV and
  // librealsense count, at 1 m -- up and left of the axis, y down in optical.
  PhVector3f p;
  ASSERT_TRUE(optical.readPosition(0, p));
  EXPECT_FLOAT_EQ(p.x(), -0.5f);
  EXPECT_FLOAT_EQ(p.y(), -1.0f);
  EXPECT_FLOAT_EQ(p.z(), 1.0f);

  // Scene axes are a camera node's: still in front (+z), and above is +y.
  params.axes = PhSensorAxes::Scene;
  PhPointCloud scene =
      PhSensorOps::depthToPointCloud(depth, k, nullptr, params);
  ASSERT_TRUE(scene.readPosition(0, p));
  EXPECT_FLOAT_EQ(p.x(), -0.5f);
  EXPECT_FLOAT_EQ(p.y(), 1.0f);
  EXPECT_FLOAT_EQ(p.z(), 1.0f);
  EXPECT_TRUE(scene.getSensorToLocal() == phSensorOpticalToScene());

  params.stride = 2;
  EXPECT_EQ(
      PhSensorOps::depthToPointCloud(depth, k, nullptr, params).getPointCount(),
      3u); // (0,0) has no reading
}

TEST(PhSensorOps, RegisteredColourColoursTheCloud) {
  TestDevice device;
  device.publishDepth(1.0f, /*withColor=*/true);
  PhPointCloud cloud = PhSensorOps::depthToPointCloud(*device.depth->latest());
  ASSERT_EQ(cloud.getPointCount(), 7u);
  PhColor c;
  ASSERT_TRUE(cloud.readColor(0, c));
  EXPECT_FLOAT_EQ(c.r, 1.0f);
  EXPECT_FLOAT_EQ(c.g, 0.0f);
  EXPECT_NE(cloud.getTimestampNs(), 0u);
}

TEST(PhSensorOps, ScanLiesOnTheFloorInSceneAxes) {
  PhLaserScanFrame scan;
  scan.angleMin = 0.0f;
  scan.angleIncrement = 3.14159265f / 2.0f;
  scan.ranges = {2.0f, 1.0f, 0.0f}; // forward, left, no return
  scan.maxRange = 10.0f;

  PhPointCloud cloud = PhSensorOps::scanToPointCloud(scan);
  ASSERT_EQ(cloud.getPointCount(), 2u);
  PhVector3f p;
  ASSERT_TRUE(cloud.readPosition(0, p));
  EXPECT_NEAR(p.x(), 0.0f, 1e-5f);
  EXPECT_NEAR(p.y(), 0.0f, 1e-5f);
  EXPECT_NEAR(p.z(), 2.0f, 1e-5f); // forward is +z
  ASSERT_TRUE(cloud.readPosition(1, p));
  EXPECT_NEAR(p.x(), -1.0f, 1e-5f); // left is -x
  EXPECT_NEAR(p.z(), 0.0f, 1e-5f);

  PhPointCloud own = PhSensorOps::scanToPointCloud(scan, PhSensorAxes::Optical);
  ASSERT_TRUE(own.readPosition(1, p));
  EXPECT_NEAR(p.y(), 1.0f, 1e-5f); // the scanner's own y is left
}

TEST(PhSensorOps, ColorizedDepthIsWarmNearAndClearWhereEmpty) {
  PhImage depth(3, 1, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth.data());
  values[0] = 0.5f;
  values[1] = 3.0f; // not the far end: the fitted map is purple there
  values[2] = 0.0f;
  auto image = PhSensorOps::colorizeDepth(depth, 0.5f, 4.0f);
  ASSERT_TRUE(image);
  EXPECT_EQ(image->format(), PhPixelFormat::RGBA8);
  const uint8_t *px = image->data();
  EXPECT_GT(px[0], px[2]);     // near: red over blue
  EXPECT_GT(px[4 + 2], px[4]); // far: blue over red
  EXPECT_EQ(px[8 + 3], 0);     // no reading: transparent
}

TEST(PhTensorOps, FloatImagesPassTheirValuesThrough) {
  PhImage depth(2, 1, PhPixelFormat::R32F);
  reinterpret_cast<float *>(depth.data())[0] = 1.25f;
  reinterpret_cast<float *>(depth.data())[1] = 3.5f;
  PhTensorOps::ImageToTensorParams params;
  params.channels = 1;
  auto tensor = PhTensorOps::imageToTensor(depth, params);
  ASSERT_TRUE(tensor);
  ASSERT_EQ(tensor->elementCount(), 2);
  EXPECT_FLOAT_EQ(tensor->floatData()[0], 1.25f);
  EXPECT_FLOAT_EQ(tensor->floatData()[1], 3.5f);
}

// ── Nodes ────────────────────────────────────────────────────────────────

TEST(PhSensorNode, KeepsItsDeviceStreamingWhileLoaded) {
  auto device = std::make_shared<TestDevice>();
  PhCameraSensorNode node;
  node.setDevice(asDevice(device));
  node.load();
  EXPECT_TRUE(device->isStreaming());
  node.unload();
  EXPECT_FALSE(device->isStreaming());
}

TEST(PhSensorNode, OffersTheDevicesSensorsOfItsType) {
  auto device = std::make_shared<TestDevice>();
  PhCameraSensorNode node;
  node.setDevice(asDevice(device));
  EXPECT_EQ(node.getSensorListStr(), "Color\nInfrared 1");

  // Declared once on the base and inherited by every sensor node.
  PhPropertyInfo *prop = nullptr;
  PhTypeChain::walk("CameraSensorNode", [&](PhTypeInfo *type) {
    prop = type->getProperty("sensor");
    return prop != nullptr;
  });
  ASSERT_NE(prop, nullptr);
  EXPECT_EQ(prop->getMetadata("options_method").toString(), "getSensorListStr");
}

TEST(PhSensorNode, JoiningARunningDeviceStartsFromItsNewestSample) {
  auto device = std::make_shared<TestDevice>();
  for (int i = 0; i < 5; ++i) {
    PhImuFrame frame;
    frame.accel = PhVector3f(static_cast<float>(i), 0.0f, 0.0f);
    frame.hasAccel = true;
    device->imu->publish(frame);
  }
  // Someone else's past is not news to a node that just arrived.
  PhImuSensorNode node;
  node.setDevice(asDevice(device));
  node.process();
  auto outs = node.getOutputs();
  EXPECT_DOUBLE_EQ(outs[2]->value().toReal(), 1.0);
  EXPECT_FLOAT_EQ(outs[0]->value().getAs<PhVector3f>()->x(), 4.0f);
}

TEST(PhCameraSensorNode, ShowsTheNamedCameraAndFiresOncePerFrame) {
  auto device = std::make_shared<TestDevice>();
  PhCameraSensorNode node;
  node.setDevice(asDevice(device));
  auto outs = node.getOutputs();
  ASSERT_EQ(outs.size(), 3u);

  node.process();
  EXPECT_EQ(outs[0]->value().getAs<PhImage>(), nullptr); // nothing yet
  // Fires are counted by revision: trigger() numbers pulses with one counter
  // for all of a node's outputs, so the value is not a count.
  const uint64_t before = outs[2]->revision();

  device->publishColor();
  node.process();
  auto image = outs[0]->value().getAs<PhImage>();
  ASSERT_TRUE(image);
  EXPECT_EQ(image->format(), PhPixelFormat::RGB8);
  EXPECT_GT(outs[1]->value().toReal(), 0.0);
  EXPECT_EQ(outs[2]->revision(), before + 1);

  node.process(); // same frame: no second pulse
  EXPECT_EQ(outs[2]->revision(), before + 1);

  node.setSensor("Infrared 1"); // has published nothing
  node.process();
  EXPECT_EQ(outs[2]->revision(), before + 1);
}

TEST(PhDepthSensorNode, FeedsDepthToPointCloud) {
  auto device = std::make_shared<TestDevice>();
  PhDepthSensorNode source;
  source.setDevice(asDevice(device));
  device->publishDepth(2.0f, /*withColor=*/true);
  source.process();

  auto outs = source.getOutputs();
  ASSERT_EQ(outs.size(), 5u);
  auto frame = outs[0]->value().getAs<PhDepthFrame>();
  ASSERT_TRUE(frame);
  auto depth = outs[1]->value().getAs<PhImage>();
  ASSERT_TRUE(depth);
  EXPECT_EQ(depth->format(), PhPixelFormat::R32F);
  EXPECT_TRUE(outs[2]->value().getAs<PhImage>()); // registered colour

  PhDepthToPointCloudNode toCloud;
  toCloud.setStride(1);
  toCloud.getInputs()[0]->setValue(outs[0]->value());
  toCloud.process();
  auto cloud = toCloud.getOutputs()[0]->value().getAs<PhPointCloud>();
  ASSERT_TRUE(cloud);
  EXPECT_EQ(cloud->getPointCount(), 7u);
  EXPECT_DOUBLE_EQ(toCloud.getOutputs()[1]->value().toReal(), 7.0);
}

TEST(PhImuSensorNode, SeesEverySampleSinceTheLastStep) {
  auto device = std::make_shared<TestDevice>();
  PhImuSensorNode node;
  node.setDevice(asDevice(device));
  // The node has looked once already, as a running graph has: what arrives
  // from here on is "since the last step".
  node.process();

  // A device that reports the two halves as separate samples.
  PhImuFrame accel;
  accel.accel = PhVector3f(0.0f, -9.8f, 0.0f);
  accel.hasAccel = true;
  device->imu->publish(accel);
  PhImuFrame gyro;
  gyro.gyro = PhVector3f(0.0f, 0.0f, 0.5f);
  gyro.hasGyro = true;
  device->imu->publish(gyro);

  node.process();
  auto outs = node.getOutputs();
  ASSERT_EQ(outs.size(), 5u);
  auto a = outs[0]->value().getAs<PhVector3f>();
  auto g = outs[1]->value().getAs<PhVector3f>();
  ASSERT_TRUE(a);
  ASSERT_TRUE(g);
  EXPECT_FLOAT_EQ(a->y(), -9.8f); // not lost behind the gyro sample
  EXPECT_FLOAT_EQ(g->z(), 0.5f);
  EXPECT_DOUBLE_EQ(outs[2]->value().toReal(), 2.0);

  node.process();
  EXPECT_DOUBLE_EQ(outs[2]->value().toReal(), 0.0);
}

TEST(PhRangeSensorNode, SaysWhenTheBeamFoundNothing) {
  auto device = std::make_shared<TestDevice>();
  PhRangeSensorNode node;
  node.setDevice(asDevice(device));
  auto outs = node.getOutputs();

  PhRangeFrame hit;
  hit.range = 0.8f;
  hit.minRange = 0.05f;
  hit.maxRange = 4.0f;
  device->range->publish(hit);
  node.process();
  EXPECT_NEAR(outs[0]->value().toReal(), 0.8, 1e-6);
  EXPECT_TRUE(outs[1]->value().toBool());

  PhRangeFrame miss = hit;
  miss.range = 0.0f;
  device->range->publish(miss);
  node.process();
  EXPECT_FALSE(outs[1]->value().toBool());
}

TEST(PhLaserScanSensorNode, PutsTheScanOutAsTensorAndPoints) {
  auto device = std::make_shared<TestDevice>();
  PhLaserScanSensorNode node;
  node.setDevice(asDevice(device));

  PhLaserScanFrame scan;
  scan.angleIncrement = 0.1f;
  scan.ranges = {1.0f, 2.0f, 3.0f};
  device->lidar->publish(scan);
  node.process();

  auto outs = node.getOutputs();
  auto ranges = outs[1]->value().getAs<PhTensor>();
  ASSERT_TRUE(ranges);
  EXPECT_EQ(ranges->elementCount(), 3);
  auto cloud = outs[2]->value().getAs<PhPointCloud>();
  ASSERT_TRUE(cloud);
  EXPECT_EQ(cloud->getPointCount(), 3u);
}

TEST(PhDepthColorizeNode, ProducesAViewableImage) {
  auto depth = std::make_shared<PhImage>(2, 2, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth->data());
  for (int i = 0; i < 4; ++i)
    values[i] = 1.0f + i;

  PhDepthColorizeNode node;
  node.getInputs()[0]->setValue(PhVariant(depth));
  node.process();
  auto image = node.getOutputs()[0]->value().getAs<PhImage>();
  ASSERT_TRUE(image);
  EXPECT_EQ(image->format(), PhPixelFormat::RGBA8);
}

// ── Sensor video (2D) ────────────────────────────────────────────────────

TEST(PhSensorVideoResource, IsALiveMediaInputOverTheDevice) {
  auto device = std::make_shared<TestDevice>();
  PhSensorVideoResource video;
  video.setDevice(asDevice(device));
  EXPECT_FALSE(video.isPositioned());
  EXPECT_EQ(video.getSensorListStr(), "Color\nInfrared 1\nDepth");

  EXPECT_EQ(video.openSource(), nullptr); // nothing until in use
  video.enable();
  EXPECT_TRUE(device->isStreaming()); // using the picture uses the device
  auto source = video.openSource();
  ASSERT_TRUE(source);
  EXPECT_TRUE(source->isLive());

  EXPECT_FALSE(source->acquireFrame().isValid());
  device->publishColor();
  PhVideoFrame frame = source->acquireFrame();
  ASSERT_TRUE(frame.isValid());
  EXPECT_EQ(frame.format, PhPixelFormat::RGBA8); // what media sources promise
  EXPECT_EQ(source->frameCount(), 1u);
  source->acquireFrame(); // same sensor frame: not a new one
  EXPECT_EQ(source->frameCount(), 1u);

  // Depth is shown as colour.
  video.setSensor("Depth");
  device->publishDepth(1.0f);
  frame = source->acquireFrame();
  ASSERT_TRUE(frame.isValid());
  EXPECT_EQ(frame.format, PhPixelFormat::RGBA8);
  EXPECT_EQ(frame.width, 4);
  EXPECT_EQ(source->frameCount(), 2u);

  video.disable();
  EXPECT_FALSE(device->isStreaming());
}

// ── Video camera (a video input as a Camera sensor) ──────────────────────

TEST(PhVideoCameraResource, IsACameraOverAVideoInput) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("VideoCameraResource");
  ASSERT_NE(type, nullptr);
  EXPECT_GT(type->getConstructorCount(), 0u); // New Asset offers it

  auto video = std::make_shared<TestVideo>();
  PhVideoCameraResource camera;
  camera.setVideo(std::static_pointer_cast<PhMediaResource>(video));
  auto color = camera.find<PhCameraSensor>("Color");
  ASSERT_TRUE(color);

  camera.enable();
  EXPECT_TRUE(video->active); // using the camera uses the video
  auto pushed = video->capture->push(64, 48);
  ASSERT_TRUE(waitFor([&] { return color->frameCount() >= 1; }));
  EXPECT_TRUE(waitFor([&] { return camera.isStreaming(); }));

  auto frame = color->latest();
  ASSERT_TRUE(frame);
  EXPECT_EQ(frame->image, pushed); // the capture's own pixels, not a copy
  // A 70 degree pinhole, centred in whole-coordinate pixel centres.
  EXPECT_NEAR(frame->intrinsics.fx,
              32.0f / std::tan(35.0f * 3.14159265f / 180.0f), 1e-3f);
  EXPECT_FLOAT_EQ(frame->intrinsics.fy, frame->intrinsics.fx);
  EXPECT_FLOAT_EQ(frame->intrinsics.cx, 31.5f);
  EXPECT_FLOAT_EQ(frame->intrinsics.cy, 23.5f);
  EXPECT_EQ(frame->intrinsics.distortion, PhSensorDistortion::None);

  // Nothing new, nothing published.
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  EXPECT_EQ(color->frameCount(), 1u);

  camera.disable();
  EXPECT_FALSE(video->active);
  EXPECT_FALSE(camera.isStreaming());
}

TEST(PhVideoCameraResource, ACalibrationReplacesTheFieldOfView) {
  auto video = std::make_shared<TestVideo>();
  PhVideoCameraResource camera;
  camera.setVideo(std::static_pointer_cast<PhMediaResource>(video));
  camera.setFx(100.0f);
  camera.setFy(101.0f);
  camera.setCx(30.0f);
  camera.setK1(0.1f);
  camera.setP2(-0.01f);
  auto color = camera.find<PhCameraSensor>();

  camera.enable();
  video->capture->push(64, 48);
  ASSERT_TRUE(waitFor([&] { return color->frameCount() >= 1; }));
  const PhSensorIntrinsics k = color->latest()->intrinsics;
  EXPECT_FLOAT_EQ(k.fx, 100.0f);
  EXPECT_FLOAT_EQ(k.fy, 101.0f);
  EXPECT_FLOAT_EQ(k.cx, 30.0f);
  EXPECT_FLOAT_EQ(k.cy, 23.5f); // not entered: the middle
  EXPECT_EQ(k.distortion, PhSensorDistortion::BrownConrady);
  EXPECT_FLOAT_EQ(k.coeffs[0], 0.1f);
  EXPECT_FLOAT_EQ(k.coeffs[3], -0.01f);
  camera.disable();
}

// A webcam asset switched to another camera swaps its capture; the camera
// device follows it rather than watching the one nobody chose any more.
TEST(PhVideoCameraResource, FollowsTheVideoWhenItSwapsItsCapture) {
  auto video = std::make_shared<TestVideo>();
  PhVideoCameraResource camera;
  camera.setVideo(std::static_pointer_cast<PhMediaResource>(video));
  auto color = camera.find<PhCameraSensor>();
  camera.enable();

  video->capture->push(8, 8);
  ASSERT_TRUE(waitFor([&] { return color->frameCount() >= 1; }));

  video->swapCapture();
  auto pushed = video->capture->push(16, 8);
  ASSERT_TRUE(waitFor([&] { return color->frameCount() >= 2; }));
  EXPECT_EQ(color->latest()->image, pushed);
  EXPECT_EQ(color->latest()->intrinsics.width, 16);

  // And to another asset entirely.
  auto other = std::make_shared<TestVideo>();
  camera.setVideo(std::static_pointer_cast<PhMediaResource>(other));
  EXPECT_FALSE(video->active);
  EXPECT_TRUE(other->active);
  pushed = other->capture->push(4, 4);
  ASSERT_TRUE(waitFor([&] { return color->frameCount() >= 3; }));
  EXPECT_EQ(color->latest()->image, pushed);
  camera.disable();
}

// The point of it: the Camera Sensor node takes a webcam like any camera.
TEST(PhVideoCameraResource, FeedsTheCameraSensorNode) {
  auto video = std::make_shared<TestVideo>();
  auto camera = std::make_shared<PhVideoCameraResource>();
  camera->setVideo(std::static_pointer_cast<PhMediaResource>(video));

  PhCameraSensorNode node;
  node.setDevice(std::static_pointer_cast<PhDeviceResource>(camera));
  node.load();
  EXPECT_TRUE(video->active);
  video->capture->push(8, 4);
  auto color = camera->find<PhCameraSensor>();
  ASSERT_TRUE(waitFor([&] { return color->frameCount() >= 1; }));
  node.process();
  EXPECT_TRUE(node.getOutputs()[0]->value().isValid());
  node.unload();
  EXPECT_FALSE(video->active);
}

// ── Sensor component (3D) ────────────────────────────────────────────────

TEST(PhSensorComponent3d, TurnsEachSensorIntoPoints) {
  auto device = std::make_shared<TestDevice>();
  PhSensorComponent3d component;
  component.setDevice(asDevice(device));
  component.setStride(1);
  component.load();
  EXPECT_TRUE(device->isStreaming());
  EXPECT_TRUE(component.hasLiveContent());

  device->publishDepth(1.0f);
  PhRangeFrame hit;
  hit.range = 0.5f;
  device->range->publish(hit);
  PhLaserScanFrame scan;
  scan.angleIncrement = 0.1f;
  scan.ranges = {1.0f, 2.0f};
  device->lidar->publish(scan);

  component.updateContent();
  EXPECT_EQ(component.getPointCount(), 7u + 1u + 2u);

  // Only the one sensor when one is named.
  component.setSensor("Beam");
  component.updateContent();
  EXPECT_EQ(component.getPointCount(), 1u);
  EXPECT_EQ(component.getSensorListStr(),
            "Color\nInfrared 1\nDepth\nIMU\nBeam\nScanner");

  // A device that changes its sensors is followed.
  component.setSensor("");
  device->dropLidar();
  component.updateContent();
  EXPECT_EQ(component.getPointCount(), 7u + 1u);

  component.unload();
  EXPECT_FALSE(device->isStreaming());
}

// ── Kinds ────────────────────────────────────────────────────────────────

TEST(PhSensorKinds, EachKindAnswersTheViewsThatSuitIt) {
  EXPECT_TRUE(PhCameraSensor("c").hasPicture());
  EXPECT_FALSE(PhCameraSensor("c").hasPoints());
  EXPECT_TRUE(PhDepthSensor("d").hasPicture());
  EXPECT_TRUE(PhDepthSensor("d").hasPoints());
  EXPECT_FALSE(PhImuSensor("i").hasPicture());
  EXPECT_FALSE(PhImuSensor("i").hasPoints());
  EXPECT_TRUE(PhRangeSensor("r").hasPoints());
  EXPECT_TRUE(PhLaserScanSensor("s").hasPoints());
  EXPECT_TRUE(PhPointCloudSensor("p").hasPoints());
  EXPECT_FALSE(PhTagSensor("t").hasPoints());

  PhRangeSensor range("Beam");
  EXPECT_FALSE(range.latestBeam()); // nothing yet
  PhRangeFrame hit;
  hit.range = 0.7f;
  range.publish(hit);
  ASSERT_TRUE(range.latestBeam());
  EXPECT_FLOAT_EQ(*range.latestBeam(), 0.7f);
  EXPECT_FALSE(range.latestIntrinsics()); // a beam has no camera model
}

TEST(PhPointCloudSensorNode, PutsTheCloudOutInSceneAxes) {
  auto device = std::make_shared<AnyDevice>();
  auto points = std::make_shared<PhPointCloudSensor>("Points");
  device->declare({points});
  PhPointCloudSensorNode node;
  node.setDevice(std::static_pointer_cast<PhDeviceResource>(device));
  EXPECT_EQ(node.getSensorListStr(), "Points");

  auto cloud = std::make_shared<PhPointCloud>();
  PhPointCloud::Point ahead, beyond;
  ahead.position = PhVector3f(2.0f, 0.0f, 0.0f);   // 2 m forward
  beyond.position = PhVector3f(50.0f, 0.0f, 0.0f); // past the working range
  cloud->setPoints({ahead, beyond});
  PhPointCloudFrame frame;
  frame.points = cloud;
  frame.maxRange = 10.0f;
  points->publish(frame);
  node.process();

  auto out = node.getOutputs()[1]->value().getAs<PhPointCloud>();
  ASSERT_TRUE(out);
  ASSERT_EQ(out->getPointCount(), 1u);
  PhVector3f p;
  ASSERT_TRUE(out->readPosition(0, p));
  EXPECT_NEAR(p.z(), 2.0f, 1e-5f); // the scanner's forward is the scene's +z
  EXPECT_NEAR(p.x(), 0.0f, 1e-5f);
}

// The point of kinds being open: one the engine has never heard of is shown
// by Sensor Video and the 3D view all the same.
TEST(PhSensorKinds, APluginKindIsShownWithoutTheEngineKnowingIt) {
  auto device = std::make_shared<AnyDevice>();
  auto thermal = std::make_shared<PhSensorOf<TestThermalFrame>>("Thermal");
  auto sonar = std::make_shared<PhSensorOf<TestSonarFrame>>("Sonar");
  device->declare({thermal, sonar});
  EXPECT_EQ(device->getSensorNames()[0], "Thermal/Thermal");
  EXPECT_EQ(device->find<PhSensorOf<TestSonarFrame>>(), sonar);
  EXPECT_EQ(device->find<PhCameraSensor>(), nullptr);

  PhSensorVideoResource video;
  video.setDevice(std::static_pointer_cast<PhDeviceResource>(device));
  EXPECT_EQ(video.getSensorListStr(), "Thermal"); // the sonar has no picture
  video.enable();
  auto source = video.openSource();
  ASSERT_TRUE(source);
  TestThermalFrame heat;
  auto image = std::make_shared<PhImage>(3, 2, PhPixelFormat::RGBA8);
  image->fill(200, 40, 0, 255);
  heat.image = image;
  thermal->publish(heat);
  PhVideoFrame frame = source->acquireFrame();
  ASSERT_TRUE(frame.isValid());
  EXPECT_EQ(frame.width, 3);
  video.disable();

  PhSensorComponent3d component;
  component.setDevice(std::static_pointer_cast<PhDeviceResource>(device));
  component.load();
  TestSonarFrame ping;
  ping.echoes = {1.0f, 2.5f};
  sonar->publish(ping);
  component.updateContent();
  EXPECT_EQ(component.getPointCount(), 2u);
  component.unload();
}