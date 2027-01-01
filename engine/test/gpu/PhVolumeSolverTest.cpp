#include <PhEngine.hpp>
#include <core/PhByteArray.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuBuffer.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhGpuPoints.hpp>
#include <render/PhMeshSurfaceTable.hpp>
#include <render/PhVolumeSolver.hpp>
#include <resource/3d/PhMesh3dResource.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <numbers>
#include <tuple>
#include <utility>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

namespace {

using Settings = PhVolumeSolver::Settings;
using Source = PhVolumeSolver::Source;
using Cell = PhVolumeSolver::Cell;

// 32 cells of smoke and 16 of the flow each way, in a box of 2 metres. Nothing
// is lost on the way.
Settings small() {
  Settings settings;
  settings.cellSize = 1.0f / 16.0f;
  settings.cooling = 0.0f;
  settings.fading = 0.0f;
  return settings;
}

PhMatrix4f at(float x, float y, float z) {
  Eigen::Matrix4f matrix = Eigen::Matrix4f::Identity();
  matrix.block<3, 1>(0, 3) = Eigen::Vector3f(x, y, z);
  return PhMatrix4f(matrix);
}

struct Whole {
  double sum = 0.0;
  Eigen::Vector3d middle = Eigen::Vector3d::Zero(); // in metres
};

class PhVolumeSolverTest : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    device = PhEngine::instance().getSubsystem<PhGpuServer>().device();
    if (!device || !PhVolumeSolver::isSupported(*device))
      GTEST_SKIP() << "no GPU that writes such 3D textures";
  }

  PhGpuDevice *device = nullptr;
  PhVolumeSolver solver;

  void run(double seconds, std::vector<Source> sources = {}) {
    solver.moveTo(seconds);
    while (solver.behind() > 0)
      ASSERT_TRUE(solver.prepare(sources, 16));
  }

  std::unique_ptr<PhGpuBuffer> pointed;
  // A source round each of them.
  Source round(const std::vector<PhGpuPoint> &points) {
    pointed = device->newBuffer();
    pointed->setType(PhGpuBufferType::Storage);
    pointed->setSize(uint32_t(points.size() * sizeof(PhGpuPoint)));
    EXPECT_TRUE(pointed->create());
    EXPECT_TRUE(pointed->update(
        PhByteArray(reinterpret_cast<const uint8_t *>(points.data()),
                    points.size() * sizeof(PhGpuPoint))));
    Source source;
    source.shape = Source::Shape::Points;
    source.points = pointed.get();
    source.layout = PhPointLayout::Full;
    source.count = uint32_t(points.size());
    source.heat = 0.0f;
    return source;
  }

  void waitForGpu() { device->acquireCommandBuffer()->submit(true); }

  Whole whole() const {
    const auto cells = solver.readSmoke();
    const auto &grid = solver.grid();
    const auto &n = grid.smoke;
    const double size = grid.flowCell / grid.ratio;
    Whole whole;
    for (size_t i = 0; i < cells.size(); ++i) {
      const Eigen::Vector3d place(double(i % n[0]) + 0.5 - 0.5 * n[0],
                                  double(i / n[0] % n[1]) + 0.5 - 0.5 * n[1],
                                  double(i / n[0] / n[1]) + 0.5 - 0.5 * n[2]);
      whole.sum += cells[i][3] * size * size * size;
      whole.middle += cells[i][3] * size * size * size * size * place;
    }
    if (whole.sum > 0.0)
      whole.middle /= whole.sum;
    return whole;
  }

  Cell flowAt(const std::vector<Cell> &flow, uint32_t x, uint32_t y,
              uint32_t z) const {
    const auto &n = solver.grid().flow;
    return flow[x + (n[0] + 1) * (y + size_t{n[1] + 1} * z)];
  }

  // How much air comes from nowhere or goes there, per second: the root of
  // the mean square over the cells.
  double unsolved() const {
    const auto flow = solver.readFlow();
    const auto &n = solver.grid().flow;
    double sum = 0.0;
    for (uint32_t z = 0; z < n[2]; ++z)
      for (uint32_t y = 0; y < n[1]; ++y)
        for (uint32_t x = 0; x < n[0]; ++x) {
          const Cell here = flowAt(flow, x, y, z);
          const double gain = (flowAt(flow, x + 1, y, z)[0] - here[0] +
                               flowAt(flow, x, y + 1, z)[1] - here[1] +
                               flowAt(flow, x, y, z + 1)[2] - here[2]) /
                              solver.grid().flowCell;
          sum += gain * gain;
        }
    return std::sqrt(sum / (double(n[0]) * n[1] * n[2]));
  }
};

bool PhVolumeSolverTest::_engineReady = false;

} // namespace

TEST(PhVolumeGrid, CoversTheBoxWithCubes) {
  Settings settings;
  settings.size = {2.0f, 1.0f, 0.55f};
  settings.cellSize = 0.05f;
  settings.flowRatio = 2;
  const auto grid = PhVolumeSolver::gridOf(settings);
  EXPECT_EQ(grid.flow, (std::array<uint32_t, 3>{20, 10, 6}));
  EXPECT_EQ(grid.smoke, (std::array<uint32_t, 3>{40, 20, 12}));
  EXPECT_FLOAT_EQ(grid.flowCell, 0.1f);
  EXPECT_NEAR(grid.size().z(), 0.6f, 1e-5f);
}

TEST(PhVolumeGrid, HasNoMoreCellsThanThereMayBe) {
  for (const uint32_t ratio : {0u, 1u, 2u, 3u, 9u}) {
    Settings settings;
    settings.size = {100.0f, 10.0f, 0.0f};
    settings.cellSize = 0.0f;
    settings.flowRatio = ratio;
    const auto grid = PhVolumeSolver::gridOf(settings);
    EXPECT_LE(grid.smoke[0], PhVolumeSolver::MaxCells) << ratio;
    EXPECT_GE(grid.smoke[0], PhVolumeSolver::MaxCells - 4) << ratio;
    EXPECT_GE(grid.flow[2], 1u) << ratio;
    EXPECT_GE(grid.size().x(), 99.9f) << ratio;
  }
}

// Twice as fine along a narrow box, and no more cells than in a cube.
TEST(PhVolumeGrid, IsFinerNearSmokeAlone) {
  for (const uint32_t ratio : {1u, 2u, 3u}) {
    Settings settings;
    settings.cellSize = 0.0f;
    settings.flowRatio = ratio;
    settings.size = {1.0f, 4.0f, 1.0f};
    EXPECT_LE(PhVolumeSolver::gridOf(settings).smoke[1],
              PhVolumeSolver::MaxCells);
    settings.onlyNearSmoke = true;
    for (const PhVector3f &size :
         {PhVector3f(1.0f, 4.0f, 1.0f), PhVector3f(2.0f, 2.0f, 2.0f),
          PhVector3f(0.01f, 9.0f, 0.01f), PhVector3f(3.0f, 2.0f, 1.0f)}) {
      settings.size = size;
      const auto cells = PhVolumeSolver::gridOf(settings).smoke;
      const auto longest = std::ranges::max(cells);
      EXPECT_LE(longest, PhVolumeSolver::MaxCellsNearSmoke) << ratio;
      EXPECT_GE(longest, PhVolumeSolver::MaxCells - 4) << ratio;
      // A row more each way, where it does not come out even.
      EXPECT_LE(double(cells[0]) * cells[1] * cells[2],
                std::pow(PhVolumeSolver::MaxCells, 3.0) * 1.1)
          << ratio;
    }
    settings.size = {1.0f, 4.0f, 1.0f};
    EXPECT_GE(PhVolumeSolver::gridOf(settings).smoke[1],
              PhVolumeSolver::MaxCells * 3 / 2);
  }
}

TEST_F(PhVolumeSolverTest, BeginsWithStillClearAir) {
  solver.setSettings(small());
  EXPECT_EQ(solver.smoke(), nullptr);
  ASSERT_TRUE(solver.prepare({}));
  ASSERT_NE(solver.smoke(), nullptr);
  const auto isNone = [](const Cell &cell) { return cell == Cell{}; };
  EXPECT_TRUE(std::ranges::all_of(solver.readSmoke(), isNone));
  EXPECT_TRUE(std::ranges::all_of(solver.readFlow(), isNone));
}

// The pressure takes away what the source blows into nowhere: the more rounds
// it gets, the more of it.
TEST_F(PhVolumeSolverTest, TheAirGoesRound) {
  Source source;
  source.shape = Source::Shape::Box;
  source.velocity = {1.0f, 0.5f, 0.0f};
  source.grip = 1000.0f;
  for (const bool closed : {false, true}) {
    std::vector<double> left;
    for (const uint32_t rounds : {0u, 10u, 40u, 640u}) {
      Settings settings = small();
      settings.pressureRounds = rounds;
      settings.closed = closed;
      settings.lift = 0.0f;
      solver.clear();
      solver.setSettings(settings);
      run(PhVolumeSolver::Step, {source});
      left.push_back(unsolved());
    }
    EXPECT_GT(left[0], 0.5) << closed;
    EXPECT_LT(left[1], left[0] * 0.5) << closed;
    EXPECT_LT(left[2], left[1] * 0.5) << closed;
    EXPECT_LT(left[3], left[0] * 0.005) << closed;
  }
}

// They are run two at a time, and an odd one by itself.
TEST_F(PhVolumeSolverTest, EachRoundOfThePressureHelps) {
  Source source;
  source.velocity = {1.0f, 0.5f, 0.0f};
  source.grip = 1000.0f;
  double last = 1e9;
  for (uint32_t rounds = 0; rounds < 7; ++rounds) {
    Settings settings = small();
    settings.pressureRounds = rounds;
    settings.lift = 0.0f;
    solver.clear();
    solver.setSettings(settings);
    run(PhVolumeSolver::Step, {source});
    const double left = unsolved();
    EXPECT_LT(left, last * 0.98) << rounds;
    last = left;
  }
}

TEST_F(PhVolumeSolverTest, NoAirGoesThroughAWall) {
  Settings settings = small();
  settings.closed = true;
  solver.setSettings(settings);
  Source source;
  source.halfSize = {0.9f, 0.9f, 0.9f};
  source.velocity = {3.0f, 2.0f, 1.0f};
  source.grip = 100.0f;
  run(0.5, {source});
  const auto flow = solver.readFlow();
  const auto &n = solver.grid().flow;
  float through = 0.0f, inside = 0.0f;
  for (uint32_t a = 0; a < n[1]; ++a)
    for (uint32_t b = 0; b < n[2]; ++b) {
      for (const uint32_t end : {0u, n[0]}) {
        through = std::max(through, std::abs(flowAt(flow, end, a, b)[0]));
        through = std::max(through, std::abs(flowAt(flow, a, end, b)[1]));
        through = std::max(through, std::abs(flowAt(flow, a, b, end)[2]));
      }
      inside = std::max(inside, std::abs(flowAt(flow, n[0] / 2, a, b)[0]));
    }
  EXPECT_EQ(through, 0.0f);
  EXPECT_GT(inside, 0.5f);
}

TEST_F(PhVolumeSolverTest, AsMuchComesInAsTheSourceLetsIn) {
  Settings settings = small();
  settings.lift = 0.0f;
  solver.setSettings(settings);
  Source source;
  source.shape = Source::Shape::Box;
  source.density = 2.0f;
  run(0.5, {source});
  const double in = whole().sum;
  // A half float rounds each of the 30 steps.
  EXPECT_NEAR(in, 2.0 * 0.5 * 0.125, 0.125 * 0.005);
  // And in still air it stays, all of it.
  run(3.0);
  EXPECT_EQ(whole().sum, in);
}

// Stirred in a closed box, most of it does: what is drawn out into wisps finer
// than the cells is lost, or found, in between them.
TEST_F(PhVolumeSolverTest, StirredSmokeStaysAboutAsMuch) {
  Settings settings = small();
  settings.closed = true;
  solver.setSettings(settings);
  Source source;
  source.softness = 1.0f;
  source.heat = 4.0f;
  run(0.5, {source});
  const Whole in = whole();
  run(3.0);
  const Whole later = whole();
  EXPECT_NEAR(later.sum, in.sum, in.sum * 0.15);
  EXPECT_GT(later.middle.y(), in.middle.y() + 0.3);
}

TEST_F(PhVolumeSolverTest, WarmSmokeRisesAndHeavySmokeSinks) {
  Source source;
  for (const float turned : {1.0f, -1.0f}) {
    Settings settings = small();
    settings.up = {0.0f, turned * 5.0f, 0.0f}; // of any length
    solver.clear();
    solver.setSettings(settings);
    run(0.8, {source});
    EXPECT_GT(whole().middle.y() * turned, 0.02) << turned;
    settings.lift = 0.0f;
    settings.weight = 1.0f;
    solver.clear();
    solver.setSettings(settings);
    run(0.8, {source});
    EXPECT_LT(whole().middle.y() * turned, -0.02) << turned;
  }
}

// Nothing in the box says left from right, so neither does what comes of it:
// a part of the flow half a cell off would.
TEST_F(PhVolumeSolverTest, IsTheSameOnBothSides) {
  solver.setSettings(small());
  Source source;
  source.matrix = at(0.0f, -0.4f, 0.0f);
  source.heat = 3.0f;
  run(1.0, {source});
  const auto cells = solver.readSmoke();
  const auto &n = solver.grid().smoke;
  const auto smoke = [&](uint32_t x, uint32_t y, uint32_t z) {
    return cells[x + n[0] * (y + size_t{n[1]} * z)][3];
  };
  float most = 0.0f, apart = 0.0f;
  for (uint32_t z = 0; z < n[2]; ++z)
    for (uint32_t y = 0; y < n[1]; ++y)
      for (uint32_t x = 0; x < n[0]; ++x) {
        const float here = smoke(x, y, z);
        most = std::max(most, here);
        apart = std::max({apart, std::abs(here - smoke(n[0] - 1 - x, y, z)),
                          std::abs(here - smoke(x, y, n[2] - 1 - z)),
                          std::abs(here - smoke(z, y, x))});
      }
  EXPECT_GT(most, 0.3f);
  EXPECT_LT(apart, most * 0.02f);
  EXPECT_NEAR(whole().middle.x(), 0.0, 1e-3);
}

// Blown along at a metre a second, along each way, that is how far it goes.
TEST_F(PhVolumeSolverTest, SmokeGoesAsFastAsTheAir) {
  for (int way = 0; way < 3; ++way) {
    Settings settings = small();
    settings.lift = 0.0f;
    settings.pressureRounds = 60;
    solver.clear();
    solver.setSettings(settings);
    Eigen::Vector3f start = Eigen::Vector3f::Zero(), speed = start;
    start[way] = -0.5f;
    speed[way] = 1.0f;
    Source wind;
    wind.shape = Source::Shape::Box;
    wind.halfSize = {4.0f, 4.0f, 4.0f};
    wind.density = wind.heat = 0.0f;
    wind.velocity = PhVector3f(speed);
    wind.grip = 1000.0f;
    Source puff;
    puff.matrix = at(start.x(), start.y(), start.z());
    puff.density = 60.0f;
    puff.heat = 0.0f;
    run(PhVolumeSolver::Step, {wind, puff});
    const Whole before = whole();
    run(PhVolumeSolver::Step + 0.8, {wind});
    const Whole after = whole();
    const Eigen::Vector3d gone = after.middle - before.middle;
    EXPECT_NEAR(gone[way], 0.8, 0.01) << way;
    EXPECT_NEAR(gone.norm(), std::abs(gone[way]), 0.01) << way;
    EXPECT_NEAR(after.sum, before.sum, before.sum * 0.01) << way;
  }
}

TEST_F(PhVolumeSolverTest, SmokeLeavesAnOpenBox) {
  solver.setSettings(small());
  Source source;
  source.velocity = {2.0f, 0.0f, 0.0f};
  source.grip = 20.0f;
  run(0.5, {source});
  const double in = whole().sum;
  source.density = 0.0f;
  source.heat = 0.0f;
  run(6.0, {source});
  EXPECT_LT(whole().sum, in * 0.1);
}

TEST_F(PhVolumeSolverTest, WhatIsLostInASecondIsLost) {
  Settings settings = small();
  settings.lift = 0.0f;
  settings.fading = 1.0f;
  settings.cooling = 2.0f;
  solver.setSettings(settings);
  Source source;
  source.shape = Source::Shape::Box;
  source.density = 30.0f;
  source.heat = 30.0f;
  source.color = PhColor(1.0f, 0.5f, 0.25f, 1.0f);
  run(PhVolumeSolver::Step, {source});
  const auto middle = [&] {
    const auto &n = solver.grid().smoke;
    return solver
        .readSmoke()[n[0] / 2 + n[0] * (n[1] / 2 + size_t{n[1]} * (n[2] / 2))];
  };
  const auto heat = [&] {
    const auto &n = solver.grid().flow;
    return flowAt(solver.readFlow(), n[0] / 2, n[1] / 2, n[2] / 2)[3];
  };
  EXPECT_NEAR(middle()[3], 0.5f, 0.005f);
  EXPECT_NEAR(middle()[0], 0.5f, 0.005f);
  EXPECT_NEAR(middle()[1], 0.25f, 0.005f);
  EXPECT_NEAR(middle()[2], 0.125f, 0.005f);
  EXPECT_NEAR(heat(), 0.5f, 0.005f);
  run(PhVolumeSolver::Step + 1.0);
  EXPECT_NEAR(middle()[3], 0.5f / std::numbers::e_v<float>, 0.01f);
  EXPECT_NEAR(heat(), 0.5f * std::exp(-2.0f), 0.01f);
}

// A source is where its matrix puts it, turned as that turns it.
TEST_F(PhVolumeSolverTest, ASourceIsWhereItsMatrixSays) {
  Settings settings = small();
  settings.lift = 0.0f;
  solver.setSettings(settings);
  Source source;
  source.shape = Source::Shape::Box;
  source.halfSize = {0.6f, 0.125f, 0.125f};
  Eigen::Affine3f place = Eigen::Affine3f::Identity();
  place.translate(Eigen::Vector3f(0.25f, 0.125f, -0.25f));
  place.rotate(Eigen::AngleAxisf(0.5f * std::numbers::pi_v<float>,
                                 Eigen::Vector3f::UnitY()));
  source.matrix = PhMatrix4f(place.matrix());
  source.density = 60.0f;
  run(PhVolumeSolver::Step, {source});
  const Whole in = whole();
  EXPECT_NEAR(in.middle.x(), 0.25, 0.01);
  EXPECT_NEAR(in.middle.y(), 0.125, 0.01);
  EXPECT_NEAR(in.middle.z(), -0.25, 0.01);
  const auto cells = solver.readSmoke();
  const auto &n = solver.grid().smoke;
  const auto smoke = [&](float x, float y, float z) {
    const auto cell = [](float metres) {
      return size_t((metres + 1.0f) * 16.0f);
    };
    return cells[cell(x) + n[0] * (cell(y) + n[1] * cell(z))][3];
  };
  EXPECT_GT(smoke(0.25f, 0.125f, 0.2f), 0.9f); // long along z
  EXPECT_EQ(smoke(0.7f, 0.125f, -0.25f), 0.0f);
}

// Whatever the frames, the same moment is the same smoke to the last bit, and
// so is it when it is played again.
TEST_F(PhVolumeSolverTest, TheSameMomentIsTheSameSmoke) {
  Source source;
  source.matrix = at(0.1f, -0.4f, 0.05f);
  source.velocity = {0.3f, 0.0f, 0.2f};
  source.grip = 3.0f;
  solver.setSettings(small());
  run(1.0, {source});
  const auto once = solver.readSmoke();
  const auto flowOnce = solver.readFlow();
  EXPECT_GT(whole().sum, 0.01);

  // Back to an earlier time, and on by frames of 24 a second.
  run(0.25, {source});
  EXPECT_NE(solver.readSmoke(), once);
  for (int frame = 6; frame <= 24; ++frame)
    run(frame / 24.0, {source});
  EXPECT_EQ(solver.readSmoke(), once);
  EXPECT_EQ(solver.readFlow(), flowOnce);

  // In someone else's command buffer, a step at a time.
  PhVolumeSolver other;
  other.setSettings(small());
  other.moveTo(1.0);
  auto commands = device->acquireCommandBuffer();
  const Source sources[] = {source};
  for (int i = 0; i < 60; ++i)
    ASSERT_TRUE(other.prepare(sources, 1, commands.get()));
  EXPECT_EQ(other.behind(), 0u);
  ASSERT_TRUE(commands->submit());
  EXPECT_EQ(other.readSmoke(), once);
}

TEST_F(PhVolumeSolverTest, StepsLeftAreRunLaterOrLetGoOf) {
  solver.setSettings(small());
  const Source sources[] = {Source()};
  solver.moveTo(10.0 * PhVolumeSolver::Step);
  EXPECT_EQ(solver.behind(), 10u);
  ASSERT_TRUE(solver.prepare(sources, 4));
  EXPECT_EQ(solver.behind(), 6u);
  const double four = whole().sum;
  solver.skipBehind();
  EXPECT_EQ(solver.behind(), 0u);
  ASSERT_TRUE(solver.prepare(sources, 4));
  EXPECT_EQ(whole().sum, four);
  solver.moveTo(11.0 * PhVolumeSolver::Step);
  EXPECT_EQ(solver.behind(), 1u);
  ASSERT_TRUE(solver.prepare(sources, 4));
  EXPECT_GT(whole().sum, four);
}

TEST_F(PhVolumeSolverTest, OtherCellsBeginAgainAndOtherSettingsGoOn) {
  Settings settings = small();
  solver.setSettings(settings);
  run(0.2, {Source()});
  const double sum = whole().sum;
  settings.lift = 3.0f;
  settings.pressureRounds = 20;
  solver.setSettings(settings);
  EXPECT_EQ(whole().sum, sum);
  settings.size = {1.0f, 2.0f, 1.0f};
  solver.setSettings(settings);
  EXPECT_EQ(solver.smoke(), nullptr);
  run(0.2, {Source()});
  EXPECT_EQ(solver.readSmoke().size(), 16u * 32u * 16u);
}

// More sources than there may be, and one flattened to nothing.
TEST_F(PhVolumeSolverTest, OddSourcesDoNoHarm) {
  solver.setSettings(small());
  std::vector<Source> sources(PhVolumeSolver::MaxSources + 5);
  for (Source &source : sources)
    source.density = 0.1f;
  sources[0].halfSize = {0.0f, 0.3f, 0.3f};
  Eigen::Matrix4f flat = Eigen::Matrix4f::Identity();
  flat(1, 1) = 0.0f;
  sources[1].matrix = PhMatrix4f(flat);
  run(0.3, sources);
  for (const auto &cells : {solver.readSmoke(), solver.readFlow()})
    EXPECT_TRUE(std::ranges::all_of(cells, [](const Cell &cell) {
      return std::ranges::all_of(cell,
                                 [](float v) { return std::isfinite(v); });
    }));
  EXPECT_GT(whole().sum, 0.0);
}

// A box in the way: smoke let in round it is not in it, no air goes through it,
// and what is left to solve gets less with more rounds, as without one.
TEST_F(PhVolumeSolverTest, GoesRoundWhatIsInTheWay) {
  PhParticleSystem::Collider box;
  box.shape = PhParticleSystem::Collider::Shape::Box;
  box.size = {0.375f, 0.25f, 0.375f}; // whole cells of the flow
  Source source;
  source.halfSize = {0.5f, 0.5f, 0.5f};
  source.velocity = {0.0f, 1.0f, 0.0f};
  source.grip = 5.0f;
  std::vector<double> left;
  for (const uint32_t rounds : {10u, 40u, 320u}) {
    Settings settings = small();
    settings.closed = true;
    settings.pressureRounds = rounds;
    solver.setSettings(settings);
    solver.clear();
    solver.setColliders({box});
    run(1.0, {source});
    left.push_back(unsolved());
  }
  EXPECT_LT(left[1], left[0]);
  EXPECT_LT(left[2], 1e-3); // as near as halves come

  const auto smoke = solver.readSmoke();
  const auto flow = solver.readFlow();
  const auto &grid = solver.grid();
  // Its corners are as round as the flow's cells make them.
  double inside = 0.0, core = 0.0, above = 0.0;
  for (uint32_t z = 0; z < 32; ++z)
    for (uint32_t y = 0; y < 32; ++y)
      for (uint32_t x = 0; x < 32; ++x) {
        const double density = smoke[x + 32 * (y + size_t{32} * z)][3];
        const bool isIn =
            x >= 10 && x < 22 && y >= 12 && y < 20 && z >= 10 && z < 22;
        (isIn ? inside : above) += isIn || y >= 20 ? density : 0.0;
        if (x >= 11 && x < 21 && y >= 13 && y < 19 && z >= 11 && z < 21)
          core += density;
      }
  EXPECT_EQ(core, 0.0);
  EXPECT_LT(inside, 0.01 * above);
  EXPECT_GT(above, 10.0);
  ASSERT_EQ(grid.flow[0], 16u);
  for (uint32_t z = 5; z < 11; ++z)
    for (uint32_t x = 5; x < 11; ++x)
      for (uint32_t y = 6; y <= 10; ++y)
        ASSERT_EQ(flowAt(flow, x, y, z)[1], 0.0f) << x << " " << y << " " << z;
  // Gone, the air is free again.
  solver.setColliders({});
  run(1.5, {source});
  EXPECT_GT(flowAt(solver.readFlow(), 8, 8, 8)[1], 0.05f);
}

// One that moves takes the air along at its own speed, however many steps a
// picture has.
TEST_F(PhVolumeSolverTest, IsPushedByWhatMoves) {
  PhParticleSystem::Collider ball;
  ball.id = 1;
  ball.shape = PhParticleSystem::Collider::Shape::Capsule;
  ball.size = {0.4f, 0.0f, 0.0f};
  for (const double frame : {1.0 / 144.0, 1.0 / 60.0, 1.0 / 20.0}) {
    solver.setSettings(small());
    solver.clear();
    for (int i = 0; i * frame < 0.5 + 1e-6; ++i) {
      ball.matrix = at(-0.5f + float(i * frame), 0.0f, 0.0f);
      solver.moveTo(i * frame);
      solver.setColliders({ball});
      while (solver.behind() > 0)
        ASSERT_TRUE(solver.prepare({}, 2));
    }
    const auto flow = solver.readFlow();
    // It is in the middle now, going to +X by a metre a second.
    EXPECT_NEAR(flowAt(flow, 8, 8, 8)[0], 1.0f, 0.02f) << frame;
    EXPECT_GT(flowAt(flow, 12, 8, 8)[0], 0.1f) << "before it, " << frame;
  }
}

TEST_F(PhVolumeSolverTest, IsMovedByForces) {
  using Force = PhParticleSystem::Force;
  Source source;
  source.density = 10.0f;
  source.heat = 0.0f;
  const auto moved = [&](std::vector<Force> forces) {
    solver.setSettings(small());
    solver.clear();
    solver.setForces({});
    run(0.1, {source});
    const Whole before = whole();
    solver.setForces(std::move(forces));
    run(0.6);
    const Whole after = whole();
    solver.setForces({});
    return std::pair(Eigen::Vector3d(after.middle - before.middle),
                     after.sum / before.sum);
  };
  Force wind;
  wind.force.kind = PhParticleForceKind::Wind;
  wind.force.area = PhFalloffArea::Everywhere;
  wind.force.strength = 1.0f;
  wind.force.grip = 1000.0f;
  // Its own up is the box's +X.
  Eigen::Matrix4f turned = Eigen::Matrix4f::Identity();
  turned.topLeftCorner<3, 3>() =
      Eigen::AngleAxisf(-std::numbers::pi_v<float> / 2.0f,
                        Eigen::Vector3f::UnitZ())
          .toRotationMatrix();
  wind.matrix = PhMatrix4f(turned);
  const auto [blown, kept] = moved({wind});
  EXPECT_NEAR(blown.x(), 0.5, 0.05);
  EXPECT_NEAR(blown.y(), 0.0, 0.01);
  EXPECT_NEAR(kept, 1.0, 0.05);

  Force pull;
  pull.force.strength = 5.0f;
  pull.halfSize = {0.8f, 0.8f, 0.8f};
  pull.matrix = at(0.0f, 0.5f, 0.0f);
  const Eigen::Vector3d drawn = moved({pull}).first;
  EXPECT_GT(drawn.y(), 0.05);
  EXPECT_NEAR(drawn.x(), 0.0, 0.01);

  Force kill;
  kill.force.kind = PhParticleForceKind::Kill;
  kill.force.area = PhFalloffArea::Box;
  kill.halfSize = {1.0f, 1.0f, 1.0f};
  kill.matrix = at(1.0f, 0.0f, 0.0f);
  const auto [away, half] = moved({kill});
  EXPECT_NEAR(half, 0.5, 0.05);
  EXPECT_LT(away.x(), -0.05);
}

// A column of air that turns keeps its core, which would spread out.
TEST_F(PhVolumeSolverTest, KeepsItsSwirls) {
  Source full;
  full.shape = Source::Shape::Box;
  full.halfSize = {2.0f, 2.0f, 2.0f};
  full.density = 10.0f;
  full.heat = 0.0f;
  PhParticleSystem::Force vortex;
  vortex.force.kind = PhParticleForceKind::Vortex;
  vortex.force.strength = 4.0f;
  vortex.halfSize = {0.6f, 0.6f, 0.6f};
  const auto turning = [&](float swirl) {
    Settings settings = small();
    settings.closed = true;
    settings.swirl = 0.0f;
    solver.setSettings(settings);
    solver.clear();
    solver.setForces({vortex});
    run(0.5, {full});
    solver.setForces({});
    settings.swirl = swirl;
    solver.setSettings(settings);
    run(1.0);
    // How sharply it turns: the root of the mean square over the cells.
    const auto flow = solver.readFlow();
    const auto along = [&](int axis, int part, uint32_t x, uint32_t y,
                           uint32_t z) {
      const uint32_t dx = axis == 0, dy = axis == 1, dz = axis == 2;
      return (flowAt(flow, x + dx, y + dy, z + dz)[part] -
              flowAt(flow, x - dx, y - dy, z - dz)[part]) *
             4.0;
    };
    double sum = 0.0;
    for (uint32_t z = 1; z < 15; ++z)
      for (uint32_t y = 1; y < 15; ++y)
        for (uint32_t x = 1; x < 15; ++x) {
          const Eigen::Vector3d turn(
              along(1, 2, x, y, z) - along(2, 1, x, y, z),
              along(2, 0, x, y, z) - along(0, 2, x, y, z),
              along(0, 1, x, y, z) - along(1, 0, x, y, z));
          sum += turn.squaredNorm();
        }
    return std::sqrt(sum / (14.0 * 14.0 * 14.0));
  };
  const double lost = turning(0.0f), kept = turning(2.0f);
  EXPECT_GT(lost, 0.1);
  EXPECT_GT(kept, lost * 1.1);
}

TEST_F(PhVolumeSolverTest, TurbulenceIsTheSameEveryTime) {
  Settings settings = small();
  settings.turbulence = 3.0f;
  settings.swirl = 4.0f;
  Source source;
  source.density = 4.0f;
  const auto after = [&](double frame) {
    solver.setSettings(settings);
    solver.clear();
    for (int i = 1; i * frame < 1.0 + 1e-6; ++i)
      run(i * frame, {source});
    return solver.readSmoke();
  };
  const auto smoke = after(1.0 / 60.0);
  EXPECT_GT(whole().sum, 0.01);
  // It has a side to it, which without it nothing has.
  EXPECT_GT(std::abs(whole().middle.x()) + std::abs(whole().middle.z()), 0.005);
  EXPECT_EQ(smoke, after(1.0 / 20.0));
  settings.turbulence = 0.0f;
  settings.swirl = 0.0f;
  after(1.0 / 60.0);
  EXPECT_NEAR(whole().middle.x(), 0.0, 0.002);
}

// One ball lets in what the same ball as a shape does, wherever it is.
TEST_F(PhVolumeSolverTest, APointIsASmallBall) {
  Settings settings = small();
  settings.lift = 0.0f;
  solver.setSettings(settings);
  PhGpuPoint point;
  point.position[0] = 0.2f;
  Source source = round({point});
  source.reach = 0.15f;
  source.density = 2.0f;
  source.color = {1.0f, 0.5f, 0.0f, 1.0f};
  source.matrix = at(0.1f, 0.4f, -0.3f);
  run(0.5, {source});
  const Whole balls = whole();
  const auto cells = solver.readSmoke();
  const auto thickest = std::ranges::max_element(
      cells, {}, [](const Cell &cell) { return cell[3]; });
  EXPECT_NEAR((*thickest)[0], (*thickest)[3], 1e-3f);
  EXPECT_NEAR((*thickest)[1], (*thickest)[3] * 0.5f, 1e-3f);
  EXPECT_EQ((*thickest)[2], 0.0f);

  Source shape;
  shape.halfSize = {0.15f, 0.15f, 0.15f};
  shape.heat = 0.0f;
  shape.density = 2.0f;
  shape.matrix = at(0.3f, 0.4f, -0.3f);
  solver.clear();
  run(0.5, {shape});
  EXPECT_GT(balls.sum, 0.0);
  EXPECT_NEAR(balls.sum, whole().sum, balls.sum * 0.01);
  EXPECT_NEAR((balls.middle - whole().middle).norm(), 0.0, 0.005);
}

// A cell is in the source or it is not, however many reach it; and what is not
// shown, or nowhere, lets in nothing.
TEST_F(PhVolumeSolverTest, ManyPointsInOnePlaceAreAsOne) {
  Settings settings = small();
  settings.lift = 0.0f;
  solver.setSettings(settings);
  // Up to its edge, as many reach further in where one only half fills.
  const auto thickest = [&](const std::vector<PhGpuPoint> &points) {
    solver.clear();
    run(0.5, {round(points)});
    float most = 0.0f;
    for (const Cell &cell : solver.readSmoke())
      most = std::max(most, cell[3]);
    return most;
  };
  // In the middle of a cell.
  PhGpuPoint point;
  std::ranges::fill(point.position, 1.0f / 32.0f);
  const float one = thickest({point});
  EXPECT_NEAR(one, 0.5f, 0.005f);
  EXPECT_NEAR(thickest(std::vector<PhGpuPoint>(1000, point)), one, 0.001f);
  PhGpuPoint faint = point;
  faint.color[3] = 0.5f;
  EXPECT_NEAR(thickest({faint}), one * 0.5f, 0.005f);
  PhGpuPoint hidden = point, lost = point, far = point;
  hidden.size = 0.0f;
  lost.position[1] = std::numeric_limits<float>::quiet_NaN();
  far.position[2] = 1e30f;
  EXPECT_EQ(thickest({hidden, lost, far}), 0.0f);
}

TEST_F(PhVolumeSolverTest, PointsTakeTheAirAlong) {
  Settings settings = small();
  settings.lift = 0.0f;
  solver.setSettings(settings);
  std::vector<PhGpuPoint> points(200);
  for (size_t i = 0; i < points.size(); ++i) {
    points[i].position[0] = 0.3f * std::sin(float(i) * 2.4f);
    points[i].position[2] = 0.3f * std::cos(float(i) * 1.7f);
    points[i].velocity[1] = -1.0f;
  }
  Source source = round(points);
  source.reach = 0.1f;
  source.grip = 20.0f;
  run(0.8, {source});
  EXPECT_NEAR(whole().middle.y(), 0.0, 0.01) << "it follows none of it";
  source.along = 1.0f;
  solver.clear();
  run(0.8, {source});
  EXPECT_LT(whole().middle.y(), -0.1);
  // Turned with the matrix.
  Eigen::Matrix4f over = Eigen::Matrix4f::Identity();
  over(1, 1) = over(2, 2) = -1.0f;
  source.matrix = PhMatrix4f(over);
  solver.clear();
  run(0.8, {source});
  EXPECT_GT(whole().middle.y(), 0.1);
}

TEST_F(PhVolumeSolverTest, SmokeComesOffAMesh) {
  Settings settings = small();
  settings.lift = 0.0f;
  solver.setSettings(settings);
  const auto mesh = std::shared_ptr<PhMesh3d>(
      PhPrimitiveMesh3d::makeSphereGeometry(0.25f, 32, 24));
  PhMesh3dResource resource(mesh);
  const auto view = resource.view();
  ASSERT_TRUE(view);
  PhMeshSurfaceTable table;
  ASSERT_TRUE(table.update(resource.mesh()));
  EXPECT_NEAR(table.area(), 4.0f * std::numbers::pi_v<float> * 0.0625f, 0.02f);

  // Twice as large.
  Source source;
  source.shape = Source::Shape::Surface;
  source.vertices = view.vertexBuffer();
  source.vertexLayout = view.vertexLayout();
  source.triangles = table.buffer();
  source.count = table.triangleCount();
  source.area = table.area() * 4.0f;
  source.reach = 0.1f;
  source.density = 1.0f;
  source.heat = 0.0f;
  Eigen::Matrix4f matrix = Eigen::Matrix4f::Identity();
  matrix.diagonal() << 2.0f, 2.0f, 2.0f, 1.0f;
  matrix(0, 3) = 0.2f;
  source.matrix = PhMatrix4f(matrix);
  run(1.0, {source});
  const auto shells = [&] {
    // By how far from the middle of the ball: on its shell, in it, and out.
    const auto cells = solver.readSmoke();
    const uint32_t n = solver.grid().smoke[0];
    std::array<double, 3> sums{}, counts{};
    for (size_t i = 0; i < cells.size(); ++i) {
      const Eigen::Vector3d place((double(i % n) + 0.5) / 16.0 - 1.2,
                                  (double(i / n % n) + 0.5) / 16.0 - 1.0,
                                  (double(i / n / n) + 0.5) / 16.0 - 1.0);
      const double away = place.norm() - 0.5;
      const int where = std::abs(away) < 0.04 ? 0 : away < -0.2 ? 1 : 2;
      if (where == 2 && away < 0.2)
        continue;
      sums[size_t(where)] += cells[i][3];
      ++counts[size_t(where)];
    }
    return std::array{sums[0] / counts[0], sums[1] / counts[1],
                      sums[2] / counts[2]};
  };
  const auto still = shells();
  // No gaps in it: all of a second's worth.
  EXPECT_NEAR(still[0], 1.0, 0.03);
  EXPECT_EQ(still[1], 0.0);
  EXPECT_EQ(still[2], 0.0);
  // Blown outwards, it gets further out.
  source.grip = 20.0f;
  source.along = 1.0f;
  solver.clear();
  run(1.0, {source});
  EXPECT_GT(shells()[2], 0.002);
}

// Two of them, with shapes between and steps at a time: each has its own.
TEST_F(PhVolumeSolverTest, ScatteredSourcesAddUp) {
  Settings settings = small();
  settings.lift = 0.0f;
  solver.setSettings(settings);
  PhGpuPoint left, right;
  left.position[0] = -0.5f;
  right.position[0] = 0.5f;
  Source a = round({left});
  const auto first = std::move(pointed);
  Source b = round({right});
  b.density = 3.0f;
  a.reach = b.reach = 0.15f;
  Source empty; // names nothing
  empty.shape = Source::Shape::Surface;
  run(0.5, {a, empty, b});
  const Whole both = whole();
  EXPECT_NEAR(both.middle.x(), 0.25, 0.01);
  solver.clear();
  for (int i = 1; i <= 30; ++i)
    run(i / 60.0, {a, empty, b});
  EXPECT_NEAR(whole().sum, both.sum, both.sum * 1e-6);
  solver.clear();
  run(0.5, {a});
  EXPECT_NEAR(whole().sum, both.sum * 0.25, both.sum * 0.005);
}

// A puff blown along for long enough to be smoothed out keeps more of its
// height, goes as far, and nothing rings: less than none, or more than there
// was.
TEST_F(PhVolumeSolverTest, SharpKeepsWhatIsFine) {
  struct Blown {
    float most = 0.0f, least = 0.0f;
    double before = 0.0;
    Whole whole;
  };
  const auto blown = [&](bool sharp) {
    Settings settings = small();
    settings.lift = 0.0f;
    settings.pressureRounds = 60;
    settings.sharp = sharp;
    solver.clear();
    solver.setSettings(settings);
    Source wind;
    wind.shape = Source::Shape::Box;
    wind.halfSize = {4.0f, 4.0f, 4.0f};
    wind.density = wind.heat = 0.0f;
    wind.velocity = {0.7f, 0.4f, 0.3f};
    wind.grip = 1000.0f;
    Source puff;
    puff.halfSize = {0.12f, 0.12f, 0.12f};
    puff.matrix = at(-0.4f, -0.3f, -0.2f);
    puff.density = 60.0f;
    puff.heat = 0.0f;
    run(PhVolumeSolver::Step, {wind, puff});
    Blown blown;
    blown.before = whole().sum;
    run(PhVolumeSolver::Step + 1.0, {wind});
    blown.whole = whole();
    for (const Cell &cell : solver.readSmoke()) {
      blown.most = std::max(blown.most, cell[3]);
      blown.least = std::min(blown.least, cell[3]);
    }
    return blown;
  };
  const Blown plain = blown(false), sharp = blown(true);
  EXPECT_LT(plain.most, 0.2f);
  EXPECT_GT(sharp.most, plain.most * 2.0f);
  EXPECT_LE(sharp.most, 1.001f);
  EXPECT_GE(sharp.least, 0.0f);
  EXPECT_NEAR((sharp.whole.middle - plain.whole.middle).norm(), 0.0, 0.015);
  // All of it, though it is rounded twice at each of 60 steps.
  for (const Blown &each : {plain, sharp})
    EXPECT_NEAR(each.whole.sum, each.before, each.before * 0.001);
}

// And the air's own swirls, which it carries along as well.
TEST_F(PhVolumeSolverTest, SharpAirKeepsMoving) {
  const auto speedAfter = [&](bool sharp) {
    Settings settings = small();
    settings.closed = true;
    settings.lift = 0.0f;
    settings.sharp = sharp;
    solver.clear();
    solver.setSettings(settings);
    Source stir;
    stir.halfSize = {0.3f, 0.3f, 0.3f};
    stir.velocity = {2.0f, 0.0f, 0.0f};
    stir.grip = 50.0f;
    run(0.3, {stir});
    run(1.5);
    double sum = 0.0;
    for (const Cell &cell : solver.readFlow())
      sum += cell[0] * cell[0] + cell[1] * cell[1] + cell[2] * cell[2];
    return sum;
  };
  const double plain = speedAfter(false), sharp = speedAfter(true);
  EXPECT_GT(plain, 0.0);
  EXPECT_GT(sharp, plain * 1.1);
  EXPECT_LT(sharp, plain * 20.0) << "it does not run away";
}

// Worked out near the smoke alone, it is the same smoke; what is far from it
// stands still, and nothing stays behind where it was.
TEST_F(PhVolumeSolverTest, IsTheSameNearSmokeAlone) {
  std::vector<PhGpuPoint> ring(60);
  for (size_t i = 0; i < ring.size(); ++i) {
    ring[i].position[0] = 0.3f * std::cos(float(i));
    ring[i].position[2] = 0.3f * std::sin(float(i));
  }
  Source points = round(ring);
  points.heat = 2.0f;
  points.reach = 0.1f;
  enum Kind { Plain, Sharp, Scattered, Fine, Moving };
  for (const Kind kind : {Plain, Sharp, Scattered, Fine, Moving}) {
    Settings settings = small();
    settings.size = {2.0f, 4.0f, 2.0f};
    settings.cellSize = 1.0f / 32.0f;
    settings.cooling = settings.fading = kind == Moving ? 16.0f : 0.5f;
    settings.swirl = 2.0f;
    settings.sharp = kind == Sharp;
    settings.flowRatio = kind == Fine ? 1 : 2;
    std::array<std::vector<Cell>, 2> smokes, flows;
    std::array<Whole, 2> wholes;
    for (const bool near : {false, true}) {
      settings.onlyNearSmoke = near;
      solver.clear();
      solver.setSettings(settings);
      Source source = kind == Scattered ? points : Source();
      source.density = 2.0f;
      if (kind != Scattered)
        source.halfSize = {0.2f, 0.1f, 0.2f};
      for (int i = 1; i <= 60; ++i) {
        // To the other end all at once.
        source.matrix = at(0.1f, kind == Moving && i > 20 ? 1.2f : -1.5f, 0.0f);
        run(i / 60.0, {source});
      }
      smokes[near] = solver.readSmoke();
      flows[near] = solver.readFlow();
      wholes[near] = whole();
    }
    ASSERT_GT(wholes[0].sum, 0.0) << kind;
    EXPECT_NEAR(wholes[1].sum, wholes[0].sum, wholes[0].sum * 0.01) << kind;
    EXPECT_NEAR((wholes[1].middle - wholes[0].middle).norm(), 0.0, 0.02)
        << kind;
    double off = 0.0, all = 0.0;
    for (size_t i = 0; i < smokes[0].size(); ++i) {
      off += std::abs(smokes[0][i][3] - smokes[1][i][3]);
      all += smokes[0][i][3];
    }
    EXPECT_LT(off, all * 0.05) << kind;
    const auto &n = solver.grid().flow;
    // Where it never was, or is no more.
    const Cell still = flowAt(
        flows[1], n[0] / 2, kind == Moving ? n[1] / 8 : n[1] * 7 / 8, n[2] / 2);
    EXPECT_EQ(still, Cell{}) << kind;
    EXPECT_NE(flowAt(flows[0], n[0] / 2,
                     kind == Moving ? n[1] / 8 : n[1] * 7 / 8, n[2] / 2),
              Cell{})
        << kind;
  }
}

// However fast the air takes it: from as far off as that is.
TEST_F(PhVolumeSolverTest, SmokeIsNotLostInFastAir) {
  Settings settings = small();
  settings.lift = 0.0f;
  Source wind;
  wind.shape = Source::Shape::Box;
  wind.halfSize = {4.0f, 4.0f, 4.0f};
  wind.density = wind.heat = 0.0f;
  wind.grip = 1e6f;
  Source puff;
  puff.halfSize = {0.15f, 0.15f, 0.15f};
  puff.matrix = at(-0.6f, 0.0f, 0.0f);
  puff.density = 60.0f;
  puff.heat = 0.0f;
  for (const bool near : {false, true}) {
    settings.onlyNearSmoke = near;
    solver.clear();
    solver.setSettings(settings);
    run(PhVolumeSolver::Step, {puff});
    const Whole before = whole();
    // A metre in a step: 32 cells of smoke.
    wind.velocity = {60.0f, 0.0f, 0.0f};
    run(2.0 * PhVolumeSolver::Step, {wind});
    const Whole after = whole();
    EXPECT_NEAR(after.sum, before.sum, before.sum * 0.01) << near;
    EXPECT_NEAR(after.middle.x() - before.middle.x(), 1.0, 0.05) << near;
  }
}

// Turned on and off as it goes: no more than that changes.
TEST_F(PhVolumeSolverTest, GoesOnWithOtherWaysOfWorkingItOut) {
  Source source;
  source.matrix = at(0.0f, -0.5f, 0.0f);
  const auto after = [&](bool changes) {
    Settings settings = small();
    solver.clear();
    solver.release();
    solver.setSettings(settings);
    for (int i = 1; i <= 40; ++i) {
      if (changes) {
        settings.onlyNearSmoke = (i / 5) % 2 == 1;
        settings.sharp = i == 25;
        solver.setSettings(settings);
      }
      run(i / 60.0, {source});
    }
    return whole();
  };
  const Whole plain = after(false), changed = after(true);
  EXPECT_NEAR(changed.sum, plain.sum, plain.sum * 0.02);
  EXPECT_NEAR((changed.middle - plain.middle).norm(), 0.0, 0.02);
}

// PH_VOLUME_TIMES=1: what a step takes, printed.
TEST_F(PhVolumeSolverTest, Times) {
  if (!std::getenv("PH_VOLUME_TIMES"))
    GTEST_SKIP() << "set PH_VOLUME_TIMES to measure";
  PhParticleSystem::Collider ball;
  ball.id = 1;
  ball.shape = PhParticleSystem::Collider::Shape::Ellipsoid;
  ball.size = {0.3f, 0.3f, 0.3f};
  std::vector<PhGpuPoint> spread(100'000);
  for (size_t i = 0; i < spread.size(); ++i)
    for (size_t axis = 0; axis < 3; ++axis)
      spread[i].position[axis] =
          std::fmod(float(i) * std::array{0.7549f, 0.5698f, 0.3247f}[axis],
                    1.0f) -
          0.5f;
  const Source points = round(spread);
  enum Kind { Bare, Full, Sharp, Points, Near };
  constexpr std::array kNames = {"", ", with all", ", sharp", ", 100000 points",
                                 ", only near smoke"};
  for (const auto &[cells, ratio, kind] : {std::tuple{64, 2, Bare},
                                           {128, 2, Bare},
                                           {128, 1, Bare},
                                           {256, 2, Bare},
                                           {256, 2, Near},
                                           {256, 1, Near},
                                           {128, 2, Full},
                                           {128, 2, Sharp},
                                           {128, 2, Points}}) {
    Settings settings;
    // As a field has it, and something in the way.
    settings.swirl = kind == Full ? 4.0f : 0.0f;
    settings.turbulence = kind == Full ? 0.6f : 0.0f;
    settings.sharp = kind == Sharp;
    settings.onlyNearSmoke = kind == Near;
    solver.setColliders(kind == Full ? std::vector{ball}
                                     : std::vector<decltype(ball)>{});
    const std::vector<Source> sources{kind == Points ? points : Source()};
    settings.cellSize = 2.0f / float(cells);
    settings.flowRatio = uint32_t(ratio);
    solver.clear();
    solver.setSettings(settings);
    // One a frame, as it is played: points are scattered again for each.
    int step = 0;
    const auto play = [&](int steps) {
      for (const int end = step + steps; step < end;) {
        solver.moveTo(++step * PhVolumeSolver::Step);
        ASSERT_TRUE(solver.prepare(sources));
      }
      waitForGpu();
    };
    play(12);
    constexpr int kSteps = 60;
    const auto start = std::chrono::steady_clock::now();
    play(kSteps);
    const std::chrono::duration<double, std::milli> taken =
        std::chrono::steady_clock::now() - start;
    std::printf("%d^3 smoke, %d^3 flow%s: %.2f ms a step\n", cells,
                cells / ratio, kNames[kind], taken.count() / kSteps);
  }
}
