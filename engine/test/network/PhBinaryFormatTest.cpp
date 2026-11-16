#include "network/PhBinaryFormat.hpp"

#include "core/PhPointCloud.hpp"
#include "core/PhTensor.hpp"
#include "device/sensor/PhSensorRecording.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/network/PhEncodePointCloudNode.hpp"
#include "scene/graph/nodes/network/PhPackBinaryNode.hpp"

#include <cstring>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

template <typename T> T at(const std::string &bytes, size_t offset) {
  T value;
  std::memcpy(&value, bytes.data() + offset, sizeof(T));
  return value;
}

std::string hex(const std::string &bytes) {
  static const char *digits = "0123456789ABCDEF";
  std::string out;
  for (const unsigned char c : bytes) {
    out.push_back(digits[c >> 4]);
    out.push_back(digits[c & 15]);
  }
  return out;
}

std::string packed(const std::string &format,
                   const PhBinaryFormat::Source &source = {}) {
  PhBinaryFormat parsed;
  std::string error;
  EXPECT_TRUE(parsed.parse(format, &error)) << error;
  std::string out;
  EXPECT_TRUE(parsed.pack(source, out, &error)) << error;
  return out;
}

std::string whyNot(const std::string &format) {
  PhBinaryFormat parsed;
  std::string error;
  EXPECT_FALSE(parsed.parse(format, &error));
  return error;
}

std::shared_ptr<PhObjectFrame> twoPeople() {
  auto frame = std::make_shared<PhObjectFrame>();
  PhTrackedObject a;
  a.id = 3;
  a.position = PhVector3f(1.5f, 0.0f, -2.0f);
  a.width = 0.4f;
  a.depth = 0.6f;
  a.zone = 2;
  PhTrackedObject b;
  b.id = 9;
  b.position = PhVector3f(-0.25f, 0.0f, 4.0f);
  b.width = 0.5f;
  b.depth = 0.5f;
  frame->objects = {a, b};
  frame->stamp.sequence = 17;
  return frame;
}

} // namespace

TEST(PhBinaryFormat, EachTypeIsTheBytesStructWrites) {
  // What Python writes for the same:
  //   struct.pack('>H', 258) + struct.pack('<h?3xBb', -2, True, 255, -128)
  //   + b'AB\0\0' + struct.pack('<qdI', -1, 0.5, 0x7E)
  PhBinaryFormat::Source source;
  source.value = [](std::string_view name) -> std::optional<PhBinaryValue> {
    if (name == "a")
      return 258.0;
    return std::nullopt;
  };
  const std::string bytes =
      packed(">H{a} <h-2 ?1 3x B300 b-200 s4\"AB\" q-1 d0.5 I0x7E", source);
  EXPECT_EQ(hex(bytes), "0102"
                        "FEFF"
                        "01"
                        "000000"
                        "FF"
                        "80"
                        "41420000"
                        "FFFFFFFFFFFFFFFF"
                        "000000000000E03F"
                        "7E000000");
}

TEST(PhBinaryFormat, NumbersAreRoundedAndHeldToTheType) {
  EXPECT_EQ(hex(packed("B-5 B2.6 b127.6 H70000 i2.5 Q-1")), "00"
                                                            "03"
                                                            "7F"
                                                            "FFFF"
                                                            "03000000"
                                                            "0000000000000000");
}

TEST(PhBinaryFormat, TheOldTrackerLayout) {
  // A count, then x, y on the floor, a radius and an area for each person:
  // what the old range sensor sender wrote with QDataStream (little endian).
  const auto frame = twoPeople();
  PhBinaryFormat::Source source;
  source.rows = frame->objects.size();
  source.value = [&](std::string_view name) -> std::optional<PhBinaryValue> {
    if (name == "count")
      return static_cast<double>(source.rows);
    return std::nullopt;
  };
  source.rowValue = [&](size_t row,
                        std::string_view name) -> std::optional<PhBinaryValue> {
    if (const auto v = phTrackedObjectValue(frame->objects[row], name))
      return *v;
    return std::nullopt;
  };
  const std::string bytes =
      packed("<i{count} [f{x} f{z} f{radius} i{zone}]", source);
  ASSERT_EQ(bytes.size(), 4u + 2u * 16u);
  EXPECT_EQ(at<int32_t>(bytes, 0), 2);
  EXPECT_FLOAT_EQ(at<float>(bytes, 4), 1.5f);
  EXPECT_FLOAT_EQ(at<float>(bytes, 8), -2.0f);
  EXPECT_FLOAT_EQ(at<float>(bytes, 12), 0.3f);
  EXPECT_EQ(at<int32_t>(bytes, 16), 2);
  EXPECT_FLOAT_EQ(at<float>(bytes, 20), -0.25f);
  EXPECT_FLOAT_EQ(at<float>(bytes, 24), 4.0f);
  EXPECT_FLOAT_EQ(at<float>(bytes, 28), 0.25f);
  EXPECT_EQ(at<int32_t>(bytes, 32), 0);

  PhBinaryFormat parsed;
  ASSERT_TRUE(parsed.parse("<i{count} [f{x} f{z} f{radius} i{zone}]"));
  EXPECT_EQ(parsed.size(2), 36u);
  EXPECT_EQ(parsed.size(0), 4u);
  ASSERT_TRUE(parsed.parse("s{text}"));
  EXPECT_FALSE(parsed.size(0)); // text at its own length
}

TEST(PhBinaryFormat, WithNoRowsTheRepeatWritesNothing) {
  PhBinaryFormat::Source source;
  source.value = [](std::string_view name) -> std::optional<PhBinaryValue> {
    if (name == "count")
      return 0.0;
    return std::nullopt;
  };
  EXPECT_EQ(hex(packed("<i{count} [f{x}] B0xFF", source)), "00000000FF");
}

TEST(PhBinaryFormat, SaysWhatIsWrong) {
  EXPECT_NE(whyNot("i{a} [f{x} [f{y}]]").find("inside"), std::string::npos);
  EXPECT_NE(whyNot("[f{x}").find("no ]"), std::string::npos);
  EXPECT_NE(whyNot("f{x}]").find("no ["), std::string::npos);
  EXPECT_NE(whyNot("i").find("no value"), std::string::npos);
  EXPECT_NE(whyNot("z1").find("not a type"), std::string::npos);
  EXPECT_NE(whyNot("i{a").find("no }"), std::string::npos);
  EXPECT_NE(whyNot("4i1").find("not x"), std::string::npos);

  // A name nothing answers, and text where a number goes, at packing.
  PhBinaryFormat parsed;
  ASSERT_TRUE(parsed.parse("i{nobody}"));
  std::string out, error;
  EXPECT_FALSE(parsed.pack({}, out, &error));
  EXPECT_NE(error.find("{nobody}"), std::string::npos);
  ASSERT_TRUE(parsed.parse("i\"twelve\""));
  EXPECT_FALSE(parsed.pack({}, out, &error));
  EXPECT_NE(error.find("not a number"), std::string::npos);
}

TEST(PhPackBinaryNode, PacksTheObjectsAndTheInputs) {
  PhPackBinaryNode node;
  node.setFormat("<I{sequence} B{a} s{text} [h{id}] f{b}");
  node.onStart();
  node.findInput("frame")->setValue(PhVariant(twoPeople()));
  node.findInput("a")->setValue(PhVariant(7.0));
  node.findInput("b")->setValue(PhVariant(0.5));
  node.findInput("text")->setValue(PhVariant(std::string("hi")));
  node.process();
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  const std::string bytes = node.findOutput("data")->value().toString();
  EXPECT_EQ(hex(bytes), "11000000"
                        "07"
                        "6869"
                        "0300"
                        "0900"
                        "0000003F");
  EXPECT_EQ(node.findOutput("size")->value().toDouble(), 15.0);
}

TEST(PhPackBinaryNode, PacksTheRowsOfATable) {
  // Find Blobs' rows, say: x, y, width, height, ...
  PhPackBinaryNode node;
  node.setFormat("<H{count} [H{index} H{0} H{3}]");
  node.onStart();
  const float values[] = {10, 20, 30, 40, 50, 60, 70, 80};
  node.findInput("rows")->setValue(
      PhVariant(PhTensor::fromFloats({2, 4}, values)));
  node.process();
  EXPECT_EQ(hex(node.findOutput("data")->value().toString()), "0200"
                                                              "00000A002800"
                                                              "010032005000");
}

TEST(PhPackBinaryNode, AFormatThatIsNotOneFails) {
  PhPackBinaryNode node;
  node.setFormat("<i{count} [f{x}");
  node.onStart();
  node.findInput("frame")->setValue(PhVariant(twoPeople()));
  node.process();
  EXPECT_NE(node.findOutput("error")->value().toString(), "");
  // An object has no {colour}.
  node.setFormat("[f{colour}]");
  node.process();
  EXPECT_NE(node.findOutput("error")->value().toString().find("colour"),
            std::string::npos);
}

namespace {

PhPointCloud threePoints() {
  std::vector<PhPointCloud::Point> points(3);
  points[0].position = PhVector3f(1.0f, 2.0f, 3.0f);
  points[0].color = PhColor(1.0f, 0.0f, 0.0f, 1.0f);
  points[0].intensity = 0.25f;
  points[1].position = PhVector3f(-1.0f, 0.5f, 0.0f);
  points[1].color = PhColor(0.0f, 1.0f, 0.0f, 1.0f);
  points[1].intensity = 0.5f;
  points[2].position = PhVector3f(0.0f, 0.0f, -4.0f);
  points[2].color = PhColor(0.0f, 0.0f, 1.0f, 0.0f);
  points[2].intensity = 1.0f;
  PhPointCloud cloud;
  cloud.setPoints(points);
  cloud.setFrameId("lidar");
  cloud.setTimestampNs(2'500'000'000);
  return cloud;
}

} // namespace

TEST(PhEncodePointCloud, RawIsACountAStrideAndThePoints) {
  const std::string bytes =
      phEncodePointCloud(threePoints(), PhPointCloudEncoding::Raw, true, true);
  ASSERT_EQ(bytes.size(), 8u + 3u * 20u);
  EXPECT_EQ(at<uint32_t>(bytes, 0), 3u);
  EXPECT_EQ(at<uint32_t>(bytes, 4), 20u);
  EXPECT_FLOAT_EQ(at<float>(bytes, 8), 1.0f);
  EXPECT_FLOAT_EQ(at<float>(bytes, 16), 3.0f);
  EXPECT_EQ(hex(bytes.substr(20, 4)), "FF0000FF"); // r g b a
  EXPECT_FLOAT_EQ(at<float>(bytes, 24), 0.25f);
  EXPECT_EQ(hex(bytes.substr(60, 4)), "0000FF00");
  // Positions alone.
  EXPECT_EQ(
      phEncodePointCloud(threePoints(), PhPointCloudEncoding::Raw, false, false)
          .size(),
      8u + 36u);
}

TEST(PhEncodePointCloud, PcdIsAFilePclReads) {
  const std::string bytes =
      phEncodePointCloud(threePoints(), PhPointCloudEncoding::Pcd, true, true);
  const std::string header = "# .PCD v0.7 - Point Cloud Data file format\n"
                             "VERSION 0.7\n"
                             "FIELDS x y z rgba intensity\n"
                             "SIZE 4 4 4 4 4\n"
                             "TYPE F F F U F\n"
                             "COUNT 1 1 1 1 1\n"
                             "WIDTH 3\n"
                             "HEIGHT 1\n"
                             "VIEWPOINT 0 0 0 1 0 0 0\n"
                             "POINTS 3\n"
                             "DATA binary\n";
  ASSERT_EQ(bytes.substr(0, header.size()), header);
  ASSERT_EQ(bytes.size(), header.size() + 60u);
  // Colour as PCL packs it: 0xAARRGGBB.
  EXPECT_EQ(at<uint32_t>(bytes, header.size() + 12), 0xFFFF0000u);
  EXPECT_EQ(at<uint32_t>(bytes, header.size() + 20 + 12), 0xFF00FF00u);
  EXPECT_EQ(at<uint32_t>(bytes, header.size() + 40 + 12), 0x000000FFu);
}

TEST(PhEncodePointCloud, PointCloud2IsTheRosMessage) {
  const std::string bytes = phEncodePointCloud(
      threePoints(), PhPointCloudEncoding::PointCloud2, true, false);
  PhCdrReader cdr(std::span(reinterpret_cast<const std::byte *>(bytes.data()),
                            bytes.size()));
  const PhRosHeader header = phReadRosHeader(cdr);
  EXPECT_EQ(header.timeNs, 2'500'000'000);
  EXPECT_EQ(header.frameId, "lidar");
  EXPECT_EQ(cdr.read<uint32_t>(), 1u); // height
  EXPECT_EQ(cdr.read<uint32_t>(), 3u); // width
  ASSERT_EQ(cdr.read<uint32_t>(), 4u); // fields
  const char *names[] = {"x", "y", "z", "rgb"};
  for (uint32_t i = 0; i < 4; ++i) {
    EXPECT_EQ(cdr.readString(), names[i]);
    EXPECT_EQ(cdr.read<uint32_t>(), 4u * i);       // offset
    EXPECT_EQ(cdr.read<uint8_t>(), i < 3 ? 7 : 6); // FLOAT32 / UINT32
    EXPECT_EQ(cdr.read<uint32_t>(), 1u);           // count
  }
  EXPECT_FALSE(cdr.read<bool>()); // is_bigendian
  EXPECT_EQ(cdr.read<uint32_t>(), 16u);
  EXPECT_EQ(cdr.read<uint32_t>(), 48u);
  const std::vector<uint8_t> data = cdr.readSequence<uint8_t>();
  ASSERT_EQ(data.size(), 48u);
  float y;
  std::memcpy(&y, data.data() + 16 + 4, 4);
  EXPECT_FLOAT_EQ(y, 0.5f);
  uint32_t rgb;
  std::memcpy(&rgb, data.data() + 16 + 12, 4);
  EXPECT_EQ(rgb, 0xFF00FF00u);
  EXPECT_TRUE(cdr.read<bool>()); // is_dense
  EXPECT_TRUE(cdr.ok());
}

TEST(PhEncodePointCloudNode, EncodesWhatComesIn) {
  PhEncodePointCloudNode node;
  node.setEncoding(PhPointCloudEncoding::Raw);
  node.findInput("pointCloud")
      ->setValue(PhVariant(std::make_shared<PhPointCloud>(threePoints())));
  node.process();
  EXPECT_EQ(node.findOutput("count")->value().toDouble(), 3.0);
  EXPECT_EQ(node.findOutput("size")->value().toDouble(), 8.0 + 36.0);
  EXPECT_EQ(node.findOutput("data")->value().toString().size(), 44u);
}
