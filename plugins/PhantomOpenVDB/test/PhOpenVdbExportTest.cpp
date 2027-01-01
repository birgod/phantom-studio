#include <PhEngine.hpp>
#include <os/PhFileSequence.hpp>
#include <render/PhSmokeRecord.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhFieldEmitterComponent3d.hpp>
#include <scene/3d/components/PhVolumeFieldComponent3d.hpp>
#include <scene/3d/components/physics/PhSimulationCacheComponent3d.hpp>
#include "PhOpenVdbCodec.hpp"
#include "PhOpenVdbSceneExporter.hpp"
#include "PhOpenVdbSmoke.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <openvdb/openvdb.h>

// Smoke of Phantom Studio's written to files, as OpenVDB reads them.
namespace {

namespace fs = std::filesystem;
using Size = std::array<uint32_t, 3>;

fs::path freshFolder() {
  const auto *test = ::testing::UnitTest::GetInstance()->current_test_info();
  const fs::path folder = fs::temp_directory_path() /
                          (std::string("PhOpenVdbExportTest_") + test->name());
  fs::remove_all(folder);
  fs::create_directories(folder);
  return folder;
}

openvdb::GridPtrVecPtr gridsIn(const fs::path &path) {
  openvdb::io::File file(path.string());
  file.open();
  return file.getGrids();
}
template <typename Grid = openvdb::FloatGrid>
typename Grid::Ptr gridIn(const fs::path &path, const std::string &name) {
  const auto grids = gridsIn(path);
  for (const auto &each : *grids)
    if (each->getName() == name)
      return openvdb::gridPtrCast<Grid>(each);
  return nullptr;
}

// What `smoke` and `warmth` say of each cell.
PhSmokeRecord recordOf(const Size &cells, uint32_t ratio, float cell,
                       const std::function<std::array<float, 4>(Size)> &smoke,
                       const std::function<float(Size)> &warmth) {
  PhSmokeRecord record;
  record.grid.smoke = cells;
  record.grid.flow = {cells[0] / ratio, cells[1] / ratio, cells[2] / ratio};
  record.grid.ratio = ratio;
  record.grid.flowCell = cell * float(ratio);
  const auto fill = [](const Size &size, std::vector<uint16_t> &into,
                       const auto &value) {
    for (uint32_t z = 0; z < size[2]; ++z)
      for (uint32_t y = 0; y < size[1]; ++y)
        for (uint32_t x = 0; x < size[0]; ++x)
          for (const float each : value(Size{x, y, z}))
            into.push_back(openvdb::math::half(each).bits());
  };
  fill(cells, record.smoke, smoke);
  const auto &flow = record.grid.flow;
  fill({flow[0] + 1, flow[1] + 1, flow[2] + 1}, record.flow, [&](Size at) {
    return std::array<float, 4>{9.0f, 9.0f, 9.0f, warmth(at)};
  });
  return record;
}

float densityAt(const Size &at) {
  // Nothing in a good part of it.
  return at[0] > 11 ? 0.0f
                    : 0.25f + float(at[0] + 2 * at[1] + 3 * at[2]) / 64.0f;
}

TEST(PhOpenVdbSmoke, EachCellIsWhereItWas) {
  const fs::path folder = freshFolder();
  const auto record = recordOf(
      {20, 12, 10}, 2, 0.1f,
      [](Size at) {
        const float much = densityAt(at);
        return std::array<float, 4>{much, much, much, much};
      },
      [](Size at) { return at[1] < 3 ? 1.5f + float(at[0]) : 0.0f; });
  PhMatrix4f world = PhMatrix4f::Identity();
  world(0, 3) = 5.0f;
  world(1, 3) = -2.0f;
  const std::string path = (folder / "one.vdb").string();
  std::string error;
  for (const bool packed : {false, true}) {
    const auto bytes = record.pack();
    const auto cells = packed ? *PhSmokeRecord::cellsOf(bytes) : record.cells();
    ASSERT_TRUE(phWriteSmokeVdb(path, &cells, world, error)) << error;
    const auto density = gridIn(path, "density");
    ASSERT_TRUE(density);
    EXPECT_EQ(density->getGridClass(), openvdb::GRID_FOG_VOLUME);
    EXPECT_EQ(density->activeVoxelCount(), 12u * 12 * 10);
    for (uint32_t z = 0; z < 10; ++z)
      for (uint32_t y = 0; y < 12; ++y)
        for (uint32_t x = 0; x < 20; ++x) {
          const float want = densityAt({x, y, z});
          EXPECT_NEAR(density->tree().getValue(openvdb::Coord(x, y, z)), want,
                      packed ? 0.01f : 1e-3f);
        }
    // The middle of the first cell.
    const auto first = density->indexToWorld(openvdb::Coord(0, 0, 0));
    EXPECT_NEAR(first.x(), 5.0 - 1.0 + 0.05, 1e-5);
    EXPECT_NEAR(first.y(), -2.0 - 0.6 + 0.05, 1e-5);
    EXPECT_NEAR(first.z(), -0.5 + 0.05, 1e-5);
    const auto warmth = gridIn(path, "temperature");
    ASSERT_TRUE(warmth);
    // Not the one cell more that the air has.
    EXPECT_EQ(warmth->activeVoxelCount(), 10u * 3 * 5);
    EXPECT_NEAR(warmth->tree().getValue(openvdb::Coord(4, 2, 4)), 5.5f,
                packed ? 0.05f : 1e-3f);
    EXPECT_NEAR(warmth->indexToWorld(openvdb::Coord(0, 0, 0)).x(), 4.1, 1e-5);
    // White says nothing.
    EXPECT_FALSE(gridIn<openvdb::Vec3SGrid>(path, "Cd"));
  }
  EXPECT_FALSE(fs::exists(path + ".part"));
  fs::remove_all(folder);
}

TEST(PhOpenVdbSmoke, ItsColourIsNotMultiplied) {
  const fs::path folder = freshFolder();
  const auto record = recordOf(
      {16, 8, 8}, 1, 0.1f,
      [](Size at) {
        const float much = at[0] < 4 ? 0.5f : at[0] < 8 ? 0.02f : 0.0f;
        return std::array<float, 4>{much * 0.25f, much, much * 2.0f, much};
      },
      [](Size) { return 0.0f; });
  const std::string path = (folder / "one.vdb").string();
  std::string error;
  const auto cells = record.cells();
  ASSERT_TRUE(phWriteSmokeVdb(path, &cells, PhMatrix4f::Identity(), error))
      << error;
  const auto color = gridIn<openvdb::Vec3SGrid>(path, "Cd");
  ASSERT_TRUE(color);
  for (const int x : {0, 5}) {
    const auto at = color->tree().getValue(openvdb::Coord(x, 3, 3));
    EXPECT_NEAR(at.x(), 0.25f, 2e-3f);
    EXPECT_NEAR(at.y(), 1.0f, 2e-3f);
    EXPECT_NEAR(at.z(), 2.0f, 4e-3f);
  }
  EXPECT_FALSE(gridIn(path, "temperature")); // nothing is warm
  // Read again, it is this program's, and stands as it did.
  PhVolumeContents contents;
  ASSERT_TRUE(PhOpenVdbCodec().describe(path, contents, error)) << error;
  EXPECT_EQ(contents.writtenBy, "Phantom Studio");
  ASSERT_EQ(contents.channels.size(), 2u);
  fs::remove_all(folder);
}

TEST(PhOpenVdbSmoke, ATurnedAndStretchedBoxStaysOne) {
  const fs::path folder = freshFolder();
  const auto record = recordOf(
      {8, 16, 8}, 1, 0.25f,
      [](Size) { return std::array<float, 4>{1, 1, 1, 1}; },
      [](Size) { return 0.0f; });
  const float angle = std::numbers::pi_v<float> / 6.0f;
  PhMatrix4f world = PhMatrix4f::Identity();
  Eigen::Matrix4f to = Eigen::Matrix4f::Identity();
  to.topLeftCorner<3, 3>() =
      Eigen::AngleAxisf(angle, Eigen::Vector3f(1, 2, 3).normalized())
          .toRotationMatrix() *
      Eigen::Vector3f(1.0f, 2.0f, 3.0f).asDiagonal();
  to.topRightCorner<3, 1>() = Eigen::Vector3f(1, 2, 3);
  world = PhMatrix4f(to);
  const std::string path = (folder / "one.vdb").string();
  std::string error;
  const auto cells = record.cells();
  ASSERT_TRUE(phWriteSmokeVdb(path, &cells, world, error)) << error;
  const auto density = gridIn(path, "density");
  ASSERT_TRUE(density);
  for (const Eigen::Vector3i &at :
       {Eigen::Vector3i(0, 0, 0), Eigen::Vector3i(7, 15, 7),
        Eigen::Vector3i(2, 9, 5)}) {
    const Eigen::Vector3f local =
        (at.cast<float>() + Eigen::Vector3f::Constant(0.5f)) * 0.25f -
        Eigen::Vector3f(1.0f, 2.0f, 1.0f);
    const Eigen::Vector3f want = (to * local.homogeneous()).head<3>();
    const auto is =
        density->indexToWorld(openvdb::Coord(at.x(), at.y(), at.z()));
    for (int i = 0; i < 3; ++i)
      EXPECT_NEAR(is[i], want[i], 1e-5);
  }
  fs::remove_all(folder);
}

TEST(PhOpenVdbSmoke, WhatCannotBeWrittenLeavesWhatWasThere) {
  const fs::path folder = freshFolder();
  std::string error;
  EXPECT_FALSE(phWriteSmokeVdb((folder / "no" / "one.vdb").string(), nullptr,
                               PhMatrix4f::Identity(), error));
  EXPECT_FALSE(error.empty());
  // Nothing at all is a file too, for the numbers to go on.
  error.clear();
  const std::string path = (folder / "none.vdb").string();
  ASSERT_TRUE(phWriteSmokeVdb(path, nullptr, PhMatrix4f::Identity(), error))
      << error;
  PhVolumeContents contents;
  ASSERT_TRUE(PhOpenVdbCodec().describe(path, contents, error)) << error;
  ASSERT_EQ(contents.channels.size(), 1u);
  EXPECT_EQ(contents.channels[0].name, "density");
  fs::remove_all(folder);
}

// ── Scenes ───────────────────────────────────────────────────────────────────

class PhOpenVdbExport : public ::testing::Test {
protected:
  static bool _isReady;
  static void SetUpTestSuite() { _isReady = PhEngine::instance().initialize(); }
  static void TearDownTestSuite() {
    if (_isReady)
      PhEngine::instance().finalize();
  }

  fs::path folder;
  PhScene3d scene;
  PhNode3d *root = nullptr;
  double now = 0.0;

  void SetUp() override {
    if (!_isReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    folder = freshFolder();
    root = scene.createNode("All");
  }
  void TearDown() override {
    std::error_code ignored;
    fs::remove_all(folder, ignored);
  }

  std::shared_ptr<PhVolumeFieldComponent3d> smoke(const char *name, float x) {
    auto *node = root->addChild(std::make_unique<PhNode3d>(name));
    auto field = std::make_shared<PhVolumeFieldComponent3d>();
    field->change(&PhVolumeSolver::Settings::cellSize, 2.0f / 32.0f, "test");
    node->addComponent(field);
    node->transform().setPosition({x, 0.0f, 0.0f});
    auto *from = root->addChild(std::make_unique<PhNode3d>("Emitter"));
    from->addComponent(std::make_shared<PhFieldEmitterComponent3d>());
    from->transform().setPosition({x, 0.0f, 0.0f});
    return field;
  }
  void step(int count) {
    for (int i = 0; i < count; ++i) {
      now += 1.0 / 60.0;
      scene.step(1.0 / 60.0);
      scene.advanceContent(now);
    }
  }
  std::shared_ptr<PhSimulationCacheComponent3d> record(int steps) {
    auto cache = std::make_shared<PhSimulationCacheComponent3d>();
    cache->setPath((folder / "all.phcache").string());
    cache->setMode(PhSimulationCacheMode::Record);
    root->addComponent(cache);
    scene.load();
    scene.start();
    step(steps);
    scene.stop();
    EXPECT_EQ(cache->status().severity, PhSeverity::Ok)
        << cache->status().message;
    return cache;
  }
  PhSceneExport3d write(const std::string &name) const {
    return PhOpenVdbSceneExporter().write(*root, (folder / name).string());
  }
  std::vector<std::string> files() const {
    std::vector<std::string> names;
    for (const auto &each : fs::directory_iterator(folder))
      if (each.path().extension() != ".phcache")
        names.push_back(each.path().filename().string());
    std::ranges::sort(names);
    return names;
  }
};
bool PhOpenVdbExport::_isReady = false;

using Names = std::vector<std::string>;

TEST_F(PhOpenVdbExport, TheSmokeAsItStands) {
  EXPECT_FALSE(write("one.vdb").done); // there is no field
  const auto field = smoke("Smoke", 3.0f);
  const auto before = write("one.vdb");
  EXPECT_FALSE(before.done);
  EXPECT_NE(before.error.find("Play the scene"), std::string::npos)
      << before.error;
  EXPECT_EQ(files(), Names{});
  scene.load();
  scene.start();
  step(40);

  const auto result = write("one.vdb");
  ASSERT_TRUE(result.done) << result.error;
  EXPECT_FALSE(result.rest);
  EXPECT_TRUE(result.leftOut.empty());
  EXPECT_EQ(files(), Names{"one.vdb"});
  const auto taken = PhSmokeRecord::take(field->solver(), 0.0);
  ASSERT_TRUE(taken);
  const auto density = gridIn(folder / "one.vdb", "density");
  ASSERT_TRUE(density);
  const auto &size = taken->grid.smoke;
  double most = 0.0, off = 0.0;
  for (uint32_t z = 0; z < size[2]; ++z)
    for (uint32_t y = 0; y < size[1]; ++y)
      for (uint32_t x = 0; x < size[0]; ++x) {
        openvdb::math::half much;
        much.setBits(
            taken->smoke[((size_t(z) * size[1] + y) * size[0] + x) * 4 + 3]);
        most = std::max(most, double(much));
        off = std::max(off, std::abs(double(much) -
                                     density->tree().getValue(openvdb::Coord(
                                         int(x), int(y), int(z)))));
      }
  EXPECT_GT(most, 0.05);
  EXPECT_LT(off, 6e-4); // that little is nothing
  const auto at = density->indexToWorld(openvdb::Coord(0, 0, 0));
  EXPECT_NEAR(at.x(), 3.0 - 1.0 + 1.0 / 32.0, 1e-5);
  EXPECT_TRUE(gridIn(folder / "one.vdb", "temperature"));
  // The one that was asked about is written over.
  EXPECT_TRUE(write("one.vdb").done);
  scene.stop();
}

TEST_F(PhOpenVdbExport, SeveralHaveAFileEach) {
  smoke("Left/Right", -2.0f);
  smoke("Smoke", 2.0f);
  smoke("smoke", 6.0f);
  scene.load();
  scene.start();
  step(20);
  ASSERT_TRUE(write("all.vdb").done);
  EXPECT_EQ(files(),
            (Names{"all-Left_Right.vdb", "all-Smoke.vdb", "all-smoke2.vdb"}));
  // Nobody was asked about these.
  const auto again = write("all.vdb");
  EXPECT_FALSE(again.done);
  EXPECT_NE(again.error.find("already"), std::string::npos) << again.error;
  scene.stop();
}

TEST_F(PhOpenVdbExport, ARecordingIsNumberedFiles) {
  smoke("Smoke", 1.0f);
  const auto cache = record(20);
  // Until it is the recording that is shown, there is only what is there now.
  EXPECT_FALSE(write("film.vdb").done);
  cache->setMode(PhSimulationCacheMode::PlayBack);
  const auto begun = write("film.vdb");
  ASSERT_TRUE(begun.done) << begun.error;
  ASSERT_TRUE(begun.rest);
  EXPECT_EQ(files(), Names{});

  // Given up, nothing is left of it.
  const auto stopped = begun.rest([](float part) { return part < 0.3f; });
  EXPECT_FALSE(stopped.done);
  EXPECT_EQ(files(), Names{});

  float last = 0.0f;
  const auto result = begun.rest([&](float part) {
    EXPECT_GE(part, last);
    last = part;
    return true;
  });
  ASSERT_TRUE(result.done) << result.error;
  EXPECT_EQ(last, 1.0f);
  EXPECT_NE(result.note.find("60 frames a second"), std::string::npos)
      << result.note;
  const auto written = files();
  ASSERT_GE(written.size(), 18u);
  EXPECT_LE(written.size(), 20u);
  EXPECT_EQ(written.front(), "film.0001.vdb");
  EXPECT_EQ(written.back(), std::format("film.{:04}.vdb", written.size()));
  EXPECT_EQ(
      PhFileSequence::of((folder / "film.0001.vdb").string()).files.size(),
      written.size());
  // It grows.
  double before = -1.0;
  for (const int number : {3, 9, 17}) {
    const auto density =
        gridIn(folder / std::format("film.{:04}.vdb", number), "density");
    ASSERT_TRUE(density);
    double sum = 0.0;
    for (auto it = density->cbeginValueOn(); it; ++it)
      sum += *it;
    EXPECT_GT(sum, before);
    before = sum;
  }
  // What is there would be mixed up with it.
  EXPECT_FALSE(write("film.vdb").done);
  EXPECT_FALSE(write("film.0005.vdb").done);
  EXPECT_EQ(files(), written);
}

TEST_F(PhOpenVdbExport, ARecordingHasItsOwnRate) {
  smoke("Smoke", 0.0f);
  auto cache = std::make_shared<PhSimulationCacheComponent3d>();
  cache->setPath((folder / "all.phcache").string());
  cache->setMode(PhSimulationCacheMode::Record);
  cache->setFrameRate(24.0f);
  root->addComponent(cache);
  scene.load();
  scene.start();
  step(70);
  scene.stop();
  cache->setMode(PhSimulationCacheMode::PlayBack);
  const auto begun = write("film.vdb");
  ASSERT_TRUE(begun.rest) << begun.error;
  const auto result = begun.rest({});
  ASSERT_TRUE(result.done) << result.error;
  EXPECT_NE(result.note.find(" 24 frames a second"), std::string::npos)
      << result.note;
  EXPECT_NEAR(double(files().size()), 28.0, 1.0);
}

} // namespace
