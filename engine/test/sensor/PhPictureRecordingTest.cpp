#include "codec/PhCodecs.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhImage.hpp"
#include "core/PhPointCloud.hpp"
#include "device/range/PhRange.hpp"
#include "device/sensor/PhSensorRecording.hpp"
#include "os/PhFilePath.hpp"
#include "resource/device/PhSensorPlaybackResource.hpp"
#include "resource/device/PhSensorRecorderResource.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// Pictures and clouds of points, recorded and played back.
namespace {

// As it is written.
template <typename Frame> std::vector<std::byte> written(Frame frame) {
  const auto codec = phSensorRecordingCodec(Frame::kKind);
  PhSensorOf<Frame> sensor("From");
  sensor.publish(std::move(frame));
  uint64_t seen = 0;
  std::vector<PhRecordedSample> samples;
  EXPECT_EQ(codec->take(sensor, seen, "from", 0, samples), 0u);
  EXPECT_EQ(samples.size(), 1u);
  return samples.empty() ? std::vector<std::byte>() : samples[0].data;
}
// Null when it does not read.
template <typename Frame>
std::shared_ptr<const Frame> played(const std::vector<std::byte> &data) {
  PhSensorOf<Frame> sensor("To");
  const auto codec = phSensorRecordingCodec(Frame::kKind);
  return codec->play(sensor, data, 1) ? sensor.latest() : nullptr;
}

std::string formatOf(const std::vector<std::byte> &data) {
  PhCdrReader cdr(data);
  phReadRosHeader(cdr);
  return cdr.readString();
}

std::shared_ptr<PhImage> pictureOf(int width, int height, PhPixelFormat format,
                                   const std::function<int(int, int)> &at) {
  auto image = std::make_shared<PhImage>(width, height, format);
  const size_t row = image->totalBytes() / height;
  for (size_t i = 0; i < image->totalBytes(); ++i)
    image->data()[i] = static_cast<uint8_t>(
        at(static_cast<int>(i % row), static_cast<int>(i / row)));
  return image;
}

bool isSame(const PhImage &a, const PhImage &b) {
  return a.width() == b.width() && a.height() == b.height() &&
         a.format() == b.format() &&
         std::memcmp(a.data(), b.data(), a.totalBytes()) == 0;
}

template <typename T> void put(std::vector<uint8_t> &out, T value, bool big) {
  uint8_t bytes[sizeof(T)];
  std::memcpy(bytes, &value, sizeof(T));
  if (big)
    std::reverse(std::begin(bytes), std::end(bytes));
  out.insert(out.end(), std::begin(bytes), std::end(bytes));
}

bool waitFor(const std::function<bool()> &condition) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(6);
  while (!condition()) {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return true;
}

} // namespace

TEST(PhPictureRecording, APictureReadsBackWithItsLens) {
  PhCameraFrame frame;
  frame.image = pictureOf(64, 48, PhPixelFormat::RGB8, [](int x, int y) {
    return x % 3 == 0 ? x : x % 3 == 1 ? 120 : y * 4;
  });
  frame.intrinsics = PhCameraIntrinsics::fromFovY(64, 48, 1.0f);
  frame.intrinsics.distortion = PhLensDistortion::BrownConrady;
  frame.intrinsics.coeffs[7] = 0.25f;
  frame.stamp.deviceTimeNs = 5'000'000'007;
  const auto data = written(frame);
  EXPECT_EQ(formatOf(data), "jpeg");
  const auto got = played<PhCameraFrame>(data);
  ASSERT_TRUE(got && got->image);
  EXPECT_EQ(got->stamp.deviceTimeNs, 5'000'000'007);
  EXPECT_EQ(got->intrinsics.width, 64);
  EXPECT_EQ(got->intrinsics.height, 48);
  EXPECT_FLOAT_EQ(got->intrinsics.fx, frame.intrinsics.fx);
  EXPECT_FLOAT_EQ(got->intrinsics.cy, frame.intrinsics.cy);
  EXPECT_EQ(got->intrinsics.distortion, PhLensDistortion::BrownConrady);
  EXPECT_FLOAT_EQ(got->intrinsics.coeffs[7], 0.25f);
  ASSERT_EQ(got->image->format(), PhPixelFormat::RGB8);
  double off = 0.0;
  for (size_t i = 0; i < got->image->totalBytes(); ++i)
    off += std::abs(got->image->data()[i] - frame.image->data()[i]);
  EXPECT_LT(off / got->image->totalBytes(), 4.0);
}

// Half way between two labels is a third, and an edge that is cut out has no
// halo.
TEST(PhPictureRecording, WhatJpegWouldSpoilIsKeptExactly) {
  PhCameraFrame labels;
  labels.image = pictureOf(200, 100, PhPixelFormat::R8,
                           [](int x, int y) { return (x / 40 + y / 25) % 7; });
  auto data = written(labels);
  EXPECT_EQ(formatOf(data), "png");
  auto got = played<PhCameraFrame>(data);
  ASSERT_TRUE(got);
  EXPECT_TRUE(isSame(*got->image, *labels.image));

  PhCameraFrame cutout;
  cutout.image = pictureOf(40, 30, PhPixelFormat::RGBA8, [](int x, int y) {
    return x % 4 == 3 ? (x / 4 < y ? 255 : 0) : x + y;
  });
  data = written(cutout);
  EXPECT_EQ(formatOf(data), "png");
  got = played<PhCameraFrame>(data);
  ASSERT_TRUE(got);
  EXPECT_TRUE(isSame(*got->image, *cutout.image));

  PhCameraFrame flow;
  auto numbers = std::make_shared<PhImage>(16, 8, PhPixelFormat::RG32F);
  for (int i = 0; i < 16 * 8 * 2; ++i)
    reinterpret_cast<float *>(numbers->data())[i] = 0.37f * i - 20.0f;
  flow.image = numbers;
  flow.intrinsics.width = 16;
  flow.intrinsics.height = 8;
  got = played<PhCameraFrame>(written(flow));
  ASSERT_TRUE(got);
  EXPECT_TRUE(isSame(*got->image, *numbers));
  EXPECT_EQ(got->intrinsics.width, 16);
}

TEST(PhPictureRecording, WhatALensSawIsSmall) {
  // An infrared picture: a grain on everything.
  PhCameraFrame infrared;
  infrared.image = pictureOf(320, 200, PhPixelFormat::R8, [](int x, int y) {
    return 60 + (x * 7 + y * 13) % 11;
  });
  auto data = written(infrared);
  EXPECT_EQ(formatOf(data), "jpeg");
  auto got = played<PhCameraFrame>(data);
  ASSERT_TRUE(got);
  EXPECT_EQ(got->image->format(), PhPixelFormat::R8);

  // One that could be seen through and is not.
  PhCameraFrame opaque;
  opaque.image = pictureOf(80, 30, PhPixelFormat::RGBA8,
                           [](int x, int) { return x % 4 == 3 ? 255 : x; });
  data = written(opaque);
  EXPECT_EQ(formatOf(data), "jpeg");
  got = played<PhCameraFrame>(data);
  ASSERT_TRUE(got);
  EXPECT_EQ(got->image->format(), PhPixelFormat::RGB8);

  // The order of a computer vision library's, and that of a video's.
  PhCameraFrame swapped;
  swapped.image = pictureOf(48, 16, PhPixelFormat::BGR8,
                            [](int x, int) { return x % 3 == 0 ? 200 : 20; });
  got = played<PhCameraFrame>(written(swapped));
  ASSERT_TRUE(got);
  EXPECT_NEAR(got->image->data()[2], 200, 4);
  PhCameraFrame video;
  video.image =
      pictureOf(48, 16, PhPixelFormat::NV12, [](int, int) { return 128; });
  got = played<PhCameraFrame>(written(video));
  ASSERT_TRUE(got);
  EXPECT_EQ(got->image->width(), 48);
  EXPECT_EQ(got->image->format(), PhPixelFormat::RGB8);
}

// Without the lens, and called as ROS's image_transport calls it.
TEST(PhPictureRecording, APictureSomethingElseWroteReads) {
  const auto image = pictureOf(32, 20, PhPixelFormat::RGB8,
                               [](int x, int y) { return x + y; });
  PhByteArray file;
  ASSERT_TRUE(PhEncodeImage(*image, "png", file));
  PhCdrWriter cdr;
  phWriteRosHeader(cdr, {7'000'000'000, "camera"});
  cdr.writeString("rgb8; png compressed bgr8");
  cdr.writeSequence(std::span<const uint8_t>(file.data(), file.size()));
  auto data = cdr.take();
  const auto got = played<PhCameraFrame>(data);
  ASSERT_TRUE(got);
  EXPECT_TRUE(isSame(*got->image, *image));
  EXPECT_EQ(got->intrinsics.width, 32);
  EXPECT_FALSE(got->intrinsics.isValid());

  // Cut short, or nothing at all.
  data.resize(data.size() / 2);
  EXPECT_FALSE(played<PhCameraFrame>(data));
  EXPECT_FALSE(played<PhCameraFrame>(written(PhCameraFrame{})));
}

TEST(PhPictureRecording, ACloudReadsBack) {
  std::vector<PhPointCloud::Point> points(5);
  for (int i = 0; i < 5; ++i) {
    points[i].position = PhVector3f(1.0f + i, -2.0f, 0.5f * i);
    points[i].color = PhColor(1.0f, 0.2f * i, 0.0f, 1.0f);
    points[i].intensity = 10.0f * i;
  }
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPoints(points);
  PhPointCloudFrame frame;
  frame.points = cloud;
  auto got = played<PhPointCloudFrame>(written(frame));
  ASSERT_TRUE(got && got->points);
  ASSERT_EQ(got->points->pointCount(), 5u);
  EXPECT_TRUE(got->points->isPacked());
  EXPECT_EQ(got->points->frameId(), "from");
  for (uint32_t i = 0; i < 5; ++i) {
    PhVector3f p;
    PhColor c;
    float intensity = 0.0f;
    ASSERT_TRUE(got->points->readPosition(i, p));
    ASSERT_TRUE(got->points->readColor(i, c));
    ASSERT_TRUE(got->points->readIntensity(i, intensity));
    EXPECT_TRUE(p.isApprox(points[i].position));
    EXPECT_NEAR(c.g, points[i].color.g, 0.003f);
    EXPECT_FLOAT_EQ(intensity, points[i].intensity);
  }

  // Too near and too far is noise: 2.2 to 5.9 m are from the second on.
  frame.minRange = 2.5f;
  frame.maxRange = 5.0f;
  got = played<PhPointCloudFrame>(written(frame));
  ASSERT_TRUE(got && got->points);
  EXPECT_EQ(got->points->pointCount(), 3u);
  float first = 0.0f;
  ASSERT_TRUE(got->points->readIntensity(0, first));
  EXPECT_FLOAT_EQ(first, 10.0f);

  // Nothing there is a cloud too.
  frame.points = std::make_shared<PhPointCloud>();
  got = played<PhPointCloudFrame>(written(frame));
  ASSERT_TRUE(got && got->points);
  EXPECT_EQ(got->points->pointCount(), 0u);
}

// A picture of points from a big endian machine: rows with something after
// them, fields nobody here knows, and pixels without a reading.
TEST(PhPictureRecording, ACloudSomethingElseWroteReads) {
  constexpr uint32_t kStep = 20, kRow = 2 * kStep + 4;
  const auto message = [&](uint32_t width, uint32_t height, bool isBig) {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, {7'000'000'000, "lidar"});
    cdr.write(height);
    cdr.write(width);
    const std::pair<const char *, std::pair<uint32_t, uint8_t>> fields[] = {
        {"x", {4, 7}}, {"y", {8, 7}}, {"z", {12, 7}}, {"ring", {16, 4}}};
    cdr.write(uint32_t{4});
    for (const auto &[name, at] : fields) {
      cdr.writeString(name);
      cdr.write(at.first);
      cdr.write(at.second);
      cdr.write(uint32_t{1});
    }
    cdr.write(isBig);
    cdr.write(kStep);
    cdr.write(kRow);
    std::vector<uint8_t> bytes;
    for (int y = 0; y < 2; ++y) {
      for (int x = 0; x < 2; ++x) {
        put(bytes, 0u, isBig);
        put(bytes,
            x == 1 && y == 0 ? std::numeric_limits<float>::quiet_NaN()
                             : 1.0f + x,
            isBig);
        put(bytes, 2.0f + y, isBig);
        put(bytes, 3.0f, isBig);
        put(bytes, 9u, isBig);
      }
      put(bytes, 0xFFFFFFFFu, isBig);
    }
    cdr.writeSequence(std::span<const uint8_t>(bytes));
    cdr.write(false);
    return cdr.take();
  };
  for (const bool isBig : {false, true}) {
    const auto got = played<PhPointCloudFrame>(message(2, 2, isBig));
    ASSERT_TRUE(got && got->points);
    ASSERT_EQ(got->points->pointCount(), 3u);
    PhVector3f p;
    ASSERT_TRUE(got->points->readPosition(2, p));
    EXPECT_TRUE(p.isApprox(PhVector3f(2.0f, 3.0f, 3.0f)));
    // What was not said is not made up.
    EXPECT_FALSE(got->points->hasAttribute("color"));
    EXPECT_FALSE(got->points->hasAttribute("intensity"));
  }
  // More than there is.
  EXPECT_FALSE(played<PhPointCloudFrame>(message(3, 2, false)));
  EXPECT_FALSE(played<PhPointCloudFrame>(message(2, 3, false)));
  EXPECT_FALSE(played<PhPointCloudFrame>(message(0xFFFFFFFF, 1, false)));
  EXPECT_FALSE(played<PhPointCloudFrame>(message(2, 0xFFFFFFFF, false)));
}

namespace {
class TwoPictures final : public PhSensorSourceResource {
public:
  std::shared_ptr<PhCameraSensor> color =
      std::make_shared<PhCameraSensor>("Color");
  std::shared_ptr<PhCameraSensor> infrared =
      std::make_shared<PhCameraSensor>("Infrared 1");
  TwoPictures() { setSensors({color, infrared}); }
  void publish(int value) {
    for (const auto &sensor : {color, infrared}) {
      PhCameraFrame frame;
      frame.image = pictureOf(32, 32, PhPixelFormat::RGB8,
                              [&](int, int) { return value; });
      sensor->publish(frame);
    }
  }
};
} // namespace

// Several pictures are written at a time, some in less than others, and come
// out as they went in: also among samples that take no time at all.
TEST(PhPictureRecording, PicturesStayInTheirOrder) {
  constexpr int kPictures = 24;
  PhCameraSensor camera("Color");
  PhRangeSensor range("Range", 8);
  PhSensorRecordingMemory memory;
  memory.setLimits(3600.0, 1u << 30);
  PhSensorRecordingWriter writer;
  const auto file = PhFilePath::resolve("user://in order.mcap");
  const auto fileOfMemory = PhFilePath::resolve("user://in order too.mcap");
  std::string error;
  ASSERT_TRUE(writer.open(file, "Fake", "Lab", error)) << error;
  for (const PhSensor *sensor :
       std::initializer_list<const PhSensor *>{&camera, &range}) {
    ASSERT_TRUE(writer.record(*sensor));
    ASSERT_TRUE(memory.record(*sensor));
  }
  const int64_t now = PhHostClock::now(); // it listens from before this
  for (int i = 0; i < kPictures; ++i) {
    // The first of each four is the largest.
    const int size = i % 4 == 0 ? 1200 : 40;
    PhCameraFrame frame;
    frame.stamp.hostTimeNs = now + i * 1000;
    frame.stamp.sequence = static_cast<uint64_t>(i);
    frame.image = pictureOf(size, size, PhPixelFormat::R8,
                            [&](int x, int) { return i * 10 + x % 3; });
    camera.publish(frame);
    PhRangeFrame reading;
    reading.stamp.hostTimeNs = now + i * 1000 + 1;
    reading.range = static_cast<float>(i);
    range.publish(reading);
    for (const PhSensor *sensor :
         std::initializer_list<const PhSensor *>{&camera, &range}) {
      writer.record(*sensor);
      memory.record(*sensor);
    }
    // Those still at work are counted.
    EXPECT_EQ(writer.counts().messages, 2u * (i + 1));
    EXPECT_EQ(memory.counts().messages, 2u * (i + 1));
  }
  EXPECT_EQ(writer.counts().lost, 0u);
  EXPECT_EQ(writer.counts().lastNs - writer.counts().firstNs,
            (kPictures - 1) * 1000 + 1);
  writer.close();
  const auto take = memory.take();
  ASSERT_TRUE(take);
  EXPECT_EQ(take->counts().messages, 2u * kPictures);
  ASSERT_TRUE(take->write(fileOfMemory, "Fake", "Lab", error)) << error;

  for (const auto &path : {file, fileOfMemory}) {
    PhSensorRecordingReader reader;
    ASSERT_TRUE(reader.open(path, error)) << error;
    PhCameraSensor color("Color");
    PhRangeSensor distance("Range");
    int pictures = 0, readings = 0;
    ASSERT_TRUE(reader.read(0, [&](size_t which, int64_t, uint64_t sequence,
                                   std::span<const std::byte> data) {
      const std::string &kind = reader.sensors()[which].kind;
      if (kind == PhRangeFrame::kKind) {
        EXPECT_TRUE(phSensorRecordingCodec(kind)->play(distance, data, 0));
        EXPECT_EQ(distance.latest()->range, readings++);
        return true;
      }
      EXPECT_TRUE(phSensorRecordingCodec(kind)->play(color, data, sequence));
      EXPECT_NEAR(color.latest()->image->data()[0], pictures * 10, 3);
      EXPECT_EQ(readings, pictures++);
      return true;
    }));
    EXPECT_EQ(pictures, kPictures);
    EXPECT_EQ(readings, kPictures);
    reader.close();
    std::filesystem::remove(path);
  }
}

// They are read ahead, and seen when they are due.
TEST(PhPictureRecording, PicturesArePlayedInTheirTime) {
  constexpr int kPictures = 20;
  constexpr int64_t kStep = 20'000'000;
  const std::string path = "user://in time.mcap";
  std::string error;
  {
    PhCameraSensor camera("Color");
    PhSensorRecordingWriter writer;
    ASSERT_TRUE(writer.open(PhFilePath::resolve(path), "Fake", "Lab", error))
        << error;
    writer.record(camera);
    for (int i = 0; i < kPictures; ++i) {
      PhCameraFrame frame;
      frame.stamp.hostTimeNs = PhHostClock::now() + i * kStep;
      frame.image = pictureOf(400, 300, PhPixelFormat::RGB8,
                              [&](int, int) { return i * 10; });
      camera.publish(frame);
      writer.record(camera);
    }
  }
  PhSensorPlaybackResource playback;
  playback.setPath(path);
  const auto color = playback.find<PhCameraSensor>("Color");
  ASSERT_TRUE(color);
  playback.enable();
  std::vector<std::pair<int, int64_t>> seen;
  uint64_t count = 0;
  ASSERT_TRUE(waitFor([&] {
    if (color->frameCount() != count) {
      count = color->frameCount();
      const auto frame = color->latest();
      seen.emplace_back(frame->image->data()[0], frame->stamp.hostTimeNs);
    }
    return count >= 2 * kPictures; // and again from the start
  })) << playback.status().message;
  // Stopped with pictures still being read.
  playback.disable();
  // None before its time: the last of a round is some 19 steps after its first.
  int64_t first = 0;
  int last = -1;
  for (const auto &[value, at] : seen) {
    const int index = (value + 5) / 10;
    if (index < last || last < 0)
      first = at - index * kStep;
    else
      EXPECT_GT(index, last);
    last = index;
    if (index == kPictures - 1)
      EXPECT_GT(at - first, (kPictures - 1) * kStep * 3 / 4);
  }
  std::error_code ignored;
  std::filesystem::remove(PhFilePath::resolve(path), ignored);
}

TEST(PhPictureRecording, OnlyTheSensorsThatAreNamedAreRecorded) {
  auto device = std::make_shared<TwoPictures>();
  const std::string path = "user://two pictures.mcap";
  PhSensorRecorderResource recorder;
  recorder.setDevice(PhRef<PhSensorSourceResource>(device));
  recorder.setPath(path);
  const auto take = [&](const std::string &only) {
    recorder.setOnly(only);
    recorder.startRecording();
    for (int i = 0; i < 4; ++i) {
      device->publish(40 * i);
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    recorder.stopRecording();
    PhSensorPlaybackResource playback;
    playback.setPath(path);
    std::string names;
    for (const auto &sensor : playback.sensors())
      names += sensor->name() + ";";
    return names;
  };
  EXPECT_EQ(take(""), "Color;Infrared 1;");
  EXPECT_EQ(take(" , "), "Color;Infrared 1;");
  EXPECT_EQ(take("infrared 1 ,Other"), "Infrared 1;");
  EXPECT_EQ(take("Other"), "");

  // And it is seen as it was.
  EXPECT_EQ(take("Color"), "Color;");
  PhSensorPlaybackResource playback;
  playback.setPath(path);
  playback.setRepeat(false);
  const auto color = playback.find<PhCameraSensor>("Color");
  ASSERT_TRUE(color);
  playback.enable();
  ASSERT_TRUE(waitFor([&] { return color->frameCount() >= 4; }))
      << playback.status().message;
  EXPECT_NEAR(color->latest()->image->data()[0], 120, 3);
  playback.disable();
  std::error_code ignored;
  std::filesystem::remove(PhFilePath::resolve(path), ignored);
}
