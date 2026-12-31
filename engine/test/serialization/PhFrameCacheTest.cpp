#include <serialization/PhFrameCache.hpp>

#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "../PhTestDirectories.hpp"
#include <gtest/gtest.h>

// Frames of many things in one file: what goes in comes out, in whatever order
// it is asked for.
namespace {

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

constexpr double kStep = 1.0 / 60.0;

Bytes bytesOf(const std::vector<int32_t> &numbers) {
  Bytes bytes(numbers.size() * 4);
  if (!bytes.empty())
    std::memcpy(bytes.data(), numbers.data(), bytes.size());
  return bytes;
}

// Forty points on their way, of which more come and some go.
Bytes moving(size_t frame) {
  std::vector<int32_t> numbers;
  const size_t count = frame % 50 == 7 ? 3 : 40 + frame / 20;
  for (size_t i = 0; i < count; ++i)
    for (int axis = 0; axis < 3; ++axis)
      numbers.push_back(static_cast<int32_t>(
          65536.0 * (double(i) - 20.0 +
                     std::sin(double(frame) * 0.05 + double(i + axis)))));
  return bytesOf(numbers);
}

Bytes noise(size_t frame) {
  std::mt19937 random(static_cast<uint32_t>(frame));
  Bytes bytes(frame % 3 == 0 ? 0 : 100 + frame);
  for (uint8_t &byte : bytes)
    byte = static_cast<uint8_t>(random());
  return bytes;
}

bool same(std::span<const uint8_t> is, const Bytes &wanted) {
  return std::equal(is.begin(), is.end(), wanted.begin(), wanted.end());
}

constexpr size_t kFrames = 200;
constexpr size_t kLate = 90; // when the third comes

void write(const std::string &path) {
  PhFrameCacheWriter writer(path);
  const size_t points = writer.addTrack({"a", "/A", "Points", 3});
  const size_t blob = writer.addTrack({"b", "/B", "Blob", 0});
  size_t late = 0;
  for (size_t i = 0; i < kFrames; ++i) {
    std::vector<PhFrameCacheWriter::Part> parts;
    parts.push_back({blob, noise(i), {}, 0});
    if (i % 11 != 5)
      parts.push_back({points, {}, [i](Bytes &out) { out = moving(i); }, 500});
    if (i == kLate)
      late = writer.addTrack({"c", "/C", "Points", 3});
    if (i >= kLate)
      parts.push_back({late, moving(i + 1), {}, 0});
    ASSERT_TRUE(writer.add(double(i) * kStep, std::move(parts)));
  }
  ASSERT_TRUE(writer.finish()) << writer.error();
  EXPECT_EQ(writer.frameCount(), kFrames);
}

void expectFrame(PhFrameCacheReader &reader, size_t i, bool isBackwards) {
  const auto frame = reader.frame(i, true, isBackwards);
  ASSERT_TRUE(frame);
  EXPECT_TRUE(same(frame.of(0), i % 11 == 5 ? Bytes{} : moving(i))) << i;
  EXPECT_TRUE(same(frame.of(1), noise(i))) << i;
  EXPECT_TRUE(same(frame.of(2), i < kLate ? Bytes{} : moving(i + 1))) << i;
  EXPECT_TRUE(frame.of(3).empty());
}

} // namespace

TEST(PhFrameCache, WhatGoesInComesOut) {
  const std::string path = phTestFile("deep/down/all.phcache").string();
  write(path);
  std::string error;
  const auto reader = PhFrameCacheReader::open(path, &error);
  ASSERT_TRUE(reader) << error;
  ASSERT_EQ(reader->tracks().size(), 3u);
  EXPECT_EQ(reader->tracks()[1].id, "b");
  EXPECT_EQ(reader->tracks()[1].name, "/B");
  EXPECT_EQ(reader->tracks()[2].kind, "Points");
  EXPECT_EQ(reader->tracks()[2].stride, 3u);
  ASSERT_EQ(reader->frameCount(), kFrames);
  EXPECT_DOUBLE_EQ(reader->duration(), double(kFrames - 1) * kStep);
  for (size_t i = 0; i < kFrames; ++i)
    expectFrame(*reader, i, false);
  for (size_t i = kFrames; i-- > 0;)
    expectFrame(*reader, i, true);
  std::mt19937 random(5);
  for (int i = 0; i < 60; ++i)
    expectFrame(*reader, random() % kFrames, i % 2 == 0);
  EXPECT_FALSE(reader->frame(kFrames, true));
}

TEST(PhFrameCache, KnowsWhichFrameIsOfAMoment) {
  const std::string path = phTestFile("times.phcache").string();
  {
    PhFrameCacheWriter writer(path);
    const size_t track = writer.addTrack({"a", "", "Blob", 0});
    for (const double at : {0.0, 0.1, 0.25, 0.9})
      ASSERT_TRUE(writer.add(at, {{track, {1, 2}, {}, 0}}));
    EXPECT_FALSE(writer.add(0.9, {})) << "no later than the last";
    EXPECT_FALSE(writer.add(1.0, {{7, {1}, {}, 0}})) << "no such track";
    ASSERT_TRUE(writer.finish());
  }
  const auto reader = PhFrameCacheReader::open(path);
  ASSERT_TRUE(reader);
  EXPECT_EQ(reader->frameAt(-1.0), 0u);
  EXPECT_EQ(reader->frameAt(0.05), 0u);
  EXPECT_EQ(reader->frameAt(0.1), 1u);
  EXPECT_EQ(reader->frameAt(0.1 - 1e-9), 1u) << "but for a rounding";
  EXPECT_EQ(reader->frameAt(0.5), 2u);
  EXPECT_EQ(reader->frameAt(9.0), 3u);
}

// One that is played to the end and round goes on from the beginning, and the
// frame after is there with each.
TEST(PhFrameCache, ReadsAheadWithoutBeingAsked) {
  const std::string path = phTestFile("ahead.phcache").string();
  write(path);
  const auto reader = PhFrameCacheReader::open(path);
  ASSERT_TRUE(reader);
  PhFrameCacheReader::Frame next;
  for (const size_t from : {size_t(0), kFrames - 1}) {
    ASSERT_TRUE(reader->frame(from, true, false, true, &next));
    EXPECT_EQ(bool(next), from == 0);
    const size_t later = (from + 40) % kFrames;
    for (int i = 0; i < 200 && !reader->frame(from, false, false, true); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    bool isThere = false;
    for (int i = 0; i < 400 && !isThere; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      // Asking for it would have it read: a moment is all that is given.
      isThere = bool(reader->frame(later, false, false, true));
      if (!isThere)
        reader->frame(from, false, false, true);
    }
    EXPECT_TRUE(isThere) << from;
  }
}

TEST(PhFrameCache, WhatMovesLittleTakesLittleRoom) {
  const std::string path = phTestFile("small.phcache").string();
  PhFrameCacheWriter writer(path);
  const size_t track = writer.addTrack({"a", "", "Points", 3});
  std::vector<double> place(3000), speed(3000);
  std::mt19937 random(3);
  std::uniform_real_distribution<double> any(-1.0, 1.0);
  for (size_t i = 0; i < place.size(); ++i) {
    place[i] = any(random) * 5.0;
    speed[i] = any(random) * 2.0; // metres a second
  }
  for (int frame = 0; frame < 120; ++frame) {
    std::vector<int32_t> numbers;
    for (size_t i = 0; i < place.size(); ++i) {
      place[i] += speed[i] * kStep;
      speed[i] += any(random) * 0.2;
      numbers.push_back(static_cast<int32_t>(std::lround(place[i] * 65536)));
    }
    ASSERT_TRUE(writer.add(frame * kStep, {{track, bytesOf(numbers), {}, 0}}));
  }
  ASSERT_TRUE(writer.finish());
  EXPECT_EQ(writer.rawBytes(), 120u * 3000u * 4u);
  const double part = double(fs::file_size(path)) / double(writer.rawBytes());
  RecordProperty("part", std::to_string(part));
  EXPECT_LT(part, 0.5);
}

TEST(PhFrameCache, NothingIsThereUntilItIsFinished) {
  const fs::path path = phTestFile("late.phcache");
  {
    PhFrameCacheWriter writer(path.string());
    const size_t track = writer.addTrack({"a", "", "Blob", 0});
    ASSERT_TRUE(writer.add(0.0, {{track, {1, 2, 3}, {}, 0}}));
    EXPECT_FALSE(fs::exists(path));
  }
  EXPECT_FALSE(fs::exists(path));
  EXPECT_TRUE(fs::is_empty(path.parent_path())) << "nor is a part of it";
  write(path.string());
  const auto size = fs::file_size(path);
  {
    // One that is given up leaves the one before.
    PhFrameCacheWriter writer(path.string());
    ASSERT_TRUE(writer.add(0.0, {}));
  }
  EXPECT_EQ(fs::file_size(path), size);
  PhFrameCacheWriter empty(phTestFile("empty.phcache").string());
  EXPECT_FALSE(empty.finish());
  EXPECT_FALSE(empty.error().empty());
}

TEST(PhFrameCache, ADamagedFileIsNoneAndDoesNoHarm) {
  std::string error;
  EXPECT_FALSE(
      PhFrameCacheReader::open(phTestFile("nowhere.phcache").string(), &error));
  EXPECT_FALSE(error.empty());

  const fs::path path = phTestFile("whole.phcache");
  write(path.string());
  std::ifstream in(path, std::ios::binary);
  const std::string whole((std::istreambuf_iterator<char>(in)), {});
  in.close();
  const fs::path broken = phTestFile("broken.phcache");
  const auto put = [&](const std::string &bytes) {
    std::ofstream(broken, std::ios::binary | std::ios::trunc) << bytes;
  };
  for (const size_t length :
       {size_t(0), size_t(5), size_t(30), whole.size() / 2, whole.size() - 1}) {
    put(whole.substr(0, length));
    EXPECT_FALSE(PhFrameCacheReader::open(broken.string(), &error)) << length;
  }
  // Wherever something is not as it was: it opens or it does not, and what is
  // read is right or said to be damaged.
  std::mt19937 random(9);
  for (int i = 0; i < 150; ++i) {
    std::string bytes = whole;
    // The index is at the end, and small.
    const size_t at = i % 2 == 0 ? random() % bytes.size()
                                 : bytes.size() - 1 - random() % 400;
    bytes[at] = static_cast<char>(bytes[at] ^ (1 << (random() % 8)));
    put(bytes);
    const auto reader = PhFrameCacheReader::open(broken.string());
    if (!reader)
      continue;
    for (size_t frame = 0; frame < reader->frameCount(); frame += 25)
      (void)reader->frame(frame, true).of(0);
  }
}
