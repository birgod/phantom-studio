#include "PhIlda.hpp"

#include <graph/PhGraphPort.hpp>
#include <os/PhFile.hpp>
#include <render/PhDrawing.hpp>
#include "PhIldaPlayerNode.hpp"
#include "PhIldaResource.hpp"
#include "PhLaserNodes.hpp"
#include "PhLaserOutputResource.hpp"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kDark = 0x40, kLast = 0x80;

// Writes a file as the format says it is.
class Writer {
public:
  std::string bytes;

  Writer &part(int format, int count, int projector = 0) {
    bytes += "ILDA";
    bytes.append(3, '\0');
    put(format);
    bytes += std::string("Picture\0Phantom\0", 16);
    word(count);
    word(0);
    word(1);
    put(projector);
    put(0);
    return *this;
  }
  Writer &put(int value) {
    bytes += static_cast<char>(value);
    return *this;
  }
  Writer &word(int value) { return put(value >> 8 & 0xff).put(value & 0xff); }
  // Formats 0 and 1.
  Writer &indexed(int x, int y, int status, int index) {
    return word(x).word(y).put(status).put(index);
  }
  Writer &indexed3(int x, int y, int z, int status, int index) {
    return word(x).word(y).word(z).put(status).put(index);
  }
  // Formats 4 and 5.
  Writer &colored(int x, int y, int status, int r, int g, int b) {
    return word(x).word(y).put(status).put(b).put(g).put(r);
  }
  Writer &colored3(int x, int y, int z, int status, int r, int g, int b) {
    return word(x).word(y).word(z).put(status).put(b).put(g).put(r);
  }
};

// One dot for each frame, further to the right each time.
std::string dots(int frames, int projector = 0) {
  Writer file;
  for (int i = 0; i < frames; ++i)
    file.part(5, 1, projector).colored(i * 1000, 0, kLast, 255, 255, 255);
  return file.part(5, 0, projector).bytes;
}

PhLaserLines linesOf(const Writer &file, size_t frame = 0) {
  const PhIldaRead read = phReadIlda(file.bytes);
  EXPECT_TRUE(read.file) << read.why;
  return read.file ? read.file->lines(frame) : PhLaserLines{};
}

// A file that is gone again after.
class OnDisk {
public:
  std::string path;

  OnDisk(const std::string &name, const std::string &bytes)
      : path((std::filesystem::temp_directory_path() / name).string()) {
    PhFile file(path);
    EXPECT_TRUE(file.open(PhFile::WriteOnly) && file.write(bytes));
  }
  ~OnDisk() {
    std::error_code none;
    std::filesystem::remove(path, none);
  }
};

struct Player : PhIldaPlayerNode {
  using PhIldaPlayerNode::onStart;
  void pass(double seconds) {
    onUpdate(seconds);
    process();
  }
  double frame() { return findOutput("frame")->value().toDouble(); }
};

TEST(PhIlda, EachKindOfFrameIsReadAsTheSame) {
  Writer file;
  file.part(0, 3)
      .indexed3(-32768, 32767, 5, kDark, 0)
      .indexed3(0, 32767, -5, 0, 24)
      .indexed3(0, 0, 0, kLast, 24);
  file.part(1, 3)
      .indexed(-32768, 32767, kDark, 0)
      .indexed(0, 32767, 0, 24)
      .indexed(0, 0, kLast, 24);
  file.part(4, 3)
      .colored3(-32768, 32767, 5, kDark, 9, 9, 9)
      .colored3(0, 32767, -5, 0, 0, 255, 0)
      .colored3(0, 0, 0, kLast, 0, 255, 0);
  file.part(5, 3)
      .colored(-32768, 32767, kDark, 9, 9, 9)
      .colored(0, 32767, 0, 0, 255, 0)
      .colored(0, 0, kLast, 0, 255, 0);
  file.part(5, 0);
  const PhIldaRead read = phReadIlda(file.bytes);
  ASSERT_TRUE(read.file) << read.why;
  EXPECT_EQ(read.leftOut, "");
  ASSERT_EQ(read.file->frames.size(), 4u);
  for (size_t i = 0; i < 4; ++i) {
    const PhLaserLines lines = read.file->lines(i);
    ASSERT_EQ(lines.size(), 1u) << i;
    // Lit from the dark one on: the light is that of the way to a point.
    const std::vector<PhVector2f> way = {
        {-1.0f, 1.0f}, {0.0f, 1.0f}, {0.0f, 0.0f}};
    EXPECT_EQ(lines[0].points, way) << i;
    EXPECT_EQ(lines[0].colors,
              std::vector<PhColor>{PhColor(0.0f, 1.0f, 0.0f, 1.0f)});
    EXPECT_FALSE(lines[0].closed);
  }
  EXPECT_TRUE(read.file->lines(4).empty());
}

TEST(PhIlda, WithoutAPaletteItIsTheUsualOne) {
  // Some of the format's own table.
  const struct {
    int index, r, g, b;
  } some[] = {{0, 255, 0, 0},      {1, 255, 16, 0},     {15, 255, 240, 0},
              {16, 255, 255, 0},   {17, 224, 255, 0},   {23, 32, 255, 0},
              {24, 0, 255, 0},     {25, 0, 255, 36},    {30, 0, 255, 219},
              {31, 0, 255, 255},   {32, 0, 227, 255},   {39, 0, 28, 255},
              {40, 0, 0, 255},     {41, 32, 0, 255},    {47, 224, 0, 255},
              {48, 255, 0, 255},   {49, 255, 32, 255},  {55, 255, 224, 255},
              {56, 255, 255, 255}, {57, 255, 224, 224}, {63, 255, 32, 32},
              {64, 255, 255, 255}}; // and what is not in it
  for (const auto &one : some) {
    const PhIldaRead read =
        phReadIlda(Writer().part(1, 1).indexed(0, 0, 0, one.index).bytes);
    ASSERT_TRUE(read.file);
    const PhIldaFile::Point &point = read.file->points.front();
    EXPECT_EQ(point.r, one.r) << one.index;
    EXPECT_EQ(point.g, one.g) << one.index;
    EXPECT_EQ(point.b, one.b) << one.index;
  }
}

TEST(PhIlda, APaletteIsForWhatFollowsItAndForItsProjector) {
  Writer file;
  file.part(1, 1, 0).indexed(0, 0, 0, 1);
  file.part(2, 2, 0).put(1).put(2).put(3).put(4).put(5).put(6);
  file.part(1, 1, 0).indexed(0, 0, 0, 1);
  file.part(1, 1, 7).indexed(0, 0, 0, 1);
  file.part(2, 2, 0).put(1).put(2).put(3).put(7).put(8).put(9);
  file.part(1, 1, 0).indexed(0, 0, 0, 1);
  const auto read = phReadIlda(file.bytes).file;
  ASSERT_TRUE(read);
  ASSERT_EQ(read->points.size(), 4u);
  EXPECT_EQ(read->points[0].g, 16);
  EXPECT_EQ(read->points[1].g, 5);
  EXPECT_EQ(read->points[2].g, 16);
  EXPECT_EQ(read->points[3].g, 8);
  EXPECT_EQ(read->projectors(), (std::vector<int>{0, 7}));
  EXPECT_EQ(read->framesOf(0), (std::vector<size_t>{0, 1, 3}));
  EXPECT_EQ(read->framesOf(7), std::vector<size_t>{2});
}

TEST(PhIlda, WaitsAndPointsOnTheWayAreNotKept) {
  Writer file;
  // A square with ten points a side, and a wait of five at each corner.
  file.part(5, 1 + 4 * 15);
  file.colored(-10000, -10000, kDark, 0, 0, 0);
  const int corners[5][2] = {{-10000, -10000},
                             {10000, -10000},
                             {10000, 10000},
                             {-10000, 10000},
                             {-10000, -10000}};
  for (int side = 0; side < 4; ++side)
    for (int i = 1; i <= 15; ++i) {
      const int t = std::min(i, 10);
      file.colored(
          corners[side][0] + (corners[side + 1][0] - corners[side][0]) * t / 10,
          corners[side][1] + (corners[side + 1][1] - corners[side][1]) * t / 10,
          0, 255, 0, 0);
    }
  const PhLaserLines lines = linesOf(file);
  ASSERT_EQ(lines.size(), 1u);
  EXPECT_EQ(lines[0].points.size(), 4u);
  EXPECT_TRUE(lines[0].closed);
}

TEST(PhIlda, ACircleStaysOne) {
  Writer file;
  file.part(5, 1001).colored(20000, 0, kDark, 0, 0, 0);
  for (int i = 1; i <= 1000; ++i)
    file.colored(
        static_cast<int>(std::lround(20000.0 * std::cos(i * 0.00628318531))),
        static_cast<int>(std::lround(20000.0 * std::sin(i * 0.00628318531))), 0,
        255, 255, 255);
  const PhLaserLines lines = linesOf(file);
  ASSERT_EQ(lines.size(), 1u);
  EXPECT_TRUE(lines[0].closed);
  EXPECT_GT(lines[0].points.size(), 30u);
  EXPECT_LT(lines[0].points.size(), 200u);
  const float radius = 20000.0f / 32767.0f;
  const PhLaserPlan plan = phLaserPlan(lines, {}, {}, 100000);
  for (const PhLaserPoint &p : plan.points)
    if (p.isLit()) {
      EXPECT_NEAR(std::hypot(p.x, p.y), radius, 0.001f);
    }
}

TEST(PhIlda, ALightThatChangesAtACornerDoesSoThere) {
  Writer file;
  file.part(5, 3)
      .colored(-20000, 0, kDark, 0, 0, 0)
      .colored(0, 0, 0, 255, 0, 0)
      .colored(20000, 0, 0, 0, 0, 255);
  const PhLaserLines lines = linesOf(file);
  ASSERT_EQ(lines.size(), 1u);
  for (const PhLaserPoint &p : phLaserPlan(lines, {}, {}, 100000).points) {
    if (!p.isLit())
      continue;
    if (p.x < -0.001f) {
      EXPECT_FLOAT_EQ(p.r, 1.0f) << p.x;
    } else if (p.x > 0.025f) {
      EXPECT_FLOAT_EQ(p.b, 1.0f) << p.x;
    }
  }
}

TEST(PhIlda, DarkPointsPartTheLinesWhateverTheirColour) {
  Writer file;
  file.part(5, 7)
      .colored(-9000, 0, 0, 255, 0, 0) // no way to it: another frame's
      .colored(-6000, 0, 0, 255, 0, 0)
      .colored(-3000, 0, kDark, 255, 0, 0)
      .colored(0, 0, 0, 255, 0, 0)
      .colored(3000, 0, 0, 0, 0, 0) // black is dark as well
      .colored(6000, 0, kDark, 0, 0, 0)
      .colored(6000, 0, 0, 0, 255, 0); // a dot
  const PhLaserLines lines = linesOf(file);
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_NEAR(lines[0].points.front().x(), -9000.0f / 32767.0f, 1e-6f);
  EXPECT_NEAR(lines[0].points.back().x(), -6000.0f / 32767.0f, 1e-6f);
  EXPECT_NEAR(lines[1].points.front().x(), -3000.0f / 32767.0f, 1e-6f);
  EXPECT_NEAR(lines[1].points.back().x(), 0.0f, 1e-6f);
  EXPECT_EQ(lines[2].points.size(), 1u);
  EXPECT_EQ(lines[2].colors.front(), PhColor(0.0f, 1.0f, 0.0f, 1.0f));
}

TEST(PhIlda, WhatIsBrokenIsReadAsFarAsItGoes) {
  EXPECT_FALSE(phReadIlda("").file);
  EXPECT_FALSE(phReadIlda("<svg/>").file);
  EXPECT_FALSE(phReadIlda("ILDA").file);
  EXPECT_FALSE(phReadIlda(Writer().part(5, 0).bytes).file);
  const std::string whole = dots(5);
  for (size_t length = 0; length < whole.size(); ++length) {
    const PhIldaRead read = phReadIlda(whole.substr(0, length));
    EXPECT_EQ(read.file == nullptr, !read.why.empty()) << length;
    if (read.file)
      for (size_t i = 0; i < read.file->frames.size(); ++i)
        read.file->lines(i);
  }
  EXPECT_NE(phReadIlda(whole.substr(0, 100)).leftOut, "");
  // Without the part that says it is over, as many are.
  const PhIldaRead read = phReadIlda(whole.substr(0, whole.size() - 32));
  ASSERT_TRUE(read.file);
  EXPECT_EQ(read.leftOut, "");
  EXPECT_EQ(read.file->frames.size(), 5u);
  // Two files in one, and a kind of part there is not.
  const PhIldaRead more = phReadIlda(
      whole + Writer().part(3, 2).put(1).put(2).put(3).bytes + dots(2));
  ASSERT_TRUE(more.file);
  EXPECT_EQ(more.file->frames.size(), 7u);
  EXPECT_NE(more.leftOut, "");
}

TEST(PhIldaPlayer, PlaysRoundAndRoundAtItsRate) {
  const OnDisk disk("ph-ilda-loop.ild", dots(4));
  auto asset = std::make_shared<PhIldaResource>();
  asset->loadSource(disk.path);
  Player player;
  player.setAnimation(asset);
  player.setFrameRate(10.0f);
  player.onStart();
  player.process();
  ASSERT_EQ(asset->frameCount(), 4);
  EXPECT_EQ(asset->status().severity, PhSeverity::Ok);
  std::vector<int> seen;
  for (int i = 0; i < 9; ++i) {
    seen.push_back(static_cast<int>(player.frame()));
    player.pass(0.1);
  }
  EXPECT_EQ(seen, (std::vector<int>{0, 1, 2, 3, 0, 1, 2, 3, 0}));

  // Which one is chosen from outside.
  player.findInput("frame")->setValue(PhVariant(6.5));
  player.process();
  EXPECT_EQ(player.frame(), 2.0);
  player.setLoop(false);
  player.process();
  EXPECT_EQ(player.frame(), 3.0);
  player.findInput("frame")->setValue(PhVariant(-3.0));
  player.process();
  EXPECT_EQ(player.frame(), 0.0);
}

TEST(PhIldaPlayer, WithoutLoopItStaysOnTheLastAndSaysSoOnce) {
  const OnDisk disk("ph-ilda-once.ild", dots(3));
  auto asset = std::make_shared<PhIldaResource>();
  asset->loadSource(disk.path);
  Player player;
  player.setAnimation(asset);
  player.setFrameRate(10.0f);
  player.setLoop(false);
  player.onStart();
  player.process();
  const uint64_t before = player.findOutput("done")->revision();
  player.pass(0.25);
  EXPECT_EQ(player.frame(), 2.0);
  EXPECT_EQ(player.findOutput("done")->revision(), before);
  for (int i = 0; i < 5; ++i)
    player.pass(0.1);
  EXPECT_EQ(player.frame(), 2.0);
  EXPECT_EQ(player.findOutput("done")->revision(), before + 1);
  player.findInput("restart")->setValue(PhVariant(1));
  player.process();
  EXPECT_EQ(player.frame(), 0.0);
  player.pass(1.0);
  EXPECT_EQ(player.findOutput("done")->revision(), before + 2);
}

TEST(PhIldaPlayer, OfSeveralProjectorsItPlaysOne) {
  const OnDisk disk("ph-ilda-two.ild", dots(4, 0) + dots(2, 3));
  auto asset = std::make_shared<PhIldaResource>();
  asset->loadSource(disk.path);
  Player player;
  player.setAnimation(asset);
  player.setProjector(3);
  player.findInput("frame")->setValue(PhVariant(3.0));
  player.process();
  EXPECT_EQ(player.frame(), 1.0);
  EXPECT_EQ(asset->projectors(), "0, 3");
  player.setProjector(1);
  player.process();
  EXPECT_EQ(player.status().severity, PhSeverity::Warning);
  EXPECT_TRUE(
      player.findOutput("drawing")->value().getAs<PhDrawing>()->empty());

  // Whoever a file for one is for, it is seen.
  const OnDisk other("ph-ilda-one.ild", dots(2, 9));
  auto one = std::make_shared<PhIldaResource>();
  one->loadSource(other.path);
  player.setAnimation(one);
  player.process();
  EXPECT_EQ(player.status().severity, PhSeverity::Ok);
}

TEST(PhIldaPlayer, GoesToTheProjectorAsItIsInTheFile) {
  Writer file;
  file.part(5, 5)
      .colored(-32768, -32768, kDark, 0, 0, 0)
      .colored(32767, -32768, 0, 255, 0, 0)
      .colored(32767, 32767, 0, 255, 0, 0)
      .colored(-32768, 32767, 0, 255, 0, 0)
      .colored(-32768, -32768, kLast, 255, 0, 0);
  const OnDisk disk("ph-ilda-square.ild", file.bytes);
  auto asset = std::make_shared<PhIldaResource>();
  asset->loadSource(disk.path);
  Player player;
  player.setAnimation(asset);
  player.process();
  const auto drawing = player.findOutput("drawing")->value().getAs<PhDrawing>();
  ASSERT_TRUE(drawing);

  auto device = std::make_shared<PhLaserOutputResource>();
  device->setSize({1.0f, 1.0f});
  PhLaserSendNode send;
  send.setDevice(device);
  send.findInput("drawing")->setValue(PhVariant(drawing));
  send.process();
  const auto plan = device->plan();
  EXPECT_EQ(plan->lines, 1u);
  float least = 1.0f, most = -1.0f;
  for (const PhLaserPoint &p : plan->points) {
    if (!p.isLit())
      continue;
    least = std::min({least, p.x, p.y});
    most = std::max({most, p.x, p.y});
    // On the edge, all of it, and red.
    EXPECT_NEAR(std::max(std::abs(p.x), std::abs(p.y)), 1.0f, 1e-4f);
    EXPECT_FLOAT_EQ(p.r, 1.0f);
    EXPECT_FLOAT_EQ(p.g, 0.0f);
  }
  EXPECT_NEAR(least, -1.0f, 1e-4f);
  EXPECT_NEAR(most, 1.0f, 1e-4f);
}

TEST(PhIldaPlayer, AFileThatIsNoneSaysWhy) {
  const OnDisk disk("ph-ilda-none.ild", "nothing of the kind");
  auto asset = std::make_shared<PhIldaResource>();
  asset->loadSource(disk.path);
  Player player;
  player.process();
  EXPECT_EQ(player.status().severity, PhSeverity::Info);
  player.setAnimation(asset);
  player.process();
  EXPECT_EQ(player.status().severity, PhSeverity::Error);
  EXPECT_EQ(player.status().message, asset->status().message);
  EXPECT_EQ(asset->frameCount(), 0);
}

} // namespace
