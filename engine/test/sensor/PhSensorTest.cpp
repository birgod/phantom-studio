#include <PhDepthColorizeNode.hpp>
#include <PhGraphPort.hpp>
#include <PhImage.hpp>
#include <PhMockSensorProvider.hpp>
#include <PhPropertyInfo.hpp>
#include <PhSensor.hpp>
#include <PhSensorOps.hpp>
#include <PhSensorPointCloudNode.hpp>
#include <PhSensorServer.hpp>
#include <PhSensorSourceNode.hpp>
#include <PhSensorStreamNode.hpp>
#include <PhTensor.hpp>
#include <PhTensorOps.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <atomic>
#include <chrono>
#include <cmath>
#include <gtest/gtest.h>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace {

const std::string kDepthCamera =
    PhMockSensorProvider::qualifiedId(PhMockSensorProvider::kDepthCamera);
const std::string kRangefinder =
    PhMockSensorProvider::qualifiedId(PhMockSensorProvider::kRangefinder);
const std::string kLidar =
    PhMockSensorProvider::qualifiedId(PhMockSensorProvider::kLidar);

// Devices run on their own threads, so every observation here is eventual.
template <typename Predicate>
bool waitFor(Predicate predicate,
             std::chrono::milliseconds timeout = std::chrono::seconds(3)) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (predicate())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return predicate();
}

PhSensorConfig streams(std::initializer_list<PhSensorStreamKind> kinds) {
  PhSensorConfig config;
  for (PhSensorStreamKind kind : kinds) {
    PhSensorStreamRequest request;
    request.kind = kind;
    config.streams.push_back(request);
  }
  return config;
}

// The mock provider PhSensorServer registers for itself, replaced by one the
// test holds, so it can reach the simulation hooks.
PhMockSensorProvider &installMock(PhSensorServer &server) {
  auto provider = std::make_shared<PhMockSensorProvider>();
  PhMockSensorProvider &mock = *provider;
  server.registerProvider(provider); // replaces the built-in one by name
  return mock;
}

float depthAt(const PhImage &depth, int x, int y) {
  return reinterpret_cast<const float *>(
      depth.data())[static_cast<size_t>(y) * depth.width() + x];
}

} // namespace

// ── Server ───────────────────────────────────────────────────────────────

TEST(PhSensorServer, RegistersMockProviderAndListsQualifiedDevices) {
  PhSensorServer server;
  ASSERT_TRUE(server.initialize());
  EXPECT_TRUE(server.hasProvider(PhMockSensorProvider::kName));

  const auto devices = server.listDevices();
  ASSERT_EQ(devices.size(), 3u);
  bool sawCamera = false;
  for (const auto &device : devices) {
    EXPECT_EQ(device.provider, PhMockSensorProvider::kName);
    EXPECT_FALSE(device.name.empty());
    EXPECT_FALSE(device.streams.empty());
    if (device.id == kDepthCamera)
      sawCamera = true;
  }
  EXPECT_TRUE(sawCamera);
  EXPECT_EQ(server.getDeviceIds().size(), devices.size());
  server.finalize();
}

TEST(PhSensorServer, UnknownDeviceIdOpensNothing) {
  PhSensorServer server;
  ASSERT_TRUE(server.initialize());
  const PhSensorConfig config = streams({PhSensorStreamKind::Depth});
  EXPECT_EQ(server.subscribe("nosuch:device", config), 0u);
  EXPECT_EQ(server.subscribe("unqualified", config), 0u);
  EXPECT_EQ(server.subscribe("mock:nosuch", config), 0u);
  server.finalize();
}

TEST(PhSensorServer, DeliversDepthInMetresWithIntrinsics) {
  PhSensorServer server;
  ASSERT_TRUE(server.initialize());

  std::mutex mutex;
  PhSensorServer::FrameSetPtr seen;
  std::atomic<int> count{0};
  const auto subscription = server.subscribe(
      kDepthCamera,
      streams({PhSensorStreamKind::Depth, PhSensorStreamKind::Color}),
      [&](const PhSensorServer::FrameSetPtr &frames) {
        std::lock_guard<std::mutex> lock(mutex);
        seen = frames;
        ++count;
      });
  ASSERT_NE(subscription, 0u);
  ASSERT_TRUE(waitFor([&] { return count.load() >= 2; }));

  PhSensorServer::FrameSetPtr frames;
  {
    std::lock_guard<std::mutex> lock(mutex);
    frames = seen;
  }
  ASSERT_TRUE(frames);
  EXPECT_EQ(frames->deviceId, kDepthCamera);
  EXPECT_GE(frames->sequence, 2u);
  EXPECT_NE(frames->hostTimeNs, 0);

  const PhSensorFrame *depth = frames->find(PhSensorStreamKind::Depth);
  ASSERT_NE(depth, nullptr);
  ASSERT_TRUE(depth->image);
  EXPECT_EQ(depth->image->format(), PhPixelFormat::R32F);
  EXPECT_EQ(depth->image->width(), PhMockSensorProvider::kDefaultWidth);
  EXPECT_TRUE(depth->intrinsics.isValid());
  EXPECT_EQ(depth->intrinsics.width, depth->image->width());
  EXPECT_NE(depth->hostTimeNs, 0);
  // A corner never sees the sphere: it is the wall, in metres.
  EXPECT_FLOAT_EQ(depthAt(*depth->image, 0, 0),
                  PhMockSensorProvider::kDepthWall);

  const PhSensorFrame *color = frames->find(PhSensorStreamKind::Color);
  ASSERT_NE(color, nullptr);
  ASSERT_TRUE(color->image);
  EXPECT_EQ(color->image->format(), PhPixelFormat::RGB8);
  // Not asked for, so not there.
  EXPECT_EQ(frames->find(PhSensorStreamKind::Infrared), nullptr);

  // The same set is what a sampling consumer sees.
  EXPECT_TRUE(server.latestFrames(kDepthCamera));
  EXPECT_TRUE(server.isStreaming(kDepthCamera));

  server.unsubscribe(subscription);
  EXPECT_FALSE(server.isStreaming(kDepthCamera));
  EXPECT_FALSE(server.latestFrames(kDepthCamera)); // closed with the last
  server.finalize();
}

TEST(PhSensorServer, RunsTheUnionOfItsSubscriptions) {
  PhSensorServer server;
  ASSERT_TRUE(server.initialize());
  PhMockSensorProvider &mock = installMock(server);

  const auto depthOnly =
      server.subscribe(kDepthCamera, streams({PhSensorStreamKind::Depth}));
  ASSERT_NE(depthOnly, 0u);
  ASSERT_TRUE(waitFor([&] { return server.isStreaming(kDepthCamera); }));
  EXPECT_EQ(mock.startCount(PhMockSensorProvider::kDepthCamera), 1);

  // A second consumer wanting colour grows the device's request; the first
  // keeps its depth.
  const auto colorToo =
      server.subscribe(kDepthCamera, streams({PhSensorStreamKind::Color}));
  ASSERT_NE(colorToo, 0u);
  ASSERT_TRUE(waitFor([&] {
    auto frames = server.latestFrames(kDepthCamera);
    return frames && frames->find(PhSensorStreamKind::Color) &&
           frames->find(PhSensorStreamKind::Depth);
  }));
  EXPECT_EQ(mock.startCount(PhMockSensorProvider::kDepthCamera), 2);
  EXPECT_TRUE(server.activeConfig(kDepthCamera).has(PhSensorStreamKind::Color));

  // And shrinks back when it leaves, without closing the device.
  server.unsubscribe(colorToo);
  ASSERT_TRUE(waitFor([&] {
    return !server.activeConfig(kDepthCamera).has(PhSensorStreamKind::Color) &&
           server.isStreaming(kDepthCamera);
  }));
  EXPECT_EQ(mock.startCount(PhMockSensorProvider::kDepthCamera), 3);

  server.unsubscribe(depthOnly);
  server.finalize();
}

TEST(PhSensorServer, ReconfigureRestartsOnceAndKeepsTheDeviceOpen) {
  PhSensorServer server;
  ASSERT_TRUE(server.initialize());
  PhMockSensorProvider &mock = installMock(server);

  const auto subscription =
      server.subscribe(kDepthCamera, streams({PhSensorStreamKind::Depth}));
  ASSERT_NE(subscription, 0u);
  ASSERT_TRUE(waitFor([&] { return server.isStreaming(kDepthCamera); }));

  ASSERT_TRUE(server.reconfigure(
      subscription,
      streams({PhSensorStreamKind::Depth, PhSensorStreamKind::Infrared})));
  ASSERT_TRUE(waitFor([&] {
    auto frames = server.latestFrames(kDepthCamera);
    return frames && frames->find(PhSensorStreamKind::Infrared);
  }));
  EXPECT_EQ(mock.startCount(PhMockSensorProvider::kDepthCamera), 2);

  server.unsubscribe(subscription);
  EXPECT_FALSE(server.reconfigure(subscription, {}));
  server.finalize();
}

TEST(PhSensorServer, FirstSubscriberKeepsItsProfile) {
  PhSensorServer server;
  ASSERT_TRUE(server.initialize());

  PhSensorConfig small = streams({PhSensorStreamKind::Depth});
  small.streams[0].width = 160;
  small.streams[0].height = 120;
  PhSensorConfig large = streams({PhSensorStreamKind::Depth});
  large.streams[0].width = 640;
  large.streams[0].height = 480;

  const auto first = server.subscribe(kDepthCamera, small);
  const auto second = server.subscribe(kDepthCamera, large);
  ASSERT_NE(first, 0u);
  ASSERT_NE(second, 0u);
  ASSERT_TRUE(waitFor([&] { return server.latestFrames(kDepthCamera) != nullptr; }));
  const PhSensorFrame *depth =
      server.latestFrames(kDepthCamera)->find(PhSensorStreamKind::Depth);
  ASSERT_NE(depth, nullptr);
  EXPECT_EQ(depth->image->width(), 160);
  EXPECT_EQ(depth->image->height(), 120);

  server.unsubscribe(first);
  server.unsubscribe(second);
  server.finalize();
}

TEST(PhSensorServer, KeepsTryingADeviceThatWouldNotStart) {
  PhSensorServer server;
  ASSERT_TRUE(server.initialize());
  PhMockSensorProvider &mock = installMock(server);
  mock.setStartFails(PhMockSensorProvider::kDepthCamera, true);

  // Opens, so the subscription stands; it just has nothing to show yet.
  const auto subscription =
      server.subscribe(kDepthCamera, streams({PhSensorStreamKind::Depth}));
  ASSERT_NE(subscription, 0u);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  EXPECT_FALSE(server.isStreaming(kDepthCamera));
  EXPECT_FALSE(server.latestFrames(kDepthCamera));

  mock.setStartFails(PhMockSensorProvider::kDepthCamera, false);
  EXPECT_TRUE(waitFor([&] { return server.latestFrames(kDepthCamera) != nullptr; }));

  server.unsubscribe(subscription);
  server.finalize();
}

TEST(PhSensorServer, SettingsRunOnTheDeviceThread) {
  PhSensorServer server;
  ASSERT_TRUE(server.initialize());
  // Not open: nothing to ask.
  EXPECT_TRUE(server.getOptions(kDepthCamera).empty());
  EXPECT_FALSE(server.setOption(kDepthCamera, "Emitter Enabled", 0.0f));

  const auto subscription =
      server.subscribe(kDepthCamera, streams({PhSensorStreamKind::Infrared}));
  ASSERT_NE(subscription, 0u);

  auto options = server.getOptions(kDepthCamera);
  ASSERT_EQ(options.size(), 1u);
  EXPECT_EQ(options[0].name, "Emitter Enabled");
  EXPECT_EQ(options[0].value, 1.0f);

  EXPECT_TRUE(server.setOption(kDepthCamera, "Emitter Enabled", 0.0f));
  EXPECT_FALSE(server.setOption(kDepthCamera, "No Such Option", 1.0f));
  options = server.getOptions(kDepthCamera);
  ASSERT_EQ(options.size(), 1u);
  EXPECT_EQ(options[0].value, 0.0f);

  server.unsubscribe(subscription);
  server.finalize();
}

TEST(PhSensorServer, CarriesRangefindersAndScanners) {
  PhSensorServer server;
  ASSERT_TRUE(server.initialize());

  const auto range =
      server.subscribe(kRangefinder, streams({PhSensorStreamKind::Range}));
  const auto scan = server.subscribe(kLidar, streams({PhSensorStreamKind::Scan}));
  ASSERT_NE(range, 0u);
  ASSERT_NE(scan, 0u);
  ASSERT_TRUE(waitFor([&] {
    return server.latestFrames(kRangefinder) && server.latestFrames(kLidar);
  }));

  const PhSensorFrame *distance =
      server.latestFrames(kRangefinder)->find(PhSensorStreamKind::Range);
  ASSERT_NE(distance, nullptr);
  ASSERT_EQ(distance->values.size(), 1u);
  EXPECT_GE(distance->values[0], 0.5f);
  EXPECT_LE(distance->values[0], 1.5f);
  EXPECT_FALSE(distance->image);

  const PhSensorFrame *rays =
      server.latestFrames(kLidar)->find(PhSensorStreamKind::Scan);
  ASSERT_NE(rays, nullptr);
  EXPECT_EQ(rays->values.size(), 360u);
  EXPECT_GT(rays->scan.angleIncrement, 0.0f);

  server.unsubscribe(range);
  server.unsubscribe(scan);
  server.finalize();
}

TEST(PhSensorServer, UnregisteringAProviderClosesItsDevices) {
  PhSensorServer server;
  ASSERT_TRUE(server.initialize());
  const auto subscription =
      server.subscribe(kDepthCamera, streams({PhSensorStreamKind::Depth}));
  ASSERT_NE(subscription, 0u);
  ASSERT_TRUE(waitFor([&] { return server.isStreaming(kDepthCamera); }));

  server.unregisterProvider(PhMockSensorProvider::kName);
  EXPECT_FALSE(server.isStreaming(kDepthCamera));
  EXPECT_FALSE(server.latestFrames(kDepthCamera));
  server.unsubscribe(subscription); // already gone: a no-op
  server.finalize();
}

// ── Conversions ──────────────────────────────────────────────────────────

TEST(PhSensorConfig, MergeKeepsTheFirstProfileAndAddsTheRest) {
  PhSensorConfig a = streams({PhSensorStreamKind::Depth});
  a.streams[0].width = 320;
  PhSensorConfig b = streams({PhSensorStreamKind::Depth, PhSensorStreamKind::Gyro});
  b.streams[0].width = 1280;
  b.alignDepthToColor = true;

  a.merge(b);
  ASSERT_EQ(a.streams.size(), 2u);
  EXPECT_EQ(a.find(PhSensorStreamKind::Depth)->width, 320);
  EXPECT_TRUE(a.has(PhSensorStreamKind::Gyro));
  EXPECT_TRUE(a.alignDepthToColor);
}

TEST(PhSensorIntrinsics, DeprojectAndProjectAreInverse) {
  const PhSensorIntrinsics k =
      PhSensorIntrinsics::fromFovY(640, 480, 1.0f);
  EXPECT_FLOAT_EQ(k.cx, 320.0f);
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
  PhPointCloud optical = PhSensorOps::depthToPointCloud(depth, k, nullptr, params);
  ASSERT_EQ(optical.getPointCount(), 14u);
  // Pixel (1, 0) is the first kept: its centre (1.5, 0.5) at 1 m.
  PhVector3f p;
  ASSERT_TRUE(optical.readPosition(0, p));
  EXPECT_FLOAT_EQ(p.x(), -0.25f);
  EXPECT_FLOAT_EQ(p.y(), -0.75f);
  EXPECT_FLOAT_EQ(p.z(), 1.0f);

  params.axes = PhSensorAxes::Scene;
  PhPointCloud scene = PhSensorOps::depthToPointCloud(depth, k, nullptr, params);
  ASSERT_TRUE(scene.readPosition(0, p));
  EXPECT_FLOAT_EQ(p.x(), -0.25f);
  EXPECT_FLOAT_EQ(p.y(), 0.75f); // y up
  EXPECT_FLOAT_EQ(p.z(), -1.0f); // in front of a scene camera
  EXPECT_TRUE(scene.getSensorToLocal() == phSensorOpticalToScene());

  params.stride = 2;
  EXPECT_EQ(PhSensorOps::depthToPointCloud(depth, k, nullptr, params)
                .getPointCount(),
            3u); // (0,0) has no reading
}

TEST(PhSensorOps, AlignedColourColoursThePoints) {
  PhImage depth(2, 1, PhPixelFormat::R32F);
  reinterpret_cast<float *>(depth.data())[0] = 1.0f;
  reinterpret_cast<float *>(depth.data())[1] = 1.0f;
  PhImage color(2, 1, PhPixelFormat::RGB8);
  const uint8_t pixels[] = {255, 0, 0, 0, 0, 255};
  std::copy(std::begin(pixels), std::end(pixels), color.data());

  PhSensorIntrinsics k;
  k.width = 2;
  k.height = 1;
  k.fx = k.fy = 1.0f;
  PhPointCloud cloud = PhSensorOps::depthToPointCloud(depth, k, &color);
  ASSERT_EQ(cloud.getPointCount(), 2u);
  PhColor c;
  ASSERT_TRUE(cloud.readColor(0, c));
  EXPECT_FLOAT_EQ(c.r, 1.0f);
  EXPECT_FLOAT_EQ(c.b, 0.0f);
  ASSERT_TRUE(cloud.readColor(1, c));
  EXPECT_FLOAT_EQ(c.b, 1.0f);
}

TEST(PhSensorOps, ScanLiesOnTheFloorInSceneAxes) {
  PhSensorFrame scan;
  scan.kind = PhSensorStreamKind::Scan;
  scan.scan.angleMin = 0.0f;
  scan.scan.angleIncrement = 3.14159265f / 2.0f;
  scan.values = {2.0f, 1.0f, 0.0f}; // forward, left, no return
  scan.maxRange = 10.0f;

  PhPointCloud cloud = PhSensorOps::scanToPointCloud(scan);
  ASSERT_EQ(cloud.getPointCount(), 2u);
  PhVector3f p;
  ASSERT_TRUE(cloud.readPosition(0, p));
  EXPECT_NEAR(p.x(), 0.0f, 1e-5f);
  EXPECT_NEAR(p.y(), 0.0f, 1e-5f);
  EXPECT_NEAR(p.z(), -2.0f, 1e-5f); // forward is -z
  ASSERT_TRUE(cloud.readPosition(1, p));
  EXPECT_NEAR(p.x(), -1.0f, 1e-5f); // left is -x
  EXPECT_NEAR(p.z(), 0.0f, 1e-5f);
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

TEST(PhSensorSourceNode, PutsFramesOnThePinsAndFiresOnNewOnes) {
  PhSensorServer server;
  ASSERT_TRUE(server.initialize());

  PhSensorSourceNode node;
  node.setSensorServer(&server);
  node.setDevice(kDepthCamera);
  node.setInfrared(true);
  node.start();

  auto outs = node.getOutputs();
  ASSERT_EQ(outs.size(), 7u);
  ASSERT_TRUE(waitFor([&] {
    node.process();
    return outs[0]->value().getAs<PhSensorFrameSet>() != nullptr;
  }));
  const int64_t received = outs[6]->value().toInteger();

  auto frames = outs[0]->value().getAs<PhSensorFrameSet>();
  EXPECT_EQ(frames->deviceId, kDepthCamera);
  auto color = outs[1]->value().getAs<PhImage>();
  auto depth = outs[2]->value().getAs<PhImage>();
  auto infrared = outs[3]->value().getAs<PhImage>();
  ASSERT_TRUE(color);
  ASSERT_TRUE(depth);
  ASSERT_TRUE(infrared);
  EXPECT_EQ(depth->format(), PhPixelFormat::R32F);
  EXPECT_EQ(infrared->format(), PhPixelFormat::R8);
  EXPECT_GT(outs[4]->value().toReal(), 0.0);
  EXPECT_TRUE(outs[5]->value().toBool());
  EXPECT_GT(received, 0);

  // Reconfigured live: asking for a smaller depth reaches the device without
  // a restart of the graph.
  node.setWidth(160);
  node.setHeight(120);
  ASSERT_TRUE(waitFor([&] {
    node.process();
    auto d = outs[2]->value().getAs<PhImage>();
    return d && d->width() == 160;
  }));

  node.stop();
  EXPECT_FALSE(server.isStreaming(kDepthCamera));
  server.finalize();
}

TEST(PhSensorSourceNode, DevicePropertyUsesTheSensorDeviceWidget) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("SensorSourceNode");
  ASSERT_NE(type, nullptr);
  PhPropertyInfo *prop = type->getProperty("device");
  ASSERT_NE(prop, nullptr);
  EXPECT_EQ(prop->getMetadata("widget").toString(), "sensorDevice");
}

TEST(PhSensorStreamNode, PullsReadingsOutOfAFrameSet) {
  auto frames = std::make_shared<PhSensorFrameSet>();
  PhSensorFrame accel;
  accel.kind = PhSensorStreamKind::Accel;
  accel.values = {0.1f, -9.8f, 0.2f};
  accel.hostTimeNs = 2'000'000'000;
  frames->frames.push_back(accel);

  PhSensorStreamNode node;
  node.setKind(PhSensorStreamKind::Accel);
  node.getInputs()[0]->setValue(PhVariant(frames));
  node.process();

  auto outs = node.getOutputs();
  ASSERT_EQ(outs.size(), 6u);
  auto tensor = outs[1]->value().getAs<PhTensor>();
  ASSERT_TRUE(tensor);
  EXPECT_EQ(tensor->elementCount(), 3);
  EXPECT_FLOAT_EQ(static_cast<float>(outs[2]->value().toReal()), 0.1f);
  auto vector = outs[3]->value().getAs<PhVector3f>();
  ASSERT_TRUE(vector);
  EXPECT_FLOAT_EQ(vector->y(), -9.8f);
  EXPECT_DOUBLE_EQ(outs[4]->value().toReal(), 2.0);
  EXPECT_TRUE(outs[5]->value().toBool());

  node.setKind(PhSensorStreamKind::Gyro);
  node.process();
  EXPECT_FALSE(outs[5]->value().toBool());
}

TEST(PhSensorPointCloudNode, TurnsMockDepthIntoAWall) {
  PhSensorServer server;
  ASSERT_TRUE(server.initialize());
  const auto subscription =
      server.subscribe(kDepthCamera, streams({PhSensorStreamKind::Depth}));
  ASSERT_NE(subscription, 0u);
  ASSERT_TRUE(waitFor([&] { return server.latestFrames(kDepthCamera) != nullptr; }));

  PhSensorPointCloudNode node;
  node.setStride(4);
  node.getInputs()[0]->setValue(PhVariant(std::const_pointer_cast<PhSensorFrameSet>(
      server.latestFrames(kDepthCamera))));
  node.process();

  auto cloud = node.getOutputs()[0]->value().getAs<PhPointCloud>();
  ASSERT_TRUE(cloud);
  EXPECT_EQ(cloud->getPointCount(), static_cast<uint32_t>(
      (PhMockSensorProvider::kDefaultWidth / 4) *
      (PhMockSensorProvider::kDefaultHeight / 4)));
  EXPECT_EQ(cloud->getFrameId(), kDepthCamera);
  // Scene axes: everything is in front of the camera, the wall farthest.
  const PhAABB &bounds = cloud->getBounds();
  EXPECT_NEAR(bounds.min.z(), -PhMockSensorProvider::kDepthWall, 1e-4f);
  EXPECT_LT(bounds.max.z(), 0.0f);

  server.unsubscribe(subscription);
  server.finalize();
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
  EXPECT_EQ(image->width(), 2);
}
