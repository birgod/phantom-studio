#include "PhCvOpticalFlow.hpp"

#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhProviderServer.hpp>
#include <core/PhTensor.hpp>
#include <cv/PhOpticalFlow.hpp>
#include <cv/PhOpticalFlowProvider.hpp>
#include <device/sensor/PhSensors.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/cv/PhOpticalFlowResource.hpp>
#include <resource/media/PhMovieResource.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/cv/PhOpticalFlowNode.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>

#include <gtest/gtest.h>

namespace {

// A picture with something to see everywhere -- smooth, so a fraction of a
// pixel is a fraction -- its content moved (dx, dy). `moves` says which part
// moves; the rest stays.
template <typename Moves>
std::shared_ptr<PhImage> textured(int width, int height, float dx, float dy,
                                  Moves moves) {
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGB8);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const bool moving = moves(x, y);
      const float u = x - (moving ? dx : 0.0f);
      const float v = y - (moving ? dy : 0.0f);
      const float value = 128.0f + 50.0f * std::sin(u * 0.21f + v * 0.13f) +
                          35.0f * std::cos(u * 0.11f - v * 0.23f) +
                          20.0f * std::sin(u * 0.47f) * std::cos(v * 0.39f);
      uint8_t *p = image->data() + (static_cast<size_t>(y) * width + x) * 3;
      p[0] = p[1] = p[2] =
          static_cast<uint8_t>(std::lround(std::clamp(value, 0.0f, 255.0f)));
    }
  return image;
}

std::shared_ptr<PhImage> textured(int width, int height, float dx = 0.0f,
                                  float dy = 0.0f) {
  return textured(width, height, dx, dy, [](int, int) { return true; });
}

// The mean motion over a box of the flow, away from its edges.
PhVector2f meanIn(const PhImage &flow, int x0, int y0, int x1, int y1) {
  double sx = 0.0, sy = 0.0;
  int n = 0;
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x) {
      const PhVector2f m =
          phFlowAt(flow, static_cast<float>(x), static_cast<float>(y));
      sx += m.x();
      sy += m.y();
      ++n;
    }
  return PhVector2f(static_cast<float>(sx / n), static_cast<float>(sy / n));
}

std::unique_ptr<PhDenseFlowStep>
dense(const char *method, PhFlowQuality quality = PhFlowQuality::Balanced) {
  PhFlowStepOptions options;
  options.quality = quality;
  std::string error;
  auto step = phCreateCvFlowProvider()->createDense(method, "", options, error);
  EXPECT_TRUE(step) << error;
  return step;
}

} // namespace

TEST(PhCvOpticalFlow, TheDenseWaysFindAPicturesMotionToAFraction) {
  const float dx = 2.5f, dy = -1.25f;
  const auto a = textured(320, 240);
  const auto b = textured(320, 240, dx, dy);
  for (const char *method : {"OpenCV DIS", "OpenCV Farneback"})
    for (const PhFlowQuality quality :
         {PhFlowQuality::Fast, PhFlowQuality::Balanced, PhFlowQuality::Fine}) {
      auto step = dense(method, quality);
      ASSERT_TRUE(step);
      PhImage flow;
      std::string error;
      ASSERT_TRUE(step->run(*a, *b, false, flow, error)) << error;
      EXPECT_EQ(flow.format(), PhPixelFormat::RG32F);
      EXPECT_EQ(flow.width(), 320);
      const PhVector2f m = meanIn(flow, 40, 40, 280, 200);
      EXPECT_NEAR(m.x(), dx, 0.1f) << method << " " << int(quality);
      EXPECT_NEAR(m.y(), dy, 0.1f) << method << " " << int(quality);
    }
}

TEST(PhCvOpticalFlow, WhatMovesIsToldFromWhatStays) {
  // The left half moves 3 pixels down; the right half stays.
  const auto moves = [](int x, int) { return x < 160; };
  const auto a = textured(320, 240, 0.0f, 0.0f, moves);
  const auto b = textured(320, 240, 0.0f, 3.0f, moves);
  for (const char *method : {"OpenCV DIS", "OpenCV Farneback"}) {
    auto step = dense(method);
    ASSERT_TRUE(step);
    PhImage flow;
    std::string error;
    ASSERT_TRUE(step->run(*a, *b, false, flow, error)) << error;
    const PhVector2f left = meanIn(flow, 30, 40, 130, 200);
    const PhVector2f right = meanIn(flow, 190, 40, 290, 200);
    EXPECT_NEAR(left.y(), 3.0f, 0.2f) << method;
    EXPECT_NEAR(right.y(), 0.0f, 0.2f) << method;
    // As the measure reads it: half the picture moves, downwards.
    const PhFlowMeasure measure = phMeasureFlow(flow, {}, 1.5f / 320.0f);
    EXPECT_NEAR(measure.activity, 0.5f, 0.08f) << method;
    EXPECT_NEAR(measure.direction, 90.0f, 5.0f) << method;
  }
}

TEST(PhCvOpticalFlow, ASequenceGoesOnFromTheFlowBefore) {
  PhFlowSequence sequence(dense("OpenCV DIS"));
  std::shared_ptr<PhImage> flow;
  std::string error;
  EXPECT_FALSE(sequence.push(textured(320, 240), 0, flow, error));
  for (int frame = 1; frame <= 4; ++frame) {
    ASSERT_TRUE(
        sequence.push(textured(320, 240, 1.5f * frame, 0.0f), 0, flow, error))
        << error;
    EXPECT_NEAR(meanIn(*flow, 40, 40, 280, 200).x(), 1.5f, 0.1f) << frame;
  }
}

TEST(PhCvOpticalFlow, LucasKanadeFollowsPointsToAFraction) {
  std::string error;
  auto step = phCreateCvFlowProvider()->createPoints("OpenCV Lucas-Kanade", "",
                                                     {}, error);
  ASSERT_TRUE(step) << error;
  PhPointTracker tracker(std::move(step));
  tracker.seed({{100.0f, 80.0f}, {200.0f, 150.0f}, {160.0f, 120.0f}});
  ASSERT_TRUE(tracker.track(textured(320, 240), error));
  for (int frame = 1; frame <= 5; ++frame)
    ASSERT_TRUE(
        tracker.track(textured(320, 240, 1.75f * frame, 0.5f * frame), error))
        << error;
  ASSERT_EQ(tracker.foundCount(), 3);
  const auto &points = tracker.points();
  EXPECT_NEAR(points[0].position.x(), 100.0f + 8.75f, 0.1f);
  EXPECT_NEAR(points[0].position.y(), 80.0f + 2.5f, 0.1f);
  EXPECT_NEAR(points[1].position.x(), 200.0f + 8.75f, 0.1f);
  EXPECT_LT(points[2].error, 0.1f); // the forward-backward check
}

TEST(PhCvOpticalFlow, APointThatIsCoveredIsLost) {
  std::string error;
  auto step = phCreateCvFlowProvider()->createPoints("OpenCV Lucas-Kanade", "",
                                                     {}, error);
  ASSERT_TRUE(step) << error;
  PhPointTracker tracker(std::move(step));
  tracker.seed({{60.0f, 120.0f}, {250.0f, 120.0f}});
  ASSERT_TRUE(tracker.track(textured(320, 240), error));
  // Something flat comes over the right point; the left one moves on.
  auto covered = textured(320, 240, 1.0f, 0.0f);
  for (int y = 90; y < 150; ++y)
    for (int x = 220; x < 280; ++x)
      std::fill_n(covered->data() + (static_cast<size_t>(y) * 320 + x) * 3, 3,
                  uint8_t(40));
  ASSERT_TRUE(tracker.track(covered, error)) << error;
  EXPECT_TRUE(tracker.points()[0].found);
  EXPECT_FALSE(tracker.points()[1].found);
}

namespace {

class PhCvOpticalFlowFixture : public ::testing::Test {
protected:
  static bool _ready;
  static void SetUpTestSuite() {
    _ready = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_ready)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_ready)
      GTEST_SKIP() << "engine init failed";
    server = PhEngine::getInstance().findSubsystem<PhProviderServer>();
    ASSERT_NE(server, nullptr);
    server->add(phCreateCvFlowProvider());
  }

  PhProviderServer *server = nullptr;
};

bool PhCvOpticalFlowFixture::_ready = false;

} // namespace

TEST_F(PhCvOpticalFlowFixture, TheNodesFindTheFlowAndFollowCorners) {
  EXPECT_EQ(phDefaultFlowMethod(PhFlowKind::Dense), "OpenCV DIS");
  EXPECT_EQ(phDefaultFlowMethod(PhFlowKind::Points), "OpenCV Lucas-Kanade");

  PhOpticalFlowNode flow;
  flow.setResolution(120); // half the picture
  flow.onAsyncReset();
  PhTrackPointsNode points;
  points.onAsyncReset();
  const float seed[] = {80.0f, 60.0f, 1.0f, 160.0f, 120.0f, 1.0f};
  points.findInput("points")->setValue(
      PhVariant(PhTensor::fromFloats({2, 3}, seed)));
  for (int frame = 0; frame < 3; ++frame) {
    auto picture = textured(320, 240, 2.0f * frame, 0.0f);
    for (PhAsyncGraphNode *node :
         std::initializer_list<PhAsyncGraphNode *>{&flow, &points}) {
      node->findInput("image")->setValue(PhVariant(picture));
      ASSERT_TRUE(node->prepareJob());
      node->runJob();
      node->publishResult();
    }
  }
  const auto found = flow.findOutput("flow")->value().getAs<PhImage>();
  ASSERT_TRUE(found) << flow.findOutput("error")->value().toString();
  EXPECT_EQ(found->width(), 160);
  // 2 pixels of the picture are 1 of the flow's.
  EXPECT_NEAR(meanIn(*found, 20, 20, 140, 100).x(), 1.0f, 0.1f);
  const auto rows = points.findOutput("points")->value().getAs<PhTensor>();
  ASSERT_TRUE(rows) << points.findOutput("error")->value().toString();
  EXPECT_NEAR(rows->floatData()[0], 84.0f, 0.1f);
  EXPECT_NEAR(rows->floatData()[4], 164.0f, 0.1f);
  EXPECT_EQ(points.findOutput("count")->value().toDouble(), 2.0);
}

// ── Real footage ──────────────────────────────────────────────────────────
//
// PHANTOM_FLOW_FOOTAGE: folders, separated by ':', each with frames/
// (frame_000.png ...) and reference/ (what Python's OpenCV found on the same
// frames, tools/flow_reference.py). There is no truth for real footage, so
// two things are asked: that the flow is the one OpenCV finds, and that it
// explains the picture -- the second frame, brought back along the flow,
// looks like the first.

namespace {

std::vector<std::filesystem::path> footage() {
  const char *value = std::getenv("PHANTOM_FLOW_FOOTAGE");
  std::vector<std::filesystem::path> folders;
  if (!value)
    return folders;
  std::string list = value;
  for (size_t start = 0; start <= list.size();) {
    size_t end = list.find(':', start);
    if (end == std::string::npos)
      end = list.size();
    if (end > start)
      folders.emplace_back(list.substr(start, end - start));
    start = end + 1;
  }
  return folders;
}

std::vector<std::shared_ptr<const PhImage>>
framesIn(const std::filesystem::path &folder) {
  std::vector<std::filesystem::path> paths;
  for (const auto &entry :
       std::filesystem::directory_iterator(folder / "frames"))
    if (entry.path().extension() == ".png")
      paths.push_back(entry.path());
  std::sort(paths.begin(), paths.end());
  std::vector<std::shared_ptr<const PhImage>> frames;
  for (const auto &path : paths) {
    PhImage loaded(path.string().c_str());
    frames.push_back(PhImageOps::convert(loaded, PhPixelFormat::RGB8));
  }
  return frames;
}

std::shared_ptr<PhImage> readFlo(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  char tag[4];
  int32_t size[2];
  if (!in.read(tag, 4) || std::string(tag, 4) != "PIEH" ||
      !in.read(reinterpret_cast<char *>(size), sizeof size))
    return nullptr;
  auto flow = std::make_shared<PhImage>(size[0], size[1], PhPixelFormat::RG32F);
  in.read(reinterpret_cast<char *>(flow->data()),
          static_cast<std::streamsize>(flow->totalBytes()));
  return in ? flow : nullptr;
}

float grey(const PhImage &rgb, float x, float y) {
  const int w = rgb.width(), h = rgb.height();
  x = std::clamp(x, 0.0f, w - 1.0f);
  y = std::clamp(y, 0.0f, h - 1.0f);
  const int x0 = static_cast<int>(x), y0 = static_cast<int>(y);
  const int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
  const float fx = x - x0, fy = y - y0;
  const auto at = [&](int px, int py) {
    const uint8_t *p = rgb.data() + (static_cast<size_t>(py) * w + px) * 3;
    return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
  };
  const float top = at(x0, y0) + fx * (at(x1, y0) - at(x0, y0));
  const float bottom = at(x0, y1) + fx * (at(x1, y1) - at(x0, y1));
  return top + fy * (bottom - top);
}

// How unlike the first frame the second is, brought back along the flow (or
// not brought back at all): the mean difference of grey, away from the edges.
float residual(const PhImage &first, const PhImage &second,
               const PhImage *flow) {
  double sum = 0.0;
  int n = 0;
  for (int y = 12; y < first.height() - 12; ++y)
    for (int x = 12; x < first.width() - 12; ++x) {
      const PhVector2f m =
          flow ? phFlowAt(*flow, static_cast<float>(x), static_cast<float>(y))
               : PhVector2f::Zero();
      sum +=
          std::abs(grey(first, static_cast<float>(x), static_cast<float>(y)) -
                   grey(second, x + m.x(), y + m.y()));
      ++n;
    }
  return static_cast<float>(sum / n);
}

float endpointError(const PhImage &a, const PhImage &b) {
  const float *p = reinterpret_cast<const float *>(a.data());
  const float *q = reinterpret_cast<const float *>(b.data());
  const size_t n = static_cast<size_t>(a.width()) * a.height();
  double sum = 0.0;
  for (size_t i = 0; i < n; ++i)
    sum += std::hypot(p[i * 2] - q[i * 2], p[i * 2 + 1] - q[i * 2 + 1]);
  return static_cast<float>(sum / n);
}

} // namespace

TEST(PhCvOpticalFlowFootage, TheFlowIsOpenCVsAndExplainsThePicture) {
  const auto folders = footage();
  if (folders.empty())
    GTEST_SKIP() << "PHANTOM_FLOW_FOOTAGE is not set";
  for (const auto &folder : folders) {
    const auto frames = framesIn(folder);
    ASSERT_GE(frames.size(), 3u) << folder;
    for (const char *method : {"dis", "farneback"})
      for (int q = 0; q < 3; ++q) {
        PhFlowSequence sequence(dense(
            std::string(method) == "dis" ? "OpenCV DIS" : "OpenCV Farneback",
            static_cast<PhFlowQuality>(q)));
        std::shared_ptr<PhImage> flow;
        std::string error;
        sequence.push(frames[0], 0, flow, error);
        double worst = 0.0, still = 0.0, moved = 0.0, ms = 0.0;
        for (size_t i = 1; i < frames.size(); ++i) {
          ASSERT_TRUE(sequence.push(frames[i], 0, flow, error)) << error;
          ms += sequence.milliseconds();
          char name[64];
          std::snprintf(name, sizeof name, "%s_%d_%03zu.flo", method, q, i);
          const auto reference = readFlo(folder / "reference" / name);
          ASSERT_TRUE(reference) << name;
          ASSERT_EQ(reference->width(), flow->width());
          worst = std::max<double>(worst, endpointError(*flow, *reference));
          still += residual(*frames[i - 1], *frames[i], nullptr);
          moved += residual(*frames[i - 1], *frames[i], flow.get());
        }
        const double pairs = static_cast<double>(frames.size() - 1);
        std::printf("%s %s q%d: %.3f px from OpenCV at worst; the picture "
                    "%.2f unlike still, %.2f along the flow; %.1f ms\n",
                    folder.filename().string().c_str(), method, q, worst,
                    still / pairs, moved / pairs, ms / pairs);
        EXPECT_LT(worst, 0.05) << folder << " " << method << q;
        if (const char *dump = std::getenv("PHANTOM_FLOW_DUMP"))
          for (const auto colours : {PhFlowColours::Wheel, PhFlowColours::Dark})
            phColorizeFlow(*flow, 0.0f, colours)
                ->save((std::filesystem::path(dump) /
                        (folder.filename().string() + "_" + method +
                         std::to_string(q) +
                         (colours == PhFlowColours::Dark ? "_dark" : "_wheel") +
                         ".png"))
                           .string()
                           .c_str());
        // Along the flow, the second frame is far nearer the first.
        EXPECT_LT(moved, still * 0.5) << folder << " " << method << q;
      }
  }
}

TEST(PhCvOpticalFlowFootage, LucasKanadeFollowsThePointsOpenCVDoes) {
  const auto folders = footage();
  if (folders.empty())
    GTEST_SKIP() << "PHANTOM_FLOW_FOOTAGE is not set";
  for (const auto &folder : folders) {
    const auto frames = framesIn(folder);
    std::vector<PhVector2f> seed;
    {
      std::ifstream in(folder / "reference" / "lk_seed.txt");
      float x, y;
      while (in >> x >> y)
        seed.emplace_back(x, y);
    }
    ASSERT_FALSE(seed.empty()) << folder;
    std::string error;
    PhPointTracker tracker(phCreateCvFlowProvider()->createPoints(
        "OpenCV Lucas-Kanade", "", {}, error));
    tracker.setMaxError(1.0f);
    tracker.seed(seed);
    ASSERT_TRUE(tracker.track(frames[0], error));
    int agreed = 0, compared = 0;
    float worst = 0.0f;
    for (size_t i = 1; i < frames.size(); ++i) {
      ASSERT_TRUE(tracker.track(frames[i], error)) << error;
      char name[32];
      std::snprintf(name, sizeof name, "lk_%03zu.txt", i);
      std::ifstream in(folder / "reference" / name);
      for (const PhTrackedPoint &point : tracker.points()) {
        float x, y, found;
        ASSERT_TRUE(in >> x >> y >> found);
        ++compared;
        agreed += point.found == (found > 0.5f);
        if (point.found && found > 0.5f)
          worst = std::max(worst, (point.position - PhVector2f(x, y)).length());
      }
    }
    std::printf("%s: %zu points, %d still found; found as OpenCV %.1f%%, "
                "%.4f px from it at worst\n",
                folder.filename().string().c_str(), seed.size(),
                tracker.foundCount(), 100.0 * agreed / compared, worst);
    EXPECT_GT(agreed, compared * 0.98) << folder;
    EXPECT_LT(worst, 0.05f) << folder;
  }
}

// A movie through the Optical Flow asset, as it would play in a scene. Set
// PHANTOM_FLOW_MOVIE (a movie taken by a hand-held camera: it moves all the
// time).
TEST_F(PhCvOpticalFlowFixture, AMovieFlowsAsItPlays) {
  const char *path = std::getenv("PHANTOM_FLOW_MOVIE");
  if (!path || !*path)
    GTEST_SKIP() << "PHANTOM_FLOW_MOVIE is not set";
  auto movie = std::make_shared<PhMovieResource>();
  ASSERT_TRUE(movie->loadSource(path));
  auto flow = std::make_shared<PhOpticalFlowResource>();
  flow->setSource(
      PhRef<PhResource>(std::static_pointer_cast<PhResource>(movie)));
  EXPECT_FALSE(flow->hasDeviceSource());
  flow->enable();
  const auto data = flow->find<PhCameraSensor>("Flow");
  const auto shown = flow->find<PhCameraSensor>("Picture");
  const auto start = std::chrono::steady_clock::now();
  while (data->frameCount() == 0 &&
         std::chrono::steady_clock::now() - start < std::chrono::seconds(20))
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  ASSERT_GT(data->frameCount(), 0u) << flow->getStatus().message;
  const uint64_t first = data->frameCount();
  PhFlowStatsNode stats;
  stats.onStart();
  float activity = 0.0f;
  int read = 0;
  for (int i = 0; i < 40; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const auto frame = data->latest();
    ASSERT_TRUE(frame && frame->image);
    stats.findInput("flow")->setValue(
        PhVariant(std::const_pointer_cast<PhImage>(frame->image)));
    stats.process();
    activity +=
        static_cast<float>(stats.findOutput("activity")->value().toDouble());
    ++read;
  }
  const uint64_t frames = data->frameCount() - first;
  const auto made = data->latest()->image;
  EXPECT_EQ(made->format(), PhPixelFormat::RG32F);
  EXPECT_EQ(std::min(made->width(), made->height()), 240); // the resolution
  ASSERT_TRUE(shown->latest());
  EXPECT_EQ(shown->latest()->image->format(), PhPixelFormat::RGB8);
  // A hand-held camera: most of the picture moves most of the time.
  EXPECT_GT(activity / read, 0.3f);
  EXPECT_GT(frames, 40u) << flow->getStatus().message;
  std::printf("%s; %.1f flows a second, %.0f%% of the picture moving\n",
              flow->getStatus().message.c_str(), frames / 4.0,
              100.0f * activity / read);
  if (const char *dump = std::getenv("PHANTOM_FLOW_DUMP"))
    shown->latest()->image->save(
        (std::filesystem::path(dump) / "movie_flow.png").string().c_str());
  flow->disable();
}
