#include "PhCvBoxTracking.hpp"

#include <PhEngine.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhProviderServer.hpp>
#include <cv/PhBoxTracking.hpp>
#include <cv/PhBoxTrackingProvider.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/cv/PhDetectPeopleNode.hpp>
#include <graph/nodes/cv/PhTrackBoxNode.hpp>
#include <ml/PhTensor.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/ml/PhModelResource.hpp>
#include "PhCvCornersNode.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#include <gtest/gtest.h>

// With the networks when they are given:
//   PHANTOM_BOX_TRACKER_MODELS  a folder (searched within) with
//                               object_tracking_vittrack_2023sep.onnx,
//                               nanotrack_backbone_sim.onnx and
//                               nanotrack_head_sim.onnx (opencv_zoo)
//   PHANTOM_BOX_FOOTAGE         folders, ':' between, each with frames/ and
//                               reference/ (tools/box_reference.py)

namespace {

std::string modelFile(const char *name) {
  const char *folder = std::getenv("PHANTOM_BOX_TRACKER_MODELS");
  if (!folder || !*folder)
    return {};
  for (const auto &entry :
       std::filesystem::recursive_directory_iterator(folder))
    if (entry.path().filename() == name)
      return entry.path().string();
  return {};
}

struct Way {
  const char *name; // the method
  const char *file; // the reference's name
  std::vector<std::string> models;
  // Whether it follows a change of size (KCF and MIL keep the box's).
  bool scales = true;
  // How much of Python's box it has to be on the footage, on average: the
  // same where the same code runs the same way; less where Python's pip
  // OpenCV computes otherwise (IPP, the dnn engine) and the difference adds
  // up frame by frame; 0 not compared -- OpenCV 5.0's ViT scaled its input
  // wrong (`1.0 / Scalar` is a quaternion's inverse), fixed in 5.1.
  double likePython = 0.999;
  // Whether it says when the thing is gone (Nano stays sure).
  bool knowsLost = false;
  // The share of frames its box's centre has to be on the thing. MIL draws
  // its features with C's rand(), the same at each start; only where all
  // threads share that (not on Windows) may another draw in between, and with
  // 6 of 100 other draws it slides off.
  double steady = 1.0;
  // How fast the thing moves for it, a share of the full pace (up to 6.5
  // pixels a frame): MOSSE, MedianFlow and TLD lose it at the full pace.
  float pace = 1.0f;
  // 0: its own test (MOSSE follows a thing that moves, not one that grows).
  bool grows = true;
};

// The ways there are here: the three with no model, and the networks whose
// models are given.
std::vector<Way> ways() {
  // CSRT drifts apart from pip's OpenCV (4.10 and 5.0 agree with each other
  // exactly): the two builds compute a little differently (IPP), and the
  // difference grows frame by frame. Neither is the wrong one -- on the
  // people clip, pip's slides off the person onto the pavement, ours stays.
  std::vector<Way> out{{"OpenCV CSRT", "csrt", {}, true, 0.5},
                       {"OpenCV KCF", "kcf", {}, false},
                       // Alone in a process MIL is Python's to the pixel;
                       // among other tests, other threads may draw from
                       // rand() too.
                       {"OpenCV MIL", "mil", {}, false, 0.0, false, 0.9}};
  if (const auto vit = modelFile("object_tracking_vittrack_2023sep.onnx");
      !vit.empty())
    out.push_back({"OpenCV ViT", "vit", {vit}, true, 0.0, true});
  const auto backbone = modelFile("nanotrack_backbone_sim.onnx");
  const auto head = modelFile("nanotrack_head_sim.onnx");
  if (!backbone.empty() && !head.empty())
    out.push_back({"OpenCV Nano", "nano", {backbone, head}, true, 0.85});
  const auto dasiam = modelFile("dasiamrpn_model.onnx");
  const auto cls1 = modelFile("dasiamrpn_kernel_cls1.onnx");
  const auto r1 = modelFile("dasiamrpn_kernel_r1.onnx");
  if (!dasiam.empty() && !cls1.empty() && !r1.empty())
    out.push_back(
        {"OpenCV DaSiamRPN", "dasiamrpn", {dasiam, cls1, r1}, true, 0.9});
  // MOSSE decides at its start: one pixel moved there, and it finds the
  // thing in every frame or in none (Python's too). A start that is just
  // over the line for one build is just under it for another.
  out.push_back(
      {"OpenCV MOSSE", "mosse", {}, false, 0.0, false, 1.0, 1.0f, false});
  out.push_back(
      {"OpenCV MedianFlow", "medianflow", {}, true, 0.999, false, 1.0, 0.5f});
  // TLD draws random numbers too, and jumps to what it finds again.
  out.push_back({"OpenCV TLD", "tld", {}, true, 0.0, false, 0.8, 0.5f});
  out.push_back({"OpenCV Boosting", "boosting", {}, false});
  return out;
}

float value(float u, float v, float a, float b) {
  return 128.0f + 60.0f * std::sin(u * a + v * b) +
         40.0f * std::cos(u * b * 0.7f - v * a * 1.3f);
}

// A still, finely textured background, and in front of it a thing of its own
// colours and pattern at `thing`.
std::shared_ptr<PhImage> scene(const PhRectf &thing, int width = 320,
                               int height = 240) {
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGB8);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      uint8_t *p = image->data() + (static_cast<size_t>(y) * width + x) * 3;
      const bool inside = x >= thing.x() && x < thing.x() + thing.width() &&
                          y >= thing.y() && y < thing.y() + thing.height();
      if (inside) {
        const float u = (x - thing.x()) * 48.0f / thing.width();
        const float v = (y - thing.y()) * 48.0f / thing.height();
        p[0] = static_cast<uint8_t>(
            std::clamp(value(u, v, 0.5f, 0.3f), 0.0f, 255.0f));
        p[1] = static_cast<uint8_t>(40 + (static_cast<int>(u / 8 + v / 8) % 2) *
                                             160);
        p[2] = 60;
      } else {
        const uint8_t g = static_cast<uint8_t>(
            std::clamp(value(x, y, 0.13f, 0.21f) * 0.6f + 40.0f, 0.0f, 255.0f));
        p[0] = static_cast<uint8_t>(g * 0.6f);
        p[1] = g;
        p[2] = static_cast<uint8_t>(std::min(255.0f, g * 1.2f));
      }
    }
  return image;
}

// Where the thing is at frame t: around a loop, growing a little.
PhRectf thingAt(float t) {
  const float size = 48.0f + 0.4f * t;
  const float cx = 160.0f + 80.0f * std::sin(t * 0.08f);
  const float cy = 120.0f + 50.0f * std::sin(t * 0.13f);
  return PhRectf(cx - size / 2, cy - size / 2, size, size);
}

std::unique_ptr<PhBoxTrackerStep> stepOf(const Way &way) {
  std::string error;
  auto step = phCreateCvBoxProvider()->createStep(way.name, way.models, error);
  EXPECT_TRUE(step) << way.name << ": " << error;
  return step;
}

std::vector<std::filesystem::path> footage() {
  std::vector<std::filesystem::path> folders;
  const char *value = std::getenv("PHANTOM_BOX_FOOTAGE");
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

} // namespace

TEST(PhCvBoxTracking, EachWayFollowsAThingThatMovesAndGrows) {
  for (const Way &way : ways()) {
    if (!way.grows)
      continue;
    PhBoxFollower follower(stepOf(way));
    std::string error;
    ASSERT_TRUE(follower.start(scene(thingAt(0)), thingAt(0), error))
        << way.name << ": " << error;
    double sum = 0.0;
    float worst = 1.0f;
    int on = 0;
    const int frames = 60;
    for (int t = 1; t <= frames; ++t) {
      const PhRectf thing = thingAt(t * way.pace);
      ASSERT_TRUE(follower.follow(scene(thing), error))
          << way.name << ": " << error;
      const float overlap = phBoxOverlap(follower.box(), thing);
      sum += overlap;
      worst = std::min(worst, overlap);
      on += thing.contains(follower.box().center());
    }
    std::printf("%s: %.2f of the thing on average, %.2f at worst, its centre "
                "on it %d of %d; %.1f ms\n",
                way.name, sum / frames, worst, on, frames,
                follower.milliseconds());
    EXPECT_TRUE(follower.found()) << way.name;
    EXPECT_GE(on, frames * way.steady) << way.name;
    // The thing grows by half: a box that keeps its size covers less of it.
    if (way.scales) {
      EXPECT_GT(sum / frames, 0.6) << way.name;
      EXPECT_GT(worst, 0.3f) << way.name;
    }
  }
}

// Whatever was drawn from rand() before; and it is not wound back for others.
TEST(PhCvBoxTracking, StartedAlikeMilFollowsAlike) {
  const auto followed = [](unsigned seed, int &drawnAfter) {
    std::srand(seed);
    std::string error;
    PhBoxFollower follower(
        phCreateCvBoxProvider()->createStep("OpenCV MIL", {}, error));
    std::vector<PhRectf> boxes;
    EXPECT_TRUE(follower.start(scene(thingAt(0)), thingAt(0), error)) << error;
    drawnAfter = std::rand();
    for (int t = 1; t <= 20; ++t) {
      EXPECT_TRUE(follower.follow(scene(thingAt(t)), error)) << error;
      boxes.push_back(follower.box());
    }
    return boxes;
  };
  int after[2] = {};
  // With the draws after 73 it slid off the thing.
  const auto one = followed(73, after[0]);
  const auto other = followed(5, after[1]);
  for (size_t i = 0; i < one.size(); ++i) {
    EXPECT_EQ(one[i].x(), other[i].x()) << i;
    EXPECT_EQ(one[i].y(), other[i].y()) << i;
  }
  EXPECT_NE(after[0], after[1]);
}

// A smooth grey picture with a speckled thing on it: spots at places of no
// pattern.
std::shared_ptr<PhImage> speckled(const PhRectf &thing) {
  constexpr int kWidth = 320, kHeight = 240;
  auto image = std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::RGB8);
  uint32_t seed = 12345;
  const auto next = [&] {
    seed = seed * 1664525u + 1013904223u;
    return static_cast<float>(seed >> 8) / static_cast<float>(1u << 24);
  };
  std::vector<std::array<float, 3>> spots(40);
  for (auto &spot : spots)
    spot = {next(), next(), 60.0f + 120.0f * next()};
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x) {
      float v = 90.0f + 20.0f * std::sin(x * 0.02f) * std::cos(y * 0.03f);
      const float u = (x - thing.x()) / thing.width();
      const float w = (y - thing.y()) / thing.height();
      if (u >= 0.0f && u < 1.0f && w >= 0.0f && w < 1.0f)
        for (const auto &spot : spots) {
          const float dx = u - spot[0], dy = w - spot[1];
          v += spot[2] * std::exp(-(dx * dx + dy * dy) * 300.0f);
        }
      std::fill_n(image->data() + (static_cast<size_t>(y) * kWidth + x) * 3, 3,
                  static_cast<uint8_t>(std::clamp(v, 0.0f, 255.0f)));
    }
  return image;
}

// MOSSE, as OpenCV 5 has it, loses most things at once -- this speckled one,
// three of the four clips -- and so does Python's 5.0; OpenCV 4.10's, the
// same source, follows more (the core beneath it changed). What is asked
// here is that it is run as it should be: it finds the thing where it learnt
// it, and leaves the box there.
TEST(PhCvBoxTracking, MosseFindsTheThingWhereItLearntIt) {
  const PhRectf thing(60.0f, 70.0f, 56.0f, 56.0f);
  const auto picture = speckled(thing);
  std::string error;
  PhBoxFollower follower(
      phCreateCvBoxProvider()->createStep("OpenCV MOSSE", {}, error));
  ASSERT_TRUE(follower.start(picture, thing, error)) << error;
  for (int t = 0; t < 5; ++t) {
    ASSERT_TRUE(follower.follow(picture, error)) << error;
    EXPECT_TRUE(follower.found()) << t;
  }
  EXPECT_GT(phBoxOverlap(follower.box(), thing), 0.8f);
}

TEST(PhCvBoxTracking, ANetworkLosesAThingThatIsGone) {
  for (const Way &way : ways()) {
    if (!way.knowsLost)
      continue;
    PhBoxFollower follower(stepOf(way));
    std::string error;
    ASSERT_TRUE(follower.start(scene(thingAt(0)), thingAt(0), error)) << error;
    ASSERT_TRUE(follower.follow(scene(thingAt(1)), error)) << error;
    EXPECT_TRUE(follower.found()) << way.name;
    // The background alone, for a while.
    bool lost = false;
    for (int t = 0; t < 10 && !lost; ++t) {
      ASSERT_TRUE(follower.follow(scene({0, 0, 0, 0}), error)) << error;
      lost = !follower.found();
    }
    std::printf("%s: score %.2f with nothing there\n", way.name,
                follower.score());
    EXPECT_TRUE(lost) << way.name;
  }
}

TEST(PhCvBoxTrackingFootage, EachWayFollowsAsPythonsOpenCVDoes) {
  const auto folders = footage();
  if (folders.empty())
    GTEST_SKIP() << "PHANTOM_BOX_FOOTAGE is not set";
  for (const auto &folder : folders) {
    std::vector<std::filesystem::path> paths;
    for (const auto &entry :
         std::filesystem::directory_iterator(folder / "frames"))
      paths.push_back(entry.path());
    std::sort(paths.begin(), paths.end());
    std::vector<std::shared_ptr<PhImage>> frames;
    for (const auto &path : paths) {
      PhImage loaded;
      PhReadImage(path.string(), loaded);
      frames.push_back(PhImageOps::convert(loaded, PhPixelFormat::RGB8));
    }
    float x, y, w, h;
    std::ifstream start(folder / "reference" / "box_start.txt");
    ASSERT_TRUE(start >> x >> y >> w >> h) << folder;
    for (const Way &way : ways()) {
      std::ifstream reference(folder / "reference" /
                              (std::string("box_") + way.file + ".txt"));
      if (!reference)
        continue;
      if (way.likePython <= 0.0)
        continue;
      auto step = stepOf(way);
      std::string error;
      PhRectf box(x, y, w, h);
      ASSERT_TRUE(step->start(*frames[0], box, error)) << error;
      double overlap = 0.0;
      float worst = 1.0f;
      int agreed = 0, compared = 0;
      // Ours, beside the reference, when PHANTOM_BOX_DUMP says where.
      std::ofstream mine;
      if (const char *dump = std::getenv("PHANTOM_BOX_DUMP"))
        mine.open(std::filesystem::path(dump) /
                  (folder.filename().string() + "_" + way.file + ".txt"));
      for (size_t i = 1; i < frames.size(); ++i) {
        float score = 0.0f;
        bool found = false;
        ASSERT_TRUE(step->follow(*frames[i], box, score, found, error))
            << error;
        float rx, ry, rw, rh, rfound, rscore;
        ASSERT_TRUE(reference >> rx >> ry >> rw >> rh >> rfound >> rscore);
        const float o = phBoxOverlap(box, PhRectf(rx, ry, rw, rh));
        overlap += o;
        worst = std::min(worst, o);
        agreed += found == (rfound > 0.5f);
        ++compared;
        mine << box.x() << ' ' << box.y() << ' ' << box.width() << ' '
             << box.height() << ' ' << found << ' ' << score << '\n';
      }
      std::printf("%s %s: %.3f of Python's box on average, %.3f at worst; "
                  "found as it %d of %d\n",
                  folder.filename().string().c_str(), way.name,
                  overlap / compared, worst, agreed, compared);
      EXPECT_GE(overlap / compared, way.likePython)
          << folder << " " << way.name;
      EXPECT_EQ(agreed, compared) << folder << " " << way.name;
    }
  }
}

namespace {

class PhCvBoxTrackingFixture : public ::testing::Test {
protected:
  static bool _ready;
  static void SetUpTestSuite() { _ready = PhEngine::instance().initialize(); }
  static void TearDownTestSuite() {
    if (_ready)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_ready)
      GTEST_SKIP() << "engine init failed";
    server = PhEngine::instance().findSubsystem<PhProviderServer>();
    ASSERT_NE(server, nullptr);
    server->add(phCreateCvBoxProvider());
  }

  PhProviderServer *server = nullptr;
};

bool PhCvBoxTrackingFixture::_ready = false;

} // namespace

TEST_F(PhCvBoxTrackingFixture, TrackBoxFollowsWithEachWay) {
  EXPECT_EQ(phDefaultBoxMethod(), "OpenCV CSRT");
  for (const Way &way : ways()) {
    if (!way.grows)
      continue;
    PhTrackBoxNode node;
    node.setMethod(way.name);
    if (!way.models.empty()) {
      auto model = std::make_shared<PhModelResource>();
      model->loadSource(way.models[0]);
      node.setModel(
          PhRef<PhResource>(std::static_pointer_cast<PhResource>(model)));
    }
    const auto setModel = [&](size_t i, auto setter) {
      if (way.models.size() <= i)
        return;
      auto model = std::make_shared<PhModelResource>();
      model->loadSource(way.models[i]);
      (node.*
       setter)(PhRef<PhResource>(std::static_pointer_cast<PhResource>(model)));
    };
    setModel(1, &PhTrackBoxNode::setSecondModel);
    setModel(2, &PhTrackBoxNode::setThirdModel);
    node.onAsyncReset();
    const PhRectf first = thingAt(0);
    const float row[] = {first.x(), first.y(), first.width(), first.height(),
                         1.0f};
    node.findInput("box")->setValue(
        PhVariant(PhTensor::fromFloats({1, 5}, row)));
    for (int t = 0; t <= 20; ++t) {
      node.findInput("image")->setValue(
          PhVariant(scene(thingAt(t * way.pace))));
      ASSERT_TRUE(node.prepareJob()) << way.name << " " << t;
      node.runJob();
      node.publishResult();
      ASSERT_EQ(node.findOutput("error")->value().toString(), "") << way.name;
    }
    const auto out = node.findOutput("box")->value().getAs<PhTensor>();
    ASSERT_TRUE(out) << way.name;
    const float *b = out->floatData();
    const PhRectf box(b[0], b[1], b[2], b[3]);
    if (way.steady >= 1.0)
      EXPECT_TRUE(thingAt(20 * way.pace).contains(box.center())) << way.name;
    if (way.scales)
      EXPECT_GT(phBoxOverlap(box, thingAt(20 * way.pace)), 0.5f) << way.name;
    EXPECT_TRUE(node.findOutput("found")->value().toBool()) << way.name;
  }
}

// What test.py of 2020 did, with the nodes: people found, the corners on
// them, one of them followed. Set PHANTOM_PEOPLE_MODEL (the person detector
// the Body Tracker uses, rtmlib's YOLOX) and PHANTOM_PEOPLE_IMAGE (a picture
// with people in it).
TEST_F(PhCvBoxTrackingFixture, PeopleFoundTheirCornersAndOneFollowed) {
  const char *modelPath = std::getenv("PHANTOM_PEOPLE_MODEL");
  const char *imagePath = std::getenv("PHANTOM_PEOPLE_IMAGE");
  if (!modelPath || !imagePath)
    GTEST_SKIP() << "PHANTOM_PEOPLE_MODEL / PHANTOM_PEOPLE_IMAGE not set";
  PhImage loaded;
  PhReadImage(imagePath, loaded);
  ASSERT_TRUE(loaded.isValid());
  auto picture = PhImageOps::convert(loaded, PhPixelFormat::RGB8);

  auto model = std::make_shared<PhModelResource>();
  model->loadSource(modelPath);
  PhDetectPeopleNode people;
  people.setModel(PhRef<PhModelResource>(model));
  people.onAsyncReset();
  people.findInput("image")->setValue(PhVariant(picture));
  ASSERT_TRUE(people.prepareJob());
  people.runJob();
  people.publishResult();
  ASSERT_EQ(people.findOutput("error")->value().toString(), "");
  const auto rows = people.findOutput("people")->value().getAs<PhTensor>();
  ASSERT_TRUE(rows);
  std::printf("%d people\n",
              static_cast<int>(people.findOutput("count")->value().toDouble()));
  EXPECT_GE(rows->dim(0), 5);
  if (const char *dump = std::getenv("PHANTOM_BOX_DUMP"))
    PhWriteImage((std::filesystem::path(dump) / "people.png").string(),
                 *people.findOutput("image")->value().getAs<PhImage>());

  // The corners on the people only.
  PhCvCornersNode corners;
  corners.findInput("image")->setValue(PhVariant(picture));
  corners.findInput("mask")->setValue(people.findOutput("mask")->value());
  corners.process();
  const auto found = corners.findOutput("corners")->value().getAs<PhTensor>();
  ASSERT_TRUE(found);
  for (int64_t i = 0; i < found->dim(0); ++i) {
    const PhVector2f at(found->floatData()[3 * i],
                        found->floatData()[3 * i + 1]);
    bool onSomeone = false;
    for (int64_t p = 0; p < rows->dim(0); ++p) {
      const float *r = rows->floatData() + 5 * p;
      // Refined below a pixel, a corner moves up to the refinement's window
      // (4 pixels) from where the mask let it be found.
      onSomeone |= PhRectf(r[0] - 4, r[1] - 4, r[2] + 8, r[3] + 8).contains(at);
    }
    EXPECT_TRUE(onSomeone) << at.x() << ", " << at.y();
  }

  // The most certain person followed into the picture moved 6 pixels right.
  auto moved = std::make_shared<PhImage>(picture->width(), picture->height(),
                                         PhPixelFormat::RGB8);
  for (int y = 0; y < picture->height(); ++y)
    for (int x = 0; x < picture->width(); ++x)
      std::memcpy(
          moved->data() + (static_cast<size_t>(y) * moved->width() + x) * 3,
          picture->data() +
              (static_cast<size_t>(y) * picture->width() + std::max(0, x - 6)) *
                  3,
          3);
  PhTrackBoxNode track;
  track.onAsyncReset();
  track.findInput("box")->setValue(people.findOutput("people")->value());
  for (const auto &frame : {picture, moved}) {
    track.findInput("image")->setValue(PhVariant(frame));
    ASSERT_TRUE(track.prepareJob());
    track.runJob();
    track.publishResult();
  }
  const auto followed = track.findOutput("box")->value().getAs<PhTensor>();
  ASSERT_TRUE(followed);
  EXPECT_NEAR(followed->floatData()[0], rows->floatData()[0] + 6.0f, 2.0f);
  EXPECT_NEAR(followed->floatData()[1], rows->floatData()[1], 2.0f);
  EXPECT_TRUE(track.findOutput("found")->value().toBool());
}
