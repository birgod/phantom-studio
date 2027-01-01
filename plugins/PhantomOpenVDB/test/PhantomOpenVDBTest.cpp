#include <codec/PhCodecs.hpp>
#include <render/PhVolumeReel.hpp>
#include <resource/3d/PhVolumeResource.hpp>
#include "PhOpenVdbCodec.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <openvdb/openvdb.h>
#include <openvdb/tools/LevelSetSphere.h>

// Files as OpenVDB writes them, read back.
namespace {

namespace fs = std::filesystem;
using Kind = PhVolumeContents::Channel::Kind;
using Coord = openvdb::Coord;

class PhantomOpenVDB : public ::testing::Test {
protected:
  PhOpenVdbCodec codec;
  fs::path folder;

  void SetUp() override {
    openvdb::initialize();
    const auto *test = ::testing::UnitTest::GetInstance()->current_test_info();
    folder = fs::temp_directory_path() /
             (std::string("PhantomOpenVDBTest_") + test->name());
    fs::remove_all(folder);
    fs::create_directories(folder);
  }
  void TearDown() override { fs::remove_all(folder); }

  template <typename Grid = openvdb::FloatGrid>
  static typename Grid::Ptr
  grid(const std::string &name, double cell,
       const typename Grid::ValueType &background =
           openvdb::zeroVal<typename Grid::ValueType>()) {
    auto made = Grid::create(background);
    made->setName(name);
    made->setTransform(openvdb::math::Transform::createLinearTransform(cell));
    return made;
  }
  // What `value` says of each cell from `low` to `high`, both of it.
  static openvdb::FloatGrid::Ptr
  filled(const std::string &name, double cell, Coord low, Coord high,
         const std::function<float(Coord)> &value) {
    auto made = grid(name, cell);
    auto accessor = made->getAccessor();
    for (auto at = openvdb::CoordBBox(low, high).begin(); at; ++at)
      accessor.setValue(*at, value(*at));
    return made;
  }
  std::string write(const std::string &name, const openvdb::GridPtrVec &grids,
                    const openvdb::MetaMap &notes = {}) const {
    const std::string path = (folder / name).string();
    openvdb::io::File file(path);
    file.write(grids, notes);
    file.close();
    return path;
  }
  PhVolumeContents described(const std::string &path) const {
    PhVolumeContents contents;
    std::string error;
    EXPECT_TRUE(codec.describe(path, contents, error)) << error;
    return contents;
  }
  PhVolumeCells readOf(const std::string &path,
                       const PhVolumeRequest &request) const {
    PhVolumeCells cells;
    std::string error;
    EXPECT_TRUE(codec.read(path, request, cells, error)) << error;
    return cells;
  }
  // Of one wanted cell.
  template <typename T>
  static T at(const PhVolumeCells::Channel<T> &channel,
              const PhVolumeRequest &request, int x, int y, int z) {
    const size_t block = (size_t(z / 8) * request.blocks[1] + size_t(y / 8)) *
                             request.blocks[0] +
                         size_t(x / 8);
    const auto *cells = channel.find(block);
    return cells ? (*cells)[size_t(x % 8 + 8 * (y % 8 + 8 * (z % 8)))] : T{};
  }
};

TEST_F(PhantomOpenVDB, SaysWhatIsInAFile) {
  auto density =
      filled("density", 0.5, {-4, 0, 2}, {3, 9, 5}, [](Coord) { return 1.0f; });
  auto velocity = grid<openvdb::Vec3SGrid>("vel", 1.0);
  velocity->tree().setValue({0, 0, 0}, {1.0f, 2.0f, 3.0f});
  auto shape = openvdb::tools::createLevelSetSphere<openvdb::FloatGrid>(
      2.0f, {0.0f, 0.0f, 0.0f}, 0.25f);
  shape->setName("surface");
  openvdb::MetaMap notes;
  notes.insertMeta("creator", openvdb::StringMetadata("Houdini 21.0"));
  const auto contents =
      described(write("all.vdb", {density, velocity, shape}, notes));

  EXPECT_EQ(contents.writtenBy, "Houdini 21.0");
  ASSERT_EQ(contents.channels.size(), 3u);
  const auto called = [&](const std::string &name) {
    return *std::ranges::find(contents.channels, name,
                              &PhVolumeContents::Channel::name);
  };
  const auto smoke = called("density");
  EXPECT_EQ(smoke.kind, Kind::Number);
  EXPECT_FLOAT_EQ(smoke.cellSize, 0.5f);
  // Half a cell round the middles of the outermost.
  EXPECT_EQ(smoke.box.min, PhVector3f(-2.25f, -0.25f, 0.75f));
  EXPECT_EQ(smoke.box.max, PhVector3f(1.75f, 4.75f, 2.75f));
  EXPECT_EQ(called("vel").kind, Kind::Color);
  EXPECT_EQ(called("surface").kind, Kind::Shape);
}

TEST_F(PhantomOpenVDB, CellsOfItsOwnSizeAreTheFilesOwn) {
  // All different, and over the edges of the file's own blocks.
  const auto value = [](Coord at) {
    return float(1 + at.x() + 20 * at.y() + 400 * at.z()) / 8000.0f;
  };
  const std::string path =
      write("own.vdb",
            {filled("density", 0.1, {3, 5, 7}, {14, 16, 18},
                    [&](Coord at) { return value(at - Coord(3, 5, 7)); })});
  const auto box = described(path).channels[0].box;
  PhVolumeRequest request;
  request.corner = box.min;
  request.cellSize = 0.1f;
  request.blocks = {2, 2, 2};
  request.density = "density";
  const auto cells = readOf(path, request);
  for (int z = 0; z < 16; ++z)
    for (int y = 0; y < 16; ++y)
      for (int x = 0; x < 16; ++x)
        ASSERT_FLOAT_EQ(at(cells.density, request, x, y, z),
                        x < 12 && y < 12 && z < 12 ? value({x, y, z}) : 0.0f)
            << x << " " << y << " " << z;
  EXPECT_TRUE(cells.heat.at.empty());
  EXPECT_TRUE(cells.color.at.empty());
}

TEST_F(PhantomOpenVDB, CoarserCellsHaveTheMeanOfThoseInThem) {
  // Of every two one is full: a cell of two each way is half full, where a
  // look at one in it would find all or nothing.
  const std::string path = write(
      "fine.vdb",
      {filled("density", 0.1, {-16, -16, -16}, {15, 15, 15}, [](Coord at) {
        return (at.x() + at.y() + at.z()) % 2 ? 1.0f : 0.0f;
      })});
  PhVolumeRequest request;
  request.corner = described(path).channels[0].box.min;
  request.cellSize = 0.2f;
  request.blocks = {2, 2, 2};
  request.density = "density";
  const auto cells = readOf(path, request);
  for (int i = 0; i < 16; ++i)
    EXPECT_NEAR(at(cells.density, request, i, 15 - i, i / 2), 0.5f, 1e-5f);

  // Nothing is lost when what is there does not go up in whole cells.
  request.cellSize = 0.3f;
  const auto thirds = readOf(path, request);
  double all = 0.0;
  for (const auto &block : thirds.density.blocks)
    for (const float value : block)
      all += value;
  EXPECT_NEAR(all * 27.0, 32.0 * 32.0 * 32.0 / 2.0, 1.0);
}

TEST_F(PhantomOpenVDB, WhatIsAllOfOneValueIsThereToo) {
  auto density = grid("density", 1.0);
  // Kept as tiles, without a cell of their own.
  density->fill(openvdb::CoordBBox({0, 0, 0}, {63, 31, 31}), 0.5f);
  ASSERT_LT(density->tree().leafCount(), 64u);
  const std::string path = write("tiles.vdb", {density});
  PhVolumeRequest request;
  request.corner = described(path).channels[0].box.min;
  request.cellSize = 1.0f;
  request.blocks = {9, 5, 5};
  request.density = "density";
  const auto cells = readOf(path, request);
  EXPECT_EQ(cells.density.blocks.size(), 8u * 4u * 4u);
  EXPECT_FLOAT_EQ(at(cells.density, request, 0, 0, 0), 0.5f);
  EXPECT_FLOAT_EQ(at(cells.density, request, 63, 31, 31), 0.5f);
  EXPECT_FLOAT_EQ(at(cells.density, request, 64, 0, 0), 0.0f);
}

TEST_F(PhantomOpenVDB, AGridThatIsTurnedIsSampled) {
  auto density = filled("density", 1.0, {-10, -10, -10}, {10, 10, 10},
                        [](Coord) { return 1.0f; });
  auto turned = openvdb::math::Transform::createLinearTransform(0.1);
  turned->preRotate(0.785398, openvdb::math::Z_AXIS);
  density->setTransform(turned);
  const std::string path = write("turned.vdb", {density});
  const auto box = described(path).channels[0].box;
  // A square on its corner.
  EXPECT_NEAR(box.max.x(), 1.05f * std::sqrt(2.0f), 0.01f);
  EXPECT_NEAR(box.max.z(), 1.05f, 0.01f);
  PhVolumeRequest request;
  request.corner = PhVector3f(-1.6f, -1.6f, -1.6f);
  request.cellSize = 0.1f;
  request.blocks = {4, 4, 4};
  request.density = "density";
  const auto cells = readOf(path, request);
  EXPECT_NEAR(at(cells.density, request, 16, 16, 16), 1.0f, 1e-4f);
  EXPECT_NEAR(at(cells.density, request, 28, 16, 16), 1.0f, 1e-4f);
  EXPECT_EQ(at(cells.density, request, 27, 27, 16), 0.0f);
}

TEST_F(PhantomOpenVDB, WarmthOfOtherCellsFitsOnTheSmoke) {
  auto density = filled("density", 0.1, {0, 0, 0}, {15, 15, 15},
                        [](Coord) { return 1.0f; });
  // Three to two, so that none of them begin together for long.
  auto heat = filled("temperature", 0.15, {0, 0, 0}, {10, 10, 10},
                     [](Coord at) { return float(at.x()); });
  const std::string path = write("two.vdb", {density, heat});
  PhVolumeRequest request;
  request.corner = described(path).channels[0].box.min;
  request.cellSize = 0.1f;
  request.blocks = {2, 2, 2};
  request.density = "density";
  request.heat = "temperature";
  const auto cells = readOf(path, request);
  // It grows by one for each 0.15 m.
  for (const int x : {2, 5, 9, 13})
    EXPECT_NEAR(at(cells.heat, request, x, 8, 8), float(x) * 0.1f / 0.15f,
                0.01f);
}

TEST_F(PhantomOpenVDB, AShapeIsFullInside) {
  auto shape = openvdb::tools::createLevelSetSphere<openvdb::FloatGrid>(
      1.0f, {0.0f, 0.0f, 0.0f}, 0.05f);
  shape->setName("surface");
  const std::string path = write("shape.vdb", {shape});
  PhVolumeRequest request;
  request.corner = PhVector3f(-1.625f, -1.625f, -1.625f);
  request.cellSize = 0.05f;
  request.blocks = {8, 8, 8};
  request.density = "surface";
  const auto cells = readOf(path, request);
  EXPECT_FLOAT_EQ(at(cells.density, request, 32, 32, 32), 1.0f);
  EXPECT_FLOAT_EQ(at(cells.density, request, 32, 46, 32), 1.0f);
  EXPECT_FLOAT_EQ(at(cells.density, request, 32, 54, 32), 0.0f);
}

TEST_F(PhantomOpenVDB, TakesOtherKindsOfNumbers) {
  auto doubles = grid<openvdb::DoubleGrid>("doubles", 1.0);
  doubles->tree().setValue({1, 0, 0}, 0.25);
  auto whole = grid<openvdb::Int32Grid>("whole", 1.0);
  whole->tree().setValue({1, 0, 0}, 3);
  auto mask = grid<openvdb::MaskGrid>("mask", 1.0);
  mask->tree().setValueOn({1, 0, 0});
  auto flags = grid<openvdb::BoolGrid>("flags", 1.0);
  flags->tree().setValue({1, 0, 0}, true);
  flags->tree().setValue({2, 0, 0}, false);
  auto colors = grid<openvdb::Vec3DGrid>("Cd", 1.0);
  colors->tree().setValue({1, 0, 0}, {1.0, 0.5, 0.25});
  const std::string path =
      write("kinds.vdb", {doubles, whole, mask, flags, colors});
  EXPECT_EQ(described(path).channels.size(), 5u);
  PhVolumeRequest request;
  request.corner = PhVector3f(-0.5f, -0.5f, -0.5f);
  request.cellSize = 1.0f;
  for (const auto &[name, value] :
       {std::pair("doubles", 0.25f), std::pair("whole", 3.0f),
        std::pair("mask", 1.0f), std::pair("flags", 1.0f)}) {
    request.density = name;
    const auto cells = readOf(path, request);
    EXPECT_FLOAT_EQ(at(cells.density, request, 1, 0, 0), value) << name;
    EXPECT_FLOAT_EQ(at(cells.density, request, 2, 0, 0), 0.0f) << name;
  }
  request.color = "Cd";
  EXPECT_EQ(at(readOf(path, request).color, request, 1, 0, 0),
            PhVector3f(1.0f, 0.5f, 0.25f));
}

TEST_F(PhantomOpenVDB, WhatIsNoNumberIsNothing) {
  auto density = filled("density", 1.0, {0, 0, 0}, {3, 0, 0}, [](Coord at) {
    return at.x() == 0   ? NAN
           : at.x() == 1 ? INFINITY
           : at.x() == 2 ? -1.0f
                         : 1.0f;
  });
  const std::string path = write("odd.vdb", {density});
  PhVolumeRequest request;
  request.corner = PhVector3f(-0.5f, -0.5f, -0.5f);
  request.cellSize = 1.0f;
  request.density = "density";
  const auto cells = readOf(path, request);
  for (int x = 0; x < 3; ++x)
    EXPECT_EQ(at(cells.density, request, x, 0, 0), 0.0f);
  EXPECT_EQ(at(cells.density, request, 3, 0, 0), 1.0f);
}

TEST_F(PhantomOpenVDB, ABrokenFileSaysSo) {
  const auto isRefused = [&](const std::string &path) {
    PhVolumeContents contents;
    PhVolumeCells cells;
    PhVolumeRequest request;
    request.density = "density";
    std::string error, other;
    const bool described = codec.describe(path, contents, error);
    const bool isRead = codec.read(path, request, cells, other);
    return !isRead && !other.empty() && (described || !error.empty());
  };
  EXPECT_TRUE(isRefused((folder / "none.vdb").string()));
  std::ofstream(folder / "text.vdb") << "This is no volume at all.";
  EXPECT_TRUE(isRefused((folder / "text.vdb").string()));
  const std::string path = write(
      "cut.vdb", {filled("density", 1.0, {0, 0, 0}, {40, 40, 40},
                         [](Coord at) { return float(at.x()) * 0.37f; })});
  fs::resize_file(path, fs::file_size(path) / 2);
  EXPECT_TRUE(isRefused(path));
}

// ── As an asset ──────────────────────────────────────────────────────────────

TEST_F(PhantomOpenVDB, NumberedFilesAreOneVolume) {
  for (int i = 1; i <= 4; ++i)
    write(std::format("smoke.{:04}.vdb", i),
          {filled("density", 0.1, {0, 0, 0}, {i * 4, 3, 3},
                  [&](Coord) { return float(i); })});
  PhVolumeResource volume;
  // Any of them.
  ASSERT_TRUE(volume.loadSource((folder / "smoke.0003.vdb").string()));
  EXPECT_EQ(volume.frameCount(), 4);
  EXPECT_EQ(volume.problem(), "");
  EXPECT_EQ(volume.channels(), "density");
  volume.setFrameRate(8.0);
  EXPECT_DOUBLE_EQ(volume.duration(), 0.5);
  // The box that holds them all.
  const auto film = volume.film();
  EXPECT_NEAR(film->contents.channels[0].box.max.x(), 1.65f, 1e-4f);

  PhVolumeReel reel;
  PhVolumeReel::Plan plan;
  plan.files = film->files;
  plan.request.corner = film->contents.channels[0].box.min;
  plan.request.cellSize = 0.1f;
  plan.request.blocks = {3, 1, 1};
  plan.request.density = "density";
  reel.setPlan(plan);
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (!reel.frame(0, false, true) &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  EXPECT_TRUE(reel.frame(0));

  volume.load();
  volume.setSequence(false);
  volume.edited();
  EXPECT_EQ(volume.frameCount(), 1);
}

TEST_F(PhantomOpenVDB, TheAxisThatIsUpGoesByWhoWroteIt) {
  const auto isZUp = [&](const std::string &name, const std::string &writer) {
    openvdb::MetaMap notes;
    if (!writer.empty())
      notes.insertMeta("creator", openvdb::StringMetadata(writer));
    PhVolumeResource volume;
    EXPECT_TRUE(
        volume.loadSource(write(name,
                                {filled("density", 1.0, {0, 0, 0}, {1, 1, 1},
                                        [](Coord) { return 1.0f; })},
                                notes)));
    return volume.isZUp();
  };
  EXPECT_TRUE(isZUp("one.vdb", "Blender/OpenVDBWriter"));
  EXPECT_FALSE(isZUp("two.vdb", "Houdini 21.0"));
  EXPECT_FALSE(isZUp("three.vdb", ""));
}

TEST_F(PhantomOpenVDB, IsFoundByItsExtension) {
  EXPECT_NE(PhVolumeCodecFor("cloud.VDB"), nullptr);
  EXPECT_EQ(PhVolumeCodecFor("cloud.vtk"), nullptr);
  EXPECT_EQ(PhCodecPatterns("VolumeCodecInterface"), "*.vdb");
}

// ── Surfaces ─────────────────────────────────────────────────────────────────

struct Ball {
  float radius = 2.0f;
  PhVector3f middle{0.0f, 0.0f, 0.0f};
};
// That each point is on it, the faces are turned outwards, and it has no holes.
void expectBall(const PhVolumeSurface &surface, const Ball &ball, float off) {
  ASSERT_FALSE(surface.triangles.empty());
  ASSERT_EQ(surface.normals.size(), surface.positions.size());
  const Eigen::Vector3f middle = ball.middle.toEigen();
  for (size_t i = 0; i < surface.positions.size(); ++i) {
    const Eigen::Vector3f out = surface.positions[i].toEigen() - middle;
    EXPECT_NEAR(out.norm(), ball.radius, off);
    EXPECT_GT(surface.normals[i].toEigen().dot(out.normalized()), 0.97f);
  }
  double volume = 0.0;
  std::map<std::pair<uint32_t, uint32_t>, int> edges;
  for (size_t i = 0; i < surface.triangles.size(); i += 3) {
    std::array<Eigen::Vector3f, 3> at;
    for (size_t k = 0; k < 3; ++k) {
      const uint32_t a = surface.triangles[i + k];
      const uint32_t b = surface.triangles[i + (k + 1) % 3];
      at[k] = surface.positions[a].toEigen() - middle;
      ++edges[{a, b}];
      --edges[{b, a}];
    }
    volume += at[0].dot(at[1].cross(at[2])) / 6.0;
  }
  for (const auto &[edge, sides] : edges)
    ASSERT_EQ(sides, 0);
  const double r = ball.radius;
  EXPECT_NEAR(volume, 4.0 / 3.0 * 3.14159265 * r * r * r,
              4.0 * 3.15 * r * r * off);
}

TEST_F(PhantomOpenVDB, AShapeHasItsSurface) {
  auto ball = openvdb::tools::createLevelSetSphere<openvdb::FloatGrid>(
      2.0f, {1.0f, 3.0f, -2.0f}, 0.1f);
  ball->setName("surface");
  const std::string path = write("ball.vdb", {ball});
  PhVolumeSurfaceRequest request;
  request.channel = "surface";
  PhVolumeSurface surface;
  std::string error;
  Ball is{2.0f, {1.0f, 3.0f, -2.0f}};
  ASSERT_TRUE(codec.surface(path, request, surface, error)) << error;
  expectBall(surface, is, 0.02f);
  EXPECT_TRUE(surface.colors.empty());
  const size_t fine = surface.triangles.size();

  request.level = 0.15f;
  ASSERT_TRUE(codec.surface(path, request, surface, error)) << error;
  is.radius = 2.15f;
  expectBall(surface, is, 0.02f);
  // No further than the file knows: three cells.
  request.level = -5.0f;
  ASSERT_TRUE(codec.surface(path, request, surface, error)) << error;
  is.radius = 1.72f;
  expectBall(surface, is, 0.06f);

  request.level = 0.0f;
  request.maxCells = 12;
  ASSERT_TRUE(codec.surface(path, request, surface, error)) << error;
  is.radius = 2.0f;
  expectBall(surface, is, 0.12f);
  EXPECT_LT(surface.triangles.size() * 6, fine);

  request.maxCells = 512;
  request.simplify = 0.3f;
  ASSERT_TRUE(codec.surface(path, request, surface, error)) << error;
  EXPECT_LT(surface.triangles.size(), fine);
  EXPECT_GT(surface.triangles.size(), 100u);

  request.channel = "other";
  ASSERT_TRUE(codec.surface(path, request, surface, error)) << error;
  EXPECT_TRUE(surface.triangles.empty());
  EXPECT_FALSE(
      codec.surface((folder / "no.vdb").string(), request, surface, error));
  EXPECT_FALSE(error.empty());
}

TEST_F(PhantomOpenVDB, AMirroredShapeIsNotInsideOut) {
  auto ball = openvdb::tools::createLevelSetSphere<openvdb::FloatGrid>(
      2.0f, {0.0f, 0.0f, 0.0f}, 0.1f);
  ball->setName("surface");
  auto mirrored = ball->transform().copy();
  mirrored->postScale(openvdb::Vec3d(-1.0, 1.0, 1.0));
  ball->setTransform(mirrored);
  PhVolumeSurfaceRequest request;
  request.channel = "surface";
  PhVolumeSurface surface;
  std::string error;
  ASSERT_TRUE(codec.surface(write("ball.vdb", {ball}), request, surface, error))
      << error;
  expectBall(surface, {}, 0.02f);
}

TEST_F(PhantomOpenVDB, SmokeHasASurfaceWhereItIsThickEnough) {
  // 2 in the middle, 0 at 3 m.
  auto smoke =
      filled("density", 0.1, {-32, -32, -32}, {32, 32, 32}, [](Coord at) {
        const double away = at.asVec3d().length() * 0.1;
        return float(std::max(0.0, 2.0 - away * 2.0 / 3.0));
      });
  auto color = grid<openvdb::Vec3SGrid>("Cd", 0.1);
  color->denseFill(openvdb::CoordBBox({-32, -32, -32}, {-1, 32, 32}),
                   {1.0f, 0.25f, 0.0f}, true);
  const std::string path = write("smoke.vdb", {smoke, color});
  PhVolumeSurfaceRequest request;
  request.channel = "density";
  request.color = "Cd";
  request.level = 1.0f; // 1.5 m
  PhVolumeSurface surface;
  std::string error;
  for (const uint32_t cells : {512u, 30u}) {
    request.maxCells = cells;
    ASSERT_TRUE(codec.surface(path, request, surface, error)) << error;
    expectBall(surface, {1.5f, {}}, cells == 30u ? 0.05f : 0.02f);
    ASSERT_EQ(surface.colors.size(), surface.positions.size());
    for (size_t i = 0; i < surface.positions.size(); ++i) {
      const float x = surface.positions[i].x();
      if (std::abs(x + 0.05f) < 0.15f)
        continue;
      // What has no colour is white.
      EXPECT_NEAR(surface.colors[i].y(), x < 0.0f ? 0.25f : 1.0f, 1e-4f);
    }
  }
  request.level = 3.0f;
  ASSERT_TRUE(codec.surface(path, request, surface, error)) << error;
  EXPECT_TRUE(surface.triangles.empty());
}

} // namespace
