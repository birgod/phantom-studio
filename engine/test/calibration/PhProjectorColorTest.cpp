#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <calibration/PhProjectorColor.hpp>
#include <core/PhImage.hpp>
#include <device/sensor/PhSensors.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <render/PhColorLut.hpp>
#include <resource/calibration/PhProjectorColorCalibratorResource.hpp>
#include <resource/calibration/PhTestPatternResource.hpp>
#include <resource/color/PhColorLutResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <filesystem>
#include <iostream>
#include <random>
#include <thread>

#include <gtest/gtest.h>

// A projector and a camera known to the test: what light each colour sent
// makes is written down before anything is measured, and what is fitted has
// to come back to it -- through 8 bits and the camera's own curve.
namespace {

using Rgb = std::array<double, 3>;

struct Projector {
  std::array<double, 3> gamma{2.2, 2.2, 2.2};
  // Each channel's full light, as the camera sees it (linear).
  std::array<Rgb, 3> primaries{Rgb{0.30, 0.0, 0.0}, Rgb{0.0, 0.30, 0.0},
                               Rgb{0.0, 0.0, 0.30}};
  Rgb black{0.0, 0.0, 0.0};
  // A white segment: this much more light where all three are on.
  double whiteSegment = 0.0;

  Rgb light(const Rgb &sent) const {
    Rgb out = black;
    std::array<double, 3> share;
    for (int c = 0; c < 3; ++c) {
      share[c] = std::pow(std::clamp(sent[c], 0.0, 1.0), gamma[c]);
      for (int r = 0; r < 3; ++r)
        out[r] += share[c] * primaries[c][r];
    }
    const double least = std::min({share[0], share[1], share[2]});
    for (int r = 0; r < 3; ++r)
      out[r] += whiteSegment * least *
                (primaries[0][r] + primaries[1][r] + primaries[2][r]);
    return out;
  }
};

// Ordinary projectors, each a little wrong in its own way.
Projector crooked() {
  Projector p;
  p.gamma = {2.45, 2.1, 2.6};
  p.primaries = {Rgb{0.33, 0.06, 0.01}, Rgb{0.08, 0.42, 0.05},
                 Rgb{0.02, 0.04, 0.24}};
  p.black = {0.006, 0.006, 0.008};
  return p;
}

Projector withWhiteSegment() {
  Projector p = crooked();
  p.whiteSegment = 0.35;
  return p;
}

Projector bluish() {
  Projector p;
  p.gamma = {2.3, 2.3, 2.2};
  p.primaries = {Rgb{0.26, 0.03, 0.0}, Rgb{0.05, 0.36, 0.04},
                 Rgb{0.01, 0.05, 0.40}};
  p.black = {0.004, 0.005, 0.009};
  return p;
}

constexpr double kCameraGamma = 2.2;

// What an 8-bit camera that encodes with 1/2.2 makes of some light.
PhColor seen(const Rgb &light, double grain = 0.0, std::mt19937 *random = {}) {
  std::normal_distribution<double> noise(0.0, grain);
  float out[3];
  for (int c = 0; c < 3; ++c) {
    double value =
        std::pow(std::clamp(light[c], 0.0, 1.0), 1.0 / kCameraGamma) * 255.0;
    if (random)
      value += noise(*random);
    out[c] =
        static_cast<float>(std::clamp(std::round(value), 0.0, 255.0) / 255.0);
  }
  return PhColor(out[0], out[1], out[2]);
}

std::vector<PhColorPatch> measure(const Projector &projector, int ramp = 9,
                                  int grid = 3) {
  std::vector<PhColorPatch> patches;
  const auto take = [&](const std::vector<PhColor> &colours) {
    for (const PhColor &shown : colours)
      patches.push_back(
          {shown, seen(projector.light({shown.r, shown.g, shown.b}))});
  };
  take(phProjectorColorRamps(ramp));
  take(phProjectorColorLattice(
      PhProjectorColorModel::fit(patches, static_cast<float>(kCameraGamma)),
      grid));
  return patches;
}

Rgb encode(const Rgb &light) {
  Rgb out;
  for (int c = 0; c < 3; ++c)
    out[c] = std::pow(std::max(light[c], 0.0), 1.0 / kCameraGamma);
  return out;
}

// How far apart two lights look to the camera, in its 0..1 code values.
double apart(const Rgb &a, const Rgb &b) {
  const Rgb x = encode(a);
  const Rgb y = encode(b);
  return std::max(
      {std::abs(x[0] - y[0]), std::abs(x[1] - y[1]), std::abs(x[2] - y[2])});
}

Rgb through(const PhColorLut &lut, const Projector &projector,
            const PhColor &wanted) {
  const PhColor sent = lut.sample(wanted);
  return projector.light({sent.r, sent.g, sent.b});
}

// Colours a projector of the test can make in its own primaries: grey, and
// tints of it up to `most`. A projector with a white segment cannot make a
// bright tint in balance (its white is more than its channels), so it is
// asked for darker ones.
std::vector<PhColor> ordinaryColours(float most = 1.0f) {
  std::vector<PhColor> colours;
  std::mt19937 random(5);
  std::uniform_real_distribution<float> level(0.0f, 1.0f);
  for (int i = 0; i <= 10; ++i) {
    const float grey = static_cast<float>(i) / 10.0f;
    colours.emplace_back(grey, grey, grey);
  }
  for (int i = 0; i < 60; ++i) {
    const float base = most * level(random);
    colours.emplace_back(
        std::clamp(base + 0.3f * (level(random) - 0.5f), 0.0f, 1.0f),
        std::clamp(base + 0.3f * (level(random) - 0.5f), 0.0f, 1.0f),
        std::clamp(base + 0.3f * (level(random) - 0.5f), 0.0f, 1.0f));
  }
  return colours;
}

} // namespace

TEST(PhProjectorColor, ThePlanStartsWithBlackAndWhiteAndHasNoRepeats) {
  const auto plan = measure(crooked());
  ASSERT_GE(plan.size(), 2u);
  EXPECT_EQ(plan[0].shown.r + plan[0].shown.g + plan[0].shown.b, 0.0f);
  EXPECT_EQ(plan[1].shown.r + plan[1].shown.g + plan[1].shown.b, 3.0f);
  for (size_t i = 0; i < plan.size(); ++i)
    for (size_t j = i + 1; j < plan.size(); ++j)
      EXPECT_FALSE(plan[i].shown.r == plan[j].shown.r &&
                   plan[i].shown.g == plan[j].shown.g &&
                   plan[i].shown.b == plan[j].shown.b)
          << i << " and " << j;
  // 2 + 3 ramps of 8 + the lattice's 27 less the 5 it shares.
  EXPECT_EQ(plan.size(), 2u + 24u + 22u);
  EXPECT_EQ(phProjectorColorLattice(PhProjectorColorModel(), 2).size(), 3u);
}

// The lattice's steps are even in each channel's own light, whatever its
// curve: what was measured of red at its middle step is the same share of red
// as green's middle step is of green.
TEST(PhProjectorColor, TheLatticeIsEvenInLight) {
  const Projector projector = crooked();
  const auto ramps = PhProjectorColorModel::fit(
      measure(projector, 9, 2), static_cast<float>(kCameraGamma));
  const auto lattice = phProjectorColorLattice(ramps, 3);
  std::array<double, 3> middle{};
  for (const PhColor &colour : lattice)
    if (colour.r > 0.0f && colour.r < 1.0f)
      middle[0] = colour.r;
  for (const PhColor &colour : lattice)
    if (colour.b > 0.0f && colour.b < 1.0f)
      middle[2] = colour.b;
  const double wanted = std::pow(0.5, 2.2);
  EXPECT_NEAR(std::pow(middle[0], projector.gamma[0]), wanted, 0.01);
  EXPECT_NEAR(std::pow(middle[2], projector.gamma[2]), wanted, 0.01);
  EXPECT_NE(middle[0], middle[2]);
}

// What is fitted predicts what the projector does, through the camera's 8
// bits, for colours it was never shown.
TEST(PhProjectorColor, TheModelPredictsWhatItWasNotShown) {
  for (const Projector &projector : {crooked(), withWhiteSegment(), bluish()}) {
    std::string error;
    const auto model = PhProjectorColorModel::fit(
        measure(projector), static_cast<float>(kCameraGamma), &error);
    ASSERT_TRUE(model.isValid()) << error;
    std::mt19937 random(3);
    std::uniform_real_distribution<double> level(0.0, 1.0);
    double worst = 0.0;
    for (int i = 0; i < 300; ++i) {
      const Rgb sent{level(random), level(random), level(random)};
      worst =
          std::max(worst, apart(model.forward(sent), projector.light(sent)));
    }
    std::cout << "worst prediction " << worst * 255.0 << " levels\n";
    EXPECT_LT(worst, 3.0 / 255.0);
    EXPECT_NEAR(model.channelGamma(0), projector.gamma[0], 0.08);
    EXPECT_NEAR(model.channelGamma(2), projector.gamma[2], 0.08);
  }
  const auto segmented = PhProjectorColorModel::fit(
      measure(withWhiteSegment()), static_cast<float>(kCameraGamma));
  EXPECT_GT(segmented.whiteSurplus(), 0.25f);
  const auto plain = PhProjectorColorModel::fit(
      measure(crooked()), static_cast<float>(kCameraGamma));
  EXPECT_NEAR(plain.whiteSurplus(), 0.0f, 0.02f);
}

// A projector that already does what a display does needs nothing done.
TEST(PhProjectorColor, ARightProjectorIsLeftAlone) {
  Projector right; // 2.2 each, its own colours, no black
  const auto model = PhProjectorColorModel::fit(
      measure(right), static_cast<float>(kCameraGamma));
  ASSERT_TRUE(model.isValid());
  const PhColorLut lut =
      phProjectorColorLut(model, phOwnColorTarget(model, 2.2f), 17);
  double worst = 0.0;
  for (int b = 0; b < 17; ++b)
    for (int g = 0; g < 17; ++g)
      for (int r = 0; r < 17; ++r) {
        const PhColor e = lut.entry(r, g, b);
        worst = std::max({worst, std::abs(e.r - r / 16.0),
                          std::abs(e.g - g / 16.0), std::abs(e.b - b / 16.0)});
      }
  std::cout << "worst change " << worst * 255.0 << " levels\n";
  EXPECT_LT(worst, 2.5 / 255.0);
}

// Through its table, a crooked projector makes what a display would: grey
// even and on the curve, from its own black to its own white.
TEST(PhProjectorColor, TheTableMakesWhatTheTargetAsks) {
  for (const Projector &projector : {crooked(), withWhiteSegment()}) {
    const auto model = PhProjectorColorModel::fit(
        measure(projector), static_cast<float>(kCameraGamma));
    const auto target = phOwnColorTarget(model, 2.2f);
    const PhColorLut lut = phProjectorColorLut(model, target, 33);
    double worst = 0.0;
    double worstBefore = 0.0;
    const float most = projector.whiteSegment > 0.0 ? 0.6f : 1.0f;
    for (const PhColor &wanted : ordinaryColours(most)) {
      const Rgb asked = phColorTargetAt(model, target, wanted);
      worst = std::max(worst, apart(through(lut, projector, wanted), asked));
      worstBefore = std::max(
          worstBefore,
          apart(projector.light({wanted.r, wanted.g, wanted.b}), asked));
    }
    std::cout << "worst " << worst * 255.0 << " levels, without the table "
              << worstBefore * 255.0 << "\n";
    EXPECT_LT(worst, 3.0 / 255.0);
    EXPECT_GT(worstBefore, 5.0 / 255.0);

    // Grey is grey: the camera sees one colour of it from dark to light.
    for (int i = 1; i <= 8; ++i) {
      const float level = static_cast<float>(i) / 8.0f;
      const Rgb grey = through(lut, projector, PhColor(level, level, level));
      const Rgb white = through(lut, projector, PhColor(1.0f, 1.0f, 1.0f));
      for (int r = 0; r < 3; ++r) {
        const double share =
            (grey[r] - model.black()[r]) / (white[r] - model.black()[r]);
        EXPECT_NEAR(share, std::pow(level, 2.2), 0.012) << i << " " << r;
      }
    }
  }
}

// Two projectors with different whites, made to agree: through their tables,
// the camera sees the same grey from each.
TEST(PhProjectorColor, MatchedProjectorsMakeOneWhite) {
  const Projector a = crooked();
  const Projector b = bluish();
  const auto ma =
      PhProjectorColorModel::fit(measure(a), static_cast<float>(kCameraGamma));
  const auto mb =
      PhProjectorColorModel::fit(measure(b), static_cast<float>(kCameraGamma));
  for (bool matchBlack : {false, true}) {
    std::string error;
    const auto targets =
        phMatchColorTargets({&ma, &mb}, matchBlack, 2.2f, &error);
    ASSERT_EQ(targets.size(), 2u) << error;
    const PhColorLut la = phProjectorColorLut(ma, targets[0], 33);
    const PhColorLut lb = phProjectorColorLut(mb, targets[1], 33);
    const double before = apart(a.light({1, 1, 1}), b.light({1, 1, 1}));
    double worst = 0.0;
    for (int i = matchBlack ? 0 : 4; i <= 8; ++i) {
      const float level = static_cast<float>(i) / 8.0f;
      const PhColor grey(level, level, level);
      worst =
          std::max(worst, apart(through(la, a, grey), through(lb, b, grey)));
    }
    std::cout << (matchBlack ? "black matched" : "own blacks") << ": greys "
              << worst * 255.0 << " levels apart, whites were "
              << before * 255.0 << "\n";
    EXPECT_GT(before, 20.0 / 255.0);
    EXPECT_LT(worst, 3.0 / 255.0);
  }
}

TEST(PhProjectorColor, SaysWhatIsMissing) {
  std::string error;
  EXPECT_FALSE(PhProjectorColorModel::fit({}, 2.2f, &error).isValid());
  EXPECT_NE(error.find("black"), std::string::npos);

  // A camera that cannot see blue at all.
  Projector blind = crooked();
  blind.primaries[2] = {0.0, 0.0, 0.0};
  EXPECT_FALSE(
      PhProjectorColorModel::fit(measure(blind), 2.2f, &error).isValid());
  EXPECT_NE(error.find("blue"), std::string::npos);
}

TEST(PhColorLut, ACubeWrittenReadsBackTheSame) {
  PhColorLut lut = PhColorLut::identity(5);
  lut.setEntry(1, 2, 3, PhColor(0.125f, 0.75f, 0.3333f));
  lut.setTitle("Test");
  PhColorLut back;
  std::string error;
  ASSERT_TRUE(PhColorLut::parseCube(lut.toCube(), back, &error)) << error;
  EXPECT_EQ(back.size(), 5);
  EXPECT_EQ(back.title(), "Test");
  const PhColor e = back.entry(1, 2, 3);
  EXPECT_NEAR(e.r, 0.125f, 1e-6f);
  EXPECT_NEAR(e.g, 0.75f, 1e-6f);
  EXPECT_NEAR(e.b, 0.3333f, 1e-6f);
}

// The whole loop on its own clock: a projector that shows each colour some
// time after being told, and a camera at its own rate that sees it land on
// part of its picture.
namespace {

class ScreenCamera final : public PhSensorSourceResource {
public:
  ScreenCamera(std::shared_ptr<PhTestPatternResource> pattern,
               Projector projector, double delay)
      : _pattern(std::move(pattern)), _projector(projector), _delay(delay) {
    setSensors({sensor});
  }
  ~ScreenCamera() override { stop(); }

  void onEnable() override {
    _thread = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  void onDisable() override { stop(); }
  void stop() {
    if (_thread.joinable()) {
      _thread.request_stop();
      _thread.join();
    }
  }

  std::shared_ptr<PhCameraSensor> sensor =
      std::make_shared<PhCameraSensor>("Color");
  std::atomic<double> exposure{1.0};

private:
  void run(std::stop_token stop) {
    using Clock = std::chrono::steady_clock;
    std::deque<std::pair<Clock::time_point, std::shared_ptr<const PhImage>>>
        sent;
    std::mt19937 random(7);
    constexpr int kWidth = 80;
    constexpr int kHeight = 60;
    while (!stop.stop_requested()) {
      const auto now = Clock::now();
      auto current = _pattern->acquireImage();
      if (sent.empty() || sent.back().second != current)
        sent.emplace_back(now, current);
      while (sent.size() > 1 &&
             std::chrono::duration<double>(now - sent[1].first).count() >=
                 _delay)
        sent.pop_front();
      const PhImage &shown = *sent.front().second;
      const uint8_t *middle =
          shown.data() +
          (static_cast<size_t>(shown.height() / 2) * shown.width() +
           shown.width() / 2) *
              4;
      const Rgb lightThere = _projector.light(
          {middle[0] / 255.0, middle[1] / 255.0, middle[2] / 255.0});
      auto picture =
          std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::RGB8);
      for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) {
          const bool lit = x >= 14 && x < 66 && y >= 10 && y < 50;
          Rgb light = lit ? lightThere : Rgb{0.01, 0.012, 0.008};
          for (double &value : light)
            value *= exposure;
          const PhColor c = seen(light, 1.2, &random);
          uint8_t *p =
              picture->data() + (static_cast<size_t>(y) * kWidth + x) * 3;
          p[0] = static_cast<uint8_t>(std::lround(c.r * 255.0f));
          p[1] = static_cast<uint8_t>(std::lround(c.g * 255.0f));
          p[2] = static_cast<uint8_t>(std::lround(c.b * 255.0f));
        }
      PhCameraFrame frame;
      frame.image = picture;
      sensor->publish(std::move(frame));
      std::this_thread::sleep_for(std::chrono::milliseconds(6));
    }
  }

  std::shared_ptr<PhTestPatternResource> _pattern;
  Projector _projector;
  double _delay;
  std::jthread _thread;
};

struct Rig {
  std::shared_ptr<PhTestPatternResource> pattern =
      std::make_shared<PhTestPatternResource>();
  std::shared_ptr<ScreenCamera> camera;
  std::shared_ptr<PhProjectorColorCalibratorResource> calibrator =
      std::make_shared<PhProjectorColorCalibratorResource>();

  explicit Rig(const Projector &projector, double delay = 0.04) {
    pattern->setWidth(64);
    pattern->setHeight(40);
    camera = std::make_shared<ScreenCamera>(pattern, projector, delay);
    calibrator->setCamera(PhRef<PhSensorSourceResource>(camera));
    calibrator->setPattern(PhRef<PhTestPatternResource>(pattern));
    calibrator->setFramesPerStep(3);
  }
};

} // namespace

TEST(PhProjectorColorCalibrator, MeasuresAProjectorAndBakesItsTable) {
  const Projector projector = withWhiteSegment();
  Rig rig(projector);
  rig.pattern->setPattern(PhTestPatternKind::CircleGrid);
  ASSERT_TRUE(rig.calibrator->measureAndWait())
      << rig.calibrator->getStatus().message;
  std::cout << "measured " << rig.calibrator->getMeasuredSettle() << " s; "
            << rig.calibrator->getResult() << "\n";
  EXPECT_GE(rig.calibrator->getMeasuredSettle(), 0.04f);
  EXPECT_EQ(rig.calibrator->getPatches().size(), 48u);
  // The lit part, less its edge: 52 x 40 less 2 each side.
  EXPECT_EQ(rig.calibrator->getMeasuredPixels(), 48 * 36);
  EXPECT_NE(rig.calibrator->getResult().find("white segment"),
            std::string::npos);
  // It leaves the pattern as it found it, and lets go of the camera.
  EXPECT_EQ(rig.pattern->getPattern(), PhTestPatternKind::CircleGrid);
  EXPECT_EQ(rig.camera->getEnableCount(), 0);

  std::string error;
  const PhColorLut lut = rig.calibrator->makeLut(&error);
  ASSERT_TRUE(lut.isValid()) << error;
  PhProjectorColorTarget target;
  ASSERT_TRUE(rig.calibrator->target(target));
  const auto model = rig.calibrator->model();
  double worst = 0.0;
  for (const PhColor &wanted : ordinaryColours(0.6f))
    worst = std::max(worst, apart(through(lut, projector, wanted),
                                  phColorTargetAt(model, target, wanted)));
  std::cout << "through the camera's grain: worst " << worst * 255.0
            << " levels\n";
  EXPECT_LT(worst, 4.0 / 255.0);

  // Written where it is told, as a table a LUT asset reads.
  const auto folder =
      std::filesystem::temp_directory_path() / "PhProjectorColorTest";
  std::filesystem::remove_all(folder);
  rig.calibrator->setLutPath((folder / "projector.cube").string());
  ASSERT_TRUE(rig.calibrator->bakeLut()) << rig.calibrator->getStatus().message;
  PhFile file((folder / "projector.cube").string());
  ASSERT_TRUE(file.open(PhFile::ReadOnly | PhFile::Text));
  PhColorLut back;
  ASSERT_TRUE(PhColorLut::parseCube(file.readAll(), back, &error)) << error;
  EXPECT_EQ(back.size(), 33);
  file.close();
  std::filesystem::remove_all(folder);
}

TEST(PhProjectorColorCalibrator, SaysWhenTheCameraClipsWhite) {
  Rig rig(crooked());
  rig.calibrator->setSettle(0.08f);
  rig.camera->exposure = 4.0;
  EXPECT_FALSE(rig.calibrator->measureAndWait());
  EXPECT_NE(rig.calibrator->getStatus().message.find("exposure"),
            std::string::npos)
      << rig.calibrator->getStatus().message;
  EXPECT_TRUE(rig.calibrator->getPatches().empty());
}

TEST(PhProjectorColorCalibrator, SaysWhatIsMissing) {
  PhProjectorColorCalibratorResource calibrator;
  EXPECT_FALSE(calibrator.measureAndWait());
  EXPECT_NE(calibrator.getStatus().message.find("camera"), std::string::npos);
  std::string error;
  EXPECT_FALSE(calibrator.makeLut(&error).isValid());
  EXPECT_NE(error.find("Measure"), std::string::npos);
  EXPECT_FALSE(calibrator.bakeLut());
}

TEST(PhProjectorColorCalibrator, WhatItMeasuredSurvivesAnAsset) {
  PhProjectorColorCalibratorResource calibrator;
  calibrator.setPatches(measure(crooked()));
  calibrator.setCameraGamma(2.2f);
  calibrator.setMatchBlack(true);
  calibrator.setLutSize(17);
  PhProjectorColorCalibratorResource back;
  PhReflectionArchive::load(
      &back, back.getTypeInfo(),
      PhReflectionArchive::save(&calibrator, calibrator.getTypeInfo()));
  EXPECT_EQ(back.getPatches().size(), calibrator.getPatches().size());
  EXPECT_TRUE(back.getMatchBlack());
  EXPECT_EQ(back.getLutSize(), 17);
  EXPECT_TRUE(back.model().isValid());
  EXPECT_FALSE(back.getResult().empty());
}

// Two calibrators, one camera: baking one writes both, to one white.
TEST(PhProjectorColorCalibrator, MatchWithBakesThemAllToOneWhite) {
  const Projector a = crooked();
  const Projector b = bluish();
  auto camera = std::make_shared<ScreenCamera>(
      std::make_shared<PhTestPatternResource>(), a, 0.0);
  auto first = std::make_shared<PhProjectorColorCalibratorResource>();
  auto second = std::make_shared<PhProjectorColorCalibratorResource>();
  for (auto *one : {first.get(), second.get()})
    one->setCamera(PhRef<PhSensorSourceResource>(camera));
  first->setPatches(measure(a));
  second->setPatches(measure(b));
  first->setMatchWith({second});

  const auto folder =
      std::filesystem::temp_directory_path() / "PhProjectorColorMatch";
  std::filesystem::remove_all(folder);
  first->setLutPath((folder / "a.cube").string());
  second->setLutPath((folder / "b.cube").string());
  ASSERT_TRUE(first->bakeLut()) << first->getStatus().message;
  std::cout << first->getStatus().message << "\n";
  const auto read = [&](const char *name) {
    PhFile file((folder / name).string());
    PhColorLut lut;
    if (file.open(PhFile::ReadOnly | PhFile::Text))
      PhColorLut::parseCube(file.readAll(), lut);
    return lut;
  };
  const PhColorLut la = read("a.cube");
  const PhColorLut lb = read("b.cube");
  ASSERT_TRUE(la.isValid());
  ASSERT_TRUE(lb.isValid());
  const PhColor white(1.0f, 1.0f, 1.0f);
  EXPECT_LT(apart(through(la, a, white), through(lb, b, white)), 3.0 / 255.0);
  std::filesystem::remove_all(folder);

  // Not through one camera, they are not matched.
  auto other = std::make_shared<ScreenCamera>(
      std::make_shared<PhTestPatternResource>(), b, 0.0);
  second->setCamera(PhRef<PhSensorSourceResource>(other));
  EXPECT_FALSE(first->bakeLut());
  EXPECT_NE(first->getStatus().message.find("another camera"),
            std::string::npos);
}

// In a project, with nowhere said: the table is written beside the asset and
// comes in as a LUT asset -- the same one each time, so what uses it keeps it,
// and the one open takes the new table at once.
TEST(PhProjectorColorCalibrator, BakesIntoTheProjectBesideItself) {
  const auto root =
      std::filesystem::temp_directory_path() / "PhProjectorColorProject";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root / "assets" / "calibration");
  PhFilePath::setProjectRoot(root);
  PhFilePath::setAssetsRoot(root / "assets");
  ASSERT_TRUE(PhEngine::getInstance().initialize());
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);
  const std::string own =
      (root / "assets" / "calibration" / "Left.asset").string();
  ASSERT_TRUE(assets->createAsset("ProjectorColorCalibratorResource", own));
  const auto calibrator =
      std::dynamic_pointer_cast<PhProjectorColorCalibratorResource>(
          assets->openAsset(own));
  ASSERT_NE(calibrator, nullptr);
  calibrator->setPatches(measure(crooked()));
  calibrator->setLutSize(9);
  ASSERT_TRUE(calibrator->bakeLut()) << calibrator->getStatus().message;

  const auto cube = root / "assets" / "calibration" / "Left LUT.cube";
  EXPECT_TRUE(std::filesystem::exists(cube));
  const std::string lutAsset =
      (root / "assets" / "calibration" / "Left LUT.asset").string();
  const PhAsset *first = assets->getByPath(lutAsset);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(first->typeName, "ColorLutResource");
  const std::string id = first->id;
  const auto lut = std::dynamic_pointer_cast<PhColorLutResource>(
      assets->openAsset(lutAsset));
  ASSERT_NE(lut, nullptr);
  lut->load();
  EXPECT_EQ(lut->getLutSize(), 9);

  calibrator->setLutSize(5);
  ASSERT_TRUE(calibrator->bakeLut()) << calibrator->getStatus().message;
  ASSERT_NE(assets->getByPath(lutAsset), nullptr);
  EXPECT_EQ(assets->getByPath(lutAsset)->id, id);
  EXPECT_EQ(lut->getLutSize(), 5);

  PhEngine::getInstance().finalize();
  std::filesystem::remove_all(root);
}
