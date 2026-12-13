#include <core/PhImage.hpp>
#include <core/PhTensor.hpp>
#include <core/PhTensorOps.hpp>
#include <device/depthcamera/PhDepthCamera.hpp>
#include <device/range/PhRange.hpp>
#include <device/sensor/PhSensors.hpp>
#include <media/PhMediaPlayback.hpp>
#include <media/PhMediaService.hpp>
#include <media/PhMediaSource.hpp>
#include <media/PhSensorPictureSource.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeChain.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/device/PhDeviceResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <resource/device/PhWebCameraResource.hpp>
#include <scene/3d/components/PhSensorComponent3d.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/cv/PhDepthColorizeNode.hpp>
#include <scene/graph/nodes/cv/PhDepthToPointCloudNode.hpp>
#include <scene/graph/nodes/device/PhSensorNodes.hpp>
#include <scene/graph/nodes/image/PhVideoFrameNode.hpp>
#include <video/PhVideoFrame.hpp>

#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

// What a plugin writes: a device resource that declares its sensors and
// publishes into them. Driven by hand here, so every sample is known.
class TestDevice : public PhSensorSourceResource {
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
    frame.intrinsics = PhCameraIntrinsics::fromFovY(4, 2, 1.0f);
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

std::shared_ptr<PhSensorSourceResource>
asDevice(const std::shared_ptr<TestDevice> &device) {
  return device;
}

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
class AnyDevice : public PhSensorSourceResource {
public:
  void declare(std::vector<std::shared_ptr<PhSensor>> sensors) {
    setSensors(std::move(sensors));
  }
};

// A resource that is neither media nor a device.
class PhSensorTestResource : public PhResource {};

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

// What a log writes: each sample as named values, each once.
TEST(PhSensor, GivesItsSamplesAsFieldsOnce) {
  PhImuSensor imu("IMU", 4);
  EXPECT_TRUE(imu.hasFields());
  for (int i = 0; i < 3; ++i) {
    PhImuFrame frame;
    frame.accel = PhVector3f(static_cast<float>(i), 0.0f, 9.8f);
    frame.hasAccel = true;
    imu.publish(frame);
  }
  uint64_t count = 0;
  const auto rows = imu.fieldsSince(count);
  ASSERT_EQ(rows.size(), 3u);
  EXPECT_EQ(count, 3u);
  EXPECT_NE(rows[2].timeNs, 0);
  // No gyro in the sample: no gyro fields.
  ASSERT_EQ(rows[2].fields.size(), 3u);
  EXPECT_EQ(rows[2].fields[0].name, "accelx");
  EXPECT_EQ(std::get<double>(rows[2].fields[0].value), 2.0);
  EXPECT_TRUE(imu.fieldsSince(count).empty());

  PhRangeSensor beam("Beam");
  PhRangeFrame range;
  range.range = 1.5f;
  beam.publish(range);
  uint64_t beamCount = 0;
  const auto beamRows = beam.fieldsSince(beamCount);
  ASSERT_EQ(beamRows.size(), 1u);
  EXPECT_EQ(beamRows[0].fields[0].name, "range");

  // A picture has no fields.
  PhCameraSensor camera("Color");
  EXPECT_FALSE(camera.hasFields());
}

TEST(PhSensor, CastsByKindNotByModule) {
  std::shared_ptr<PhSensor> sensor = std::make_shared<PhDepthSensor>("Depth");
  EXPECT_TRUE(phSensorCast<PhDepthSensor>(sensor));
  EXPECT_FALSE(phSensorCast<PhCameraSensor>(sensor));
}

TEST(PhSensorSourceResource, FindsSensorsByTypeAndName) {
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

TEST(PhSensorSourceResource, StreamsWhileAnythingUsesIt) {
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

TEST(PhSensorSourceResource, BaseTypeIsNotCreatable) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("SensorSourceResource");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->getConstructorCount(), 0u);
}

// ── Conversions ──────────────────────────────────────────────────────────

// A time-of-flight camera's depth image is not rectified: its points have to
// come out where deproject says, in either set of axes.
TEST(PhDepthOps, AnUnrectifiedDepthImageDeprojectsThroughItsLens) {
  PhImage depth(16, 12, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth.data());
  for (int i = 0; i < 16 * 12; ++i)
    values[i] = 2.0f;

  PhCameraIntrinsics k;
  k.width = 16;
  k.height = 12;
  k.fx = k.fy = 10.0f;
  k.cx = 7.5f;
  k.cy = 5.5f;
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {-0.2f, 0.05f, 0.001f, -0.001f, 0.0f, 0.1f, 0.0f, 0.0f};

  PhDepthOps::PointCloudParams params;
  params.axes = PhSensorAxes::Optical;
  const PhPointCloud optical =
      PhDepthOps::depthToPointCloud(depth, k, nullptr, params);
  ASSERT_EQ(optical.getPointCount(), 16u * 12u);
  const int index = 3 * 16 + 2; // pixel (2, 3)
  PhVector3f point;
  ASSERT_TRUE(optical.readPosition(index, point));
  const PhVector3f expected = k.deproject(2.0f, 3.0f, 2.0f);
  EXPECT_NEAR(point.x(), expected.x(), 1e-5f);
  EXPECT_NEAR(point.y(), expected.y(), 1e-5f);

  params.axes = PhSensorAxes::Scene;
  const PhPointCloud scene =
      PhDepthOps::depthToPointCloud(depth, k, nullptr, params);
  ASSERT_TRUE(scene.readPosition(index, point));
  EXPECT_NEAR(point.x(), expected.x(), 1e-5f);
  EXPECT_NEAR(point.y(), -expected.y(), 1e-5f);
}

TEST(PhDepthOps, DepthDeprojectsIntoTheChosenAxes) {
  PhImage depth(4, 4, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth.data());
  for (int i = 0; i < 16; ++i)
    values[i] = 1.0f;
  values[0] = 0.0f;  // no reading
  values[15] = 9.0f; // beyond the cut below

  PhCameraIntrinsics k;
  k.width = 4;
  k.height = 4;
  k.fx = k.fy = 2.0f;
  k.cx = k.cy = 2.0f;

  PhDepthOps::PointCloudParams params;
  params.maxDepth = 5.0f;
  params.axes = PhSensorAxes::Optical;
  PhPointCloud optical =
      PhDepthOps::depthToPointCloud(depth, k, nullptr, params);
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
  PhPointCloud scene = PhDepthOps::depthToPointCloud(depth, k, nullptr, params);
  ASSERT_TRUE(scene.readPosition(0, p));
  EXPECT_FLOAT_EQ(p.x(), -0.5f);
  EXPECT_FLOAT_EQ(p.y(), 1.0f);
  EXPECT_FLOAT_EQ(p.z(), 1.0f);
  EXPECT_TRUE(scene.getSensorToLocal() == phSensorOpticalToScene());

  params.stride = 2;
  EXPECT_EQ(
      PhDepthOps::depthToPointCloud(depth, k, nullptr, params).getPointCount(),
      3u); // (0,0) has no reading
}

TEST(PhDepthOps, RegisteredColourColoursTheCloud) {
  TestDevice device;
  device.publishDepth(1.0f, /*withColor=*/true);
  PhPointCloud cloud = PhDepthOps::depthToPointCloud(*device.depth->latest());
  ASSERT_EQ(cloud.getPointCount(), 7u);
  PhColor c;
  ASSERT_TRUE(cloud.readColor(0, c));
  EXPECT_FLOAT_EQ(c.r, 1.0f);
  EXPECT_FLOAT_EQ(c.g, 0.0f);
  EXPECT_NE(cloud.getTimestampNs(), 0u);
}

TEST(PhRangeOps, ScanLiesOnTheFloorInSceneAxes) {
  PhLaserScanFrame scan;
  scan.angleMin = 0.0f;
  scan.angleIncrement = 3.14159265f / 2.0f;
  scan.ranges = {2.0f, 1.0f, 0.0f}; // forward, left, no return
  scan.maxRange = 10.0f;

  PhPointCloud cloud = PhRangeOps::scanToPointCloud(scan);
  ASSERT_EQ(cloud.getPointCount(), 2u);
  PhVector3f p;
  ASSERT_TRUE(cloud.readPosition(0, p));
  EXPECT_NEAR(p.x(), 0.0f, 1e-5f);
  EXPECT_NEAR(p.y(), 0.0f, 1e-5f);
  EXPECT_NEAR(p.z(), 2.0f, 1e-5f); // forward is +z
  ASSERT_TRUE(cloud.readPosition(1, p));
  EXPECT_NEAR(p.x(), -1.0f, 1e-5f); // left is -x
  EXPECT_NEAR(p.z(), 0.0f, 1e-5f);

  PhPointCloud own = PhRangeOps::scanToPointCloud(scan, PhSensorAxes::Optical);
  ASSERT_TRUE(own.readPosition(1, p));
  EXPECT_NEAR(p.y(), 1.0f, 1e-5f); // the scanner's own y is left
}

TEST(PhDepthOps, ColorizedDepthIsWarmNearAndClearWhereEmpty) {
  PhImage depth(3, 1, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth.data());
  values[0] = 0.5f;
  values[1] = 3.0f; // not the far end: the fitted map is purple there
  values[2] = 0.0f;
  auto image = PhDepthOps::colorizeDepth(depth, 0.5f, 4.0f);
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
  node.sceneLoad();
  EXPECT_TRUE(device->isStreaming());
  node.sceneUnload();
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
  ASSERT_EQ(outs.size(), 4u);

  node.process();
  EXPECT_EQ(outs[0]->value().getAs<PhImage>(), nullptr); // nothing yet
  EXPECT_EQ(outs[3]->value().getAs<PhCameraFrame>(), nullptr);
  // Fires are counted by revision: trigger() numbers pulses with one counter
  // for all of a node's outputs, so the value is not a count.
  const uint64_t before = outs[2]->revision();

  device->publishColor();
  node.process();
  auto image = outs[0]->value().getAs<PhImage>();
  ASSERT_TRUE(image);
  EXPECT_EQ(image->format(), PhPixelFormat::RGB8);
  EXPECT_GT(outs[1]->value().toReal(), 0.0);
  // The whole sample, for nodes that need its intrinsics (Pixel To Plane)
  auto frame = outs[3]->value().getAs<PhCameraFrame>();
  ASSERT_TRUE(frame);
  EXPECT_EQ(frame->image, image);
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

// ── A device's picture (what a Media Player shows) ───────────────────────

TEST(PhSensorPictureSource, ShowsTheNamedSensorAsRGBA) {
  auto device = std::make_shared<TestDevice>();
  EXPECT_EQ(PhSensorPictureSource::pictureSensorList(*device),
            "Color\nInfrared 1\nDepth");

  PhSensorPictureSource source(asDevice(device), ""); // the first: Color
  EXPECT_TRUE(source.isLive());
  EXPECT_FALSE(source.acquireFrame().isValid());
  device->publishColor();
  PhVideoFrame frame = source.acquireFrame();
  ASSERT_TRUE(frame.isValid());
  EXPECT_EQ(frame.format, PhPixelFormat::RGBA8); // what media sources promise
  EXPECT_EQ(source.frameCount(), 1u);
  source.acquireFrame(); // same sensor frame: not a new one
  EXPECT_EQ(source.frameCount(), 1u);

  // Depth is shown as colour.
  PhSensorPictureSource depth(asDevice(device), "Depth");
  device->publishDepth(1.0f);
  frame = depth.acquireFrame();
  ASSERT_TRUE(frame.isValid());
  EXPECT_EQ(frame.format, PhPixelFormat::RGBA8);
  EXPECT_EQ(frame.width, 4);
}

// A stream that hands over 2x2 frames, as a capture card's would.
class TestFeed : public PhMediaSource {
public:
  bool open() override { return true; }
  void close() override {}
  bool isOpen() const override { return true; }
  uint64_t frameCount() const override { return count; }
  PhVideoFrame acquireFrame() override { return latest; }
  void push() {
    auto image = std::make_shared<PhImage>(2, 2, PhPixelFormat::RGBA8);
    std::fill_n(image->data(), image->totalBytes(), uint8_t{200});
    latest = phVideoFrameFromImage(image);
    latest.sequence = ++count;
  }
  PhVideoFrame latest;
  uint64_t count = 0;
};

// A stream or a capture card: a device whose picture comes as a media source,
// with no picture sensor.
class TestInput : public PhDeviceResource {
public:
  std::shared_ptr<TestFeed> feed = std::make_shared<TestFeed>();
  TestInput() {
    setServices({std::make_shared<PhMediaService>([feed = feed] {
      return std::static_pointer_cast<PhMediaSource>(feed);
    })});
  }
};

TEST(PhMediaPlayback, TakesADevicesMediaServiceBeforeItsSensors) {
  auto input = std::make_shared<TestInput>();
  PhMediaPlayback playback;
  ASSERT_TRUE(playback.setSource(std::static_pointer_cast<PhResource>(input)));
  // Read through its service, so there is no sensor to choose.
  EXPECT_FALSE(playback.isDeviceSource());
  EXPECT_TRUE(playback.sensorChoices().empty());
  EXPECT_FALSE(playback.isPositioned());
  playback.setActive(true);
  input->feed->push();
  const PhVideoFrame frame = playback.acquire();
  ASSERT_TRUE(frame.isValid());
  EXPECT_EQ(frame.width, 2);
  EXPECT_EQ(playback.transport(), nullptr);
  playback.setActive(false);
}

// The Video Frame node takes what a Media Player takes: a device's picture
// sensor and a stream's media service as well as a movie.
TEST(PhVideoFrameNode, PutsADevicesPictureIntoTheGraph) {
  auto device = std::make_shared<TestDevice>();
  auto input = std::make_shared<TestInput>();
  PhGraphScene scene;
  auto *video = static_cast<PhVideoFrameNode *>(
      scene.addNode(std::make_shared<PhVideoFrameNode>()));
  const auto shown = [&] {
    auto image = video->getOutputs()[0]->value().getAs<PhImage>();
    return image ? image->width() : 0;
  };

  video->setSource(
      PhRef<PhResource>(std::static_pointer_cast<PhResource>(device)));
  EXPECT_TRUE(video->hasDeviceSource());
  scene.load();
  device->publishColor();
  scene.process();
  EXPECT_EQ(shown(), 4);

  video->setSource(
      PhRef<PhResource>(std::static_pointer_cast<PhResource>(input)));
  EXPECT_FALSE(video->hasDeviceSource());
  input->feed->push();
  scene.process();
  EXPECT_EQ(shown(), 2);
  // Live: nothing for the transport ports to drive.
  EXPECT_EQ(video->transport(), nullptr);
  scene.unload();
}

TEST(PhMediaPlayback, TakesADeviceAsItsSource) {
  auto device = std::make_shared<TestDevice>();
  PhMediaPlayback playback;
  ASSERT_TRUE(playback.setSource(std::static_pointer_cast<PhResource>(device)));
  EXPECT_TRUE(playback.isDeviceSource());
  EXPECT_FALSE(playback.isPositioned());
  EXPECT_EQ(playback.sensorChoices(), "Color\nInfrared 1\nDepth");

  playback.setActive(true);
  EXPECT_TRUE(device->isStreaming()); // showing the picture uses the device
  device->publishColor();
  PhVideoFrame frame = playback.acquire();
  ASSERT_TRUE(frame.isValid());
  EXPECT_EQ(frame.width, 4);
  const uint64_t colourCount = playback.frameCount();
  EXPECT_NE(colourCount, 0u);
  EXPECT_EQ(playback.transport(), nullptr); // live: nothing to position

  // Another sensor counts its frames from its own start, and its first is
  // still new to whoever showed the last of the colour ones.
  ASSERT_TRUE(playback.setSensor("Depth"));
  device->publishDepth(1.0f);
  frame = playback.acquire();
  ASSERT_TRUE(frame.isValid());
  EXPECT_EQ(frame.format, PhPixelFormat::RGBA8);
  EXPECT_NE(playback.frameCount(), colourCount);

  playback.setActive(false);
  EXPECT_FALSE(device->isStreaming());
}

TEST(PhMediaPlayback, ASourceIsMediaOrADeviceWithAPicture) {
  EXPECT_TRUE(PhMediaPlayback::isSourceType("MovieResource"));
  EXPECT_TRUE(PhMediaPlayback::isSourceType("WebCameraResource"));
  // Devices that measure nothing to look at are not offered.
  EXPECT_FALSE(PhMediaPlayback::isSourceType("GamepadResource"));
  EXPECT_FALSE(PhMediaPlayback::isSourceType("SensorSourceResource"));
  EXPECT_FALSE(PhMediaPlayback::isSourceType("ImageTextureResource"));

  // Anything else set as the source is no source.
  PhMediaPlayback playback;
  EXPECT_FALSE(playback.setSource(std::static_pointer_cast<PhResource>(
      std::make_shared<PhSensorTestResource>())));
  EXPECT_FALSE(playback.getSource());
}

// ── Webcam ───────────────────────────────────────────────────────────────

TEST(PhWebCameraResource, IsACameraDevice) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("WebCameraResource");
  ASSERT_NE(type, nullptr);
  EXPECT_GT(type->getConstructorCount(), 0u); // New Asset offers it
  EXPECT_TRUE(
      PhTypeChain::derivesFrom("WebCameraResource", "SensorSourceResource"));

  PhWebCameraResource webcam;
  ASSERT_TRUE(webcam.find<PhCameraSensor>("Color"));
  // A 70 degree pinhole, centred in whole-coordinate pixel centres.
  const PhCameraIntrinsics k = webcam.intrinsicsFor(64, 48);
  EXPECT_NEAR(k.fx, 32.0f / std::tan(35.0f * 3.14159265f / 180.0f), 1e-3f);
  EXPECT_FLOAT_EQ(k.fy, k.fx);
  EXPECT_FLOAT_EQ(k.cx, 31.5f);
  EXPECT_FLOAT_EQ(k.cy, 23.5f);
  EXPECT_EQ(k.distortion, PhLensDistortion::None);
}

TEST(PhWebCameraResource, ACalibrationReplacesTheFieldOfView) {
  PhWebCameraResource webcam;
  webcam.setFx(100.0f);
  webcam.setFy(101.0f);
  webcam.setCx(30.0f);
  webcam.setK1(0.1f);
  webcam.setP2(-0.01f);
  const PhCameraIntrinsics k = webcam.intrinsicsFor(64, 48);
  EXPECT_FLOAT_EQ(k.fx, 100.0f);
  EXPECT_FLOAT_EQ(k.fy, 101.0f);
  EXPECT_FLOAT_EQ(k.cx, 30.0f);
  EXPECT_FLOAT_EQ(k.cy, 23.5f); // not entered: the middle
  EXPECT_EQ(k.distortion, PhLensDistortion::BrownConrady);
  EXPECT_FLOAT_EQ(k.coeffs[0], 0.1f);
  EXPECT_FLOAT_EQ(k.coeffs[3], -0.01f);
}

// A camera named and not there is waited for, never stood in for by another:
// a robot's wrist camera unplugged must not become the laptop's.
TEST(PhWebCameraResource, ACameraThatIsNotThereIsWaitedFor) {
  PhWebCameraResource webcam;
  webcam.setDeviceName("No Such Camera 4b1d");
  webcam.enable();
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (std::chrono::steady_clock::now() < end &&
         webcam.getStatus().message.find("not plugged in") == std::string::npos)
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  EXPECT_EQ(webcam.getStatus().severity, PhSeverity::Warning);
  EXPECT_NE(webcam.getStatus().message.find("not plugged in"),
            std::string::npos)
      << webcam.getStatus().message;
  EXPECT_FALSE(webcam.isStreaming());
  EXPECT_FALSE(webcam.find<PhCameraSensor>("Color")->latest())
      << "no other camera's frames";
  webcam.disable();
}

// ── Sensor component (3D) ────────────────────────────────────────────────

TEST(PhSensorComponent3d, TurnsEachSensorIntoPoints) {
  auto device = std::make_shared<TestDevice>();
  PhSensorComponent3d component;
  component.setDevice(asDevice(device));
  component.setStride(1);
  component.sceneLoad();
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

  component.sceneUpdateContent();
  EXPECT_EQ(component.getPointCount(), 7u + 1u + 2u);

  // Only the one sensor when one is named.
  component.setSensor("Beam");
  component.sceneUpdateContent();
  EXPECT_EQ(component.getPointCount(), 1u);
  EXPECT_EQ(component.getSensorListStr(),
            "Color\nInfrared 1\nDepth\nIMU\nBeam\nScanner");

  // A device that changes its sensors is followed.
  component.setSensor("");
  device->dropLidar();
  component.sceneUpdateContent();
  EXPECT_EQ(component.getPointCount(), 7u + 1u);

  component.sceneUnload();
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
  node.setDevice(std::static_pointer_cast<PhSensorSourceResource>(device));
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
// by a Media Player and the 3D view all the same.
TEST(PhSensorKinds, APluginKindIsShownWithoutTheEngineKnowingIt) {
  auto device = std::make_shared<AnyDevice>();
  auto thermal = std::make_shared<PhSensorOf<TestThermalFrame>>("Thermal");
  auto sonar = std::make_shared<PhSensorOf<TestSonarFrame>>("Sonar");
  device->declare({thermal, sonar});
  EXPECT_EQ(device->getSensorNames()[0], "Thermal/Thermal");
  EXPECT_EQ(device->find<PhSensorOf<TestSonarFrame>>(), sonar);
  EXPECT_EQ(device->find<PhCameraSensor>(), nullptr);

  // The sonar has no picture.
  EXPECT_EQ(PhSensorPictureSource::pictureSensorList(*device), "Thermal");
  PhSensorPictureSource source(device, "");
  TestThermalFrame heat;
  auto image = std::make_shared<PhImage>(3, 2, PhPixelFormat::RGBA8);
  image->fill(200, 40, 0, 255);
  heat.image = image;
  thermal->publish(heat);
  PhVideoFrame frame = source.acquireFrame();
  ASSERT_TRUE(frame.isValid());
  EXPECT_EQ(frame.width, 3);

  PhSensorComponent3d component;
  component.setDevice(std::static_pointer_cast<PhSensorSourceResource>(device));
  component.sceneLoad();
  TestSonarFrame ping;
  ping.echoes = {1.0f, 2.5f};
  sonar->publish(ping);
  component.sceneUpdateContent();
  EXPECT_EQ(component.getPointCount(), 2u);
  component.sceneUnload();
}