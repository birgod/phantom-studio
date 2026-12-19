#include "cv/PhSegmentation.hpp"

#include "PhEngine.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "cv/PhObjects3d.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/range/PhRange.hpp"
#include "device/sensor/PhSensorRecording.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/cv/PhSegmentNode.hpp"
#include "ml/PhMlBackend.hpp"
#include "ml/PhTensor.hpp"
#include "resource/cv/PhSegmentationResource.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "PhTestProviders.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <numbers>
#include <random>
#include <set>
#include <thread>

#include <gtest/gtest.h>

namespace {

std::filesystem::path env(const char *name) {
  const char *value = std::getenv(name);
  return value ? std::filesystem::path(value) : std::filesystem::path();
}

PhTensorSpec spec(const std::string &name, std::vector<int64_t> shape,
                  PhTensorDType dtype = PhTensorDType::Float32) {
  return {name, std::move(shape), dtype};
}

std::shared_ptr<PhTensor> int64s(std::vector<int64_t> values) {
  auto t = std::make_shared<PhTensor>(
      std::vector<int64_t>{static_cast<int64_t>(values.size())},
      PhTensorDType::Int64);
  std::copy(values.begin(), values.end(),
            reinterpret_cast<int64_t *>(t->data()));
  return t;
}

std::shared_ptr<PhTensor> floats(std::vector<int64_t> shape,
                                 std::vector<float> values) {
  return PhTensor::fromFloats(std::move(shape), values.data());
}

// Masks [N, 1, h, w], each filled over its rectangle (x0, y0, x1, y1
// inclusive).
std::shared_ptr<PhTensor>
masksOf(int w, int h, const std::vector<std::array<int, 4>> &rects) {
  auto masks =
      PhTensor::zeros({static_cast<int64_t>(rects.size()), 1, h, w}); // all 0
  for (size_t i = 0; i < rects.size(); ++i)
    for (int y = rects[i][1]; y <= rects[i][3]; ++y)
      for (int x = rects[i][0]; x <= rects[i][2]; ++x)
        masks->floatData()[i * w * h + y * w + x] = 0.9f;
  return masks;
}

} // namespace

// The surer mask takes the pixels two share; a category COCO's 80 do not have
// and an unsure one are left out; boxes are around the pixels each got.
TEST(PhSegmentation, MasksBecomeSegmentsTheSurerTakingWhatTheyShare) {
  const int w = 40, h = 30;
  auto masks = masksOf(
      w, h,
      {{0, 0, 19, 19}, {10, 10, 29, 29}, {30, 0, 39, 5}, {30, 20, 39, 29}});
  // Person (1), car (3), a gap in COCO's ids (12), and an unsure car.
  const auto labels = int64s({1, 3, 12, 3});
  const auto scores = floats({4}, {0.7f, 0.9f, 0.95f, 0.3f});
  const auto boxes = floats(
      {4, 4}, {0, 0, 19, 19, 10, 10, 29, 29, 30, 0, 39, 5, 30, 20, 39, 29});
  const PhSegmentation s =
      phSegmentsOfMasks(*boxes, *labels, *scores, *masks, w, h, 0.5f);
  ASSERT_EQ(s.segments.size(), 2u);
  EXPECT_EQ(s.segments[0].label, 2); // car, the surer
  EXPECT_EQ(s.segments[0].pixels, 400u);
  EXPECT_EQ(s.segments[1].label, 0); // person
  EXPECT_EQ(s.segments[1].pixels, 400u - 100u);
  EXPECT_EQ(s.segmentAt(15, 15), 0);
  EXPECT_EQ(s.segmentAt(5, 5), 1);
  EXPECT_EQ(s.segmentAt(35, 2), -1);
  EXPECT_FLOAT_EQ(s.segments[1].width, 20.0f);
  EXPECT_FLOAT_EQ(s.segments[0].x, 10.0f);
}

// Each connected piece of a class is a segment: two apart are two, one too
// small is none, the background is none. On a grid half the picture's, the
// pieces come back at the picture's size.
TEST(PhSegmentation, PiecesOfAClassAreSegmentsAtThePicturesSize) {
  const int w = 32, h = 16, classes = 3;
  std::vector<float> scores(static_cast<size_t>(classes) * w * h, 0.0f);
  const auto set = [&](int c, int x0, int y0, int x1, int y1) {
    for (int y = y0; y <= y1; ++y)
      for (int x = x0; x <= x1; ++x)
        scores[c * w * h + y * w + x] = 5.0f;
  };
  // Background everywhere, class 1 twice, class 2 once and once too small.
  set(0, 0, 0, w - 1, h - 1);
  for (int c : {1, 2})
    for (int i = 0; i < w * h; ++i)
      scores[c * w * h + i] = 0.0f;
  const auto clear = [&](int x0, int y0, int x1, int y1) {
    for (int y = y0; y <= y1; ++y)
      for (int x = x0; x <= x1; ++x)
        scores[y * w + x] = 0.0f;
  };
  clear(2, 2, 7, 7);
  set(1, 2, 2, 7, 7);
  clear(20, 2, 25, 7);
  set(1, 20, 2, 25, 7);
  clear(10, 10, 15, 13);
  set(2, 10, 10, 15, 13);
  clear(30, 14, 30, 14);
  set(2, 30, 14, 30, 14);
  const auto tensor = floats({1, classes, h, w}, scores);
  const PhSegmentation s =
      phSegmentsOfClasses(*tensor, 2 * w, 2 * h, 0, 0.5f, 16);
  ASSERT_EQ(s.segments.size(), 3u);
  int ones = 0, twos = 0;
  for (const PhSegment &segment : s.segments) {
    ones += segment.label == 1;
    twos += segment.label == 2;
    EXPECT_GT(segment.score, 0.8f);
  }
  EXPECT_EQ(ones, 2);
  EXPECT_EQ(twos, 1);
  // Class 1's first piece, 2..7 on the grid, is about 4..15 in the picture.
  const int first = s.segmentAt(10, 10);
  ASSERT_GE(first, 0);
  EXPECT_EQ(s.segments[first].label, 1);
  EXPECT_NEAR(s.segments[first].x, 4.0f, 1.0f);
  EXPECT_NEAR(s.segments[first].width, 12.0f, 2.0f);
  EXPECT_EQ(s.segmentAt(61, 29), -1); // too small
  EXPECT_EQ(s.segmentAt(0, 0), -1);   // background

  const auto labels = phSegmentLabels(s);
  ASSERT_TRUE(labels);
  EXPECT_EQ(labels->data()[10 * 2 * w + 10], 2);
  EXPECT_EQ(labels->data()[0], 0);
}

namespace {

// A model of either kind that finds what is red: as a person (an instance
// model) or as class 1 (a semantic one). Keeps the size it was given.
class FakeSegmenter final : public PhMlSession {
public:
  explicit FakeSegmenter(bool instances) : _instances(instances) {}
  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override {
    if (_instances)
      return {spec("image", {3, -1, -1})};
    return {spec("input", {1, 3, -1, -1})};
  }
  std::vector<PhTensorSpec> outputSpecs() const override {
    if (_instances)
      return {spec("boxes", {-1, 4}),
              spec("labels", {-1}, PhTensorDType::Int64), spec("scores", {-1}),
              spec("masks", {-1, 1, -1, -1})};
    return {spec("out", {1, 2, -1, -1})};
  }
  PhTensorMap run(const PhTensorMap &inputs) override {
    const auto &picture = inputs.begin()->second;
    const int64_t h = picture->dim(picture->rank() - 2);
    const int64_t w = picture->dim(picture->rank() - 1);
    given = {w, h};
    // Red: well more red than green, whichever way the values are scaled.
    const float *r = picture->floatData();
    const float *g = r + h * w;
    const auto red = [&](int64_t i) { return r[i] > g[i] + 0.5f; };
    if (_instances) {
      auto masks = PhTensor::zeros({1, 1, h, w});
      float x0 = w, y0 = h, x1 = 0, y1 = 0;
      for (int64_t i = 0; i < h * w; ++i)
        if (red(i)) {
          masks->floatData()[i] = 1.0f;
          x0 = std::min(x0, static_cast<float>(i % w));
          x1 = std::max(x1, static_cast<float>(i % w));
          y0 = std::min(y0, static_cast<float>(i / w));
          y1 = std::max(y1, static_cast<float>(i / w));
        }
      return {{"boxes", floats({1, 4}, {x0, y0, x1, y1})},
              {"labels", int64s({1})},
              {"scores", floats({1}, {0.9f})},
              {"masks", masks}};
    }
    auto scores = PhTensor::zeros({1, 2, h, w});
    for (int64_t i = 0; i < h * w; ++i)
      scores->floatData()[(red(i) ? h * w : 0) + i] = 4.0f;
    return {{"out", scores}};
  }
  std::pair<int64_t, int64_t> given;

private:
  bool _instances;
};

// A picture whose left half is red.
std::shared_ptr<PhImage> redLeft(int w, int h) {
  auto picture = std::make_shared<PhImage>(w, h, PhPixelFormat::RGB8);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      uint8_t *p = picture->data() + (static_cast<size_t>(y) * w + x) * 3;
      p[0] = x < w / 2 ? 230 : 40;
      p[1] = p[2] = 40;
    }
  return picture;
}

} // namespace

TEST(PhSegmentation, ASegmenterTellsTheKindsApartAndSizesThePicture) {
  const auto owned = redLeft(1280, 720);
  const PhImage &picture = *owned;

  auto instances = std::make_unique<FakeSegmenter>(true);
  auto *instancesSession = instances.get();
  PhSegmenter instanceModel(std::move(instances));
  ASSERT_EQ(instanceModel.kind(), PhSegmenterKind::Instances);
  PhSegmentation s = instanceModel.segment(picture);
  // An instance model takes the picture as it is.
  EXPECT_EQ(instancesSession->given,
            std::make_pair(int64_t{1280}, int64_t{720}));
  ASSERT_EQ(s.segments.size(), 1u);
  EXPECT_EQ(s.segments[0].label, 0); // a person
  EXPECT_EQ(s.segments[0].pixels, 640u * 720u);

  auto semantic = std::make_unique<FakeSegmenter>(false);
  auto *semanticSession = semantic.get();
  PhSegmenter semanticModel(std::move(semantic));
  ASSERT_EQ(semanticModel.kind(), PhSegmenterKind::Semantic);
  EXPECT_EQ(semanticModel.classCount(), 2);
  semanticModel.setClassNames({"background", "person"});
  s = semanticModel.segment(picture);
  // The longer side shrunk to 640, the answer at the picture's size.
  EXPECT_EQ(semanticSession->given, std::make_pair(int64_t{640}, int64_t{360}));
  ASSERT_EQ(s.segments.size(), 1u);
  EXPECT_EQ(s.segments[0].label, 1);
  EXPECT_NEAR(s.segments[0].width, 640.0f, 2.0f);
  EXPECT_EQ(s.segmentAt(100, 100), 0);
  EXPECT_EQ(s.segmentAt(1000, 100), -1);
}

// ── Things in 3D ─────────────────────────────────────────────────────────

TEST(PhObjects3d, PointsThatTouchAreOneGroup) {
  std::vector<PhVector3f> points;
  for (int i = 0; i < 100; ++i)
    points.emplace_back(0.01f * (i % 10), 0.01f * (i / 10), 1.0f);
  for (int i = 0; i < 60; ++i)
    points.emplace_back(0.5f + 0.01f * (i % 10), 0.01f * (i / 10), 1.0f);
  points.emplace_back(3.0f, 0.0f, 1.0f); // alone
  const auto groups = phClusterPoints(points, 0.05f, 10);
  ASSERT_EQ(groups.size(), 2u);
  EXPECT_EQ(groups[0].size(), 100u);
  EXPECT_EQ(groups[1].size(), 60u);
  EXPECT_EQ(groups[1].front(), 100u);
}

// The box around a turned box's surface is that box.
TEST(PhObjects3d, AnUprightBoxFitsATurnedBox) {
  const float yaw = 30.0f * std::numbers::pi_v<float> / 180.0f;
  const Eigen::Vector3f x(std::cos(yaw), 0.0f, -std::sin(yaw));
  const Eigen::Vector3f z(std::sin(yaw), 0.0f, std::cos(yaw));
  const Eigen::Vector3f centre(1.0f, 0.5f, 2.0f);
  const Eigen::Vector3f half(0.3f, 0.5f, 0.2f);
  PhObject3d object;
  std::mt19937 random(3);
  std::uniform_real_distribution<float> any(-1.0f, 1.0f);
  for (int i = 0; i < 3000; ++i) {
    Eigen::Vector3f local(any(random), any(random), any(random));
    // Onto one of the faces.
    const int face = i % 3;
    local[face] = local[face] < 0 ? -1.0f : 1.0f;
    const Eigen::Vector3f p = centre + x * local.x() * half.x() +
                              Eigen::Vector3f::UnitY() * local.y() * half.y() +
                              z * local.z() * half.z();
    object.points.emplace_back(p);
  }
  phUprightBox(object);
  EXPECT_NEAR(object.centre.x(), 1.0f, 0.01f);
  EXPECT_NEAR(object.centre.y(), 0.5f, 0.01f);
  EXPECT_NEAR(object.centre.z(), 2.0f, 0.01f);
  EXPECT_NEAR(object.size.y(), 1.0f, 0.01f);
  // Its x along the box's x, or along its z with the sizes the other way.
  const float degrees = object.yaw * 180.0f / std::numbers::pi_v<float>;
  if (std::abs(degrees - 30.0f) < 1.0f) {
    EXPECT_NEAR(object.size.x(), 0.6f, 0.01f);
    EXPECT_NEAR(object.size.z(), 0.4f, 0.01f);
  } else {
    EXPECT_NEAR(degrees, -60.0f, 1.0f);
    EXPECT_NEAR(object.size.x(), 0.4f, 0.01f);
    EXPECT_NEAR(object.size.z(), 0.6f, 0.01f);
  }
}

TEST(PhObjects3d, TheFloorIsTheLowestBigLevelSurface) {
  std::vector<PhVector3f> points;
  std::mt19937 random(9);
  std::normal_distribution<float> noise(0.0f, 0.005f);
  for (int i = 0; i < 2000; ++i)
    points.emplace_back(0.04f * (i % 50), -1.2f + noise(random),
                        0.04f * (i / 50));
  for (int i = 0; i < 1500; ++i)
    points.emplace_back(0.03f * (i % 30), -0.45f + noise(random),
                        2.0f + 0.03f * (i / 30));
  for (int i = 0; i < 20; ++i) // below it: holes in the depth
    points.emplace_back(0.0f, -1.6f - 0.01f * i, 1.0f);
  // Leaning a little, as a level frame off by a degree or two leaves it.
  for (PhVector3f &p : points)
    p = PhVector3f(p.x(), p.y() + 0.03f * p.x(), p.z());
  const auto floor = phFloorPlane(points);
  ASSERT_TRUE(floor);
  EXPECT_NEAR(floor->normal.y(), 1.0f, 0.001f);
  EXPECT_NEAR(floor->normal.x(), -0.03f, 0.002f);
  EXPECT_NEAR(floor->distance, -1.2f, 0.01f);
  EXPECT_FALSE(phFloorPlane({PhVector3f(0, 0, 1)}, 0.03f, 2.0f));
}

namespace {

// A room seen by a level camera at the origin, looking along +z: a floor a
// metre below, a wall far off, and upright boxes on the floor. Each pixel's
// depth, and which box it saw (-1 the floor or the wall).
struct Scene {
  struct Box {
    Eigen::Vector3f low, high;
  };
  std::vector<Box> boxes;
  float floor = -1.0f;
  float wall = 6.0f;
};

PhCameraIntrinsics lens() {
  PhCameraIntrinsics in;
  in.width = 320;
  in.height = 240;
  in.fx = in.fy = 260.0f;
  in.cx = 159.5f;
  in.cy = 119.5f;
  return in;
}

std::shared_ptr<PhImage> render(const Scene &scene, std::vector<int> &hit) {
  const PhCameraIntrinsics in = lens();
  auto depth =
      std::make_shared<PhImage>(in.width, in.height, PhPixelFormat::R32F);
  auto *d = reinterpret_cast<float *>(depth->data());
  hit.assign(static_cast<size_t>(in.width) * in.height, -1);
  for (int v = 0; v < in.height; ++v)
    for (int u = 0; u < in.width; ++u) {
      const PhVector3f o =
          in.deproject(static_cast<float>(u), static_cast<float>(v), 1.0f);
      // A ray in the scene's axes, z = 1 along it.
      const Eigen::Vector3f dir(o.x(), -o.y(), 1.0f);
      float best = scene.wall;
      int which = -1;
      if (dir.y() < 0.0f)
        best = std::min(best, scene.floor / dir.y());
      for (size_t b = 0; b < scene.boxes.size(); ++b) {
        const auto &box = scene.boxes[b];
        float t0 = 0.0f, t1 = 1e9f;
        for (int a = 0; a < 3; ++a) {
          if (std::abs(dir[a]) < 1e-9f) {
            if (0.0f < box.low[a] || 0.0f > box.high[a])
              t0 = 1e9f;
            continue;
          }
          const float ta = box.low[a] / dir[a], tb = box.high[a] / dir[a];
          t0 = std::max(t0, std::min(ta, tb));
          t1 = std::min(t1, std::max(ta, tb));
        }
        if (t0 <= t1 && t0 < best) {
          best = t0;
          which = static_cast<int>(b);
        }
      }
      d[v * in.width + u] = best; // z, as dir.z() is 1
      hit[v * in.width + u] = which;
    }
  return depth;
}

// The pixels of each named box as one segment, grown by `bleed` pixels onto
// what is around, as a model's masks are.
PhSegmentation segmentsOf(const std::vector<int> &hit,
                          const std::vector<std::vector<int>> &named,
                          int bleed) {
  const PhCameraIntrinsics in = lens();
  PhSegmentation s;
  s.width = in.width;
  s.height = in.height;
  s.at.assign(hit.size(), 0);
  for (size_t n = 0; n < named.size(); ++n) {
    s.segments.push_back({0, 0.9f, 0, 0, 0, 0, 0});
    for (int v = 0; v < in.height; ++v)
      for (int u = 0; u < in.width; ++u) {
        bool on = false;
        for (int dv = -bleed; dv <= bleed && !on; ++dv)
          for (int du = -bleed; du <= bleed && !on; ++du) {
            const int x = u + du, y = v + dv;
            if (x < 0 || y < 0 || x >= in.width || y >= in.height)
              continue;
            for (const int b : named[n])
              on = on || hit[y * in.width + x] == b;
          }
        if (on && !s.at[v * in.width + u]) {
          s.at[v * in.width + u] = static_cast<uint16_t>(n + 1);
          ++s.segments[n].pixels;
        }
      }
  }
  return s;
}

} // namespace

// A person (a named box) and a box no segment names stand on the floor in
// front of a wall. The person is found as a person, its mask's bleed onto the
// wall left behind; the box as a thing of no class; the floor and the wall
// as nothing.
TEST(PhObjects3d, ThingsOnTheFloorAreFoundTheNamedAsTheirClass) {
  Scene scene;
  scene.boxes.push_back({{-0.25f, -1.0f, 3.0f}, {0.25f, 0.7f, 3.3f}});
  scene.boxes.push_back({{0.8f, -1.0f, 2.5f}, {1.4f, -0.4f, 3.1f}});
  std::vector<int> hit;
  const auto depth = render(scene, hit);
  const PhSegmentation s = segmentsOf(hit, {{0}}, 3);

  const PhDepthPoints seen =
      phDepthPoints(*depth, lens(), PhMatrix4f::Identity(), 1, 0.0f, &s);
  const auto floor = phFloorPlane(seen.points);
  ASSERT_TRUE(floor);
  EXPECT_NEAR(floor->distance, -1.0f, 0.01f);
  const auto objects =
      phFindObjects3d(seen, &s, false, floor, PhObjects3dOptions{});
  ASSERT_EQ(objects.size(), 2u);
  const PhObject3d *person = nullptr, *box = nullptr;
  for (const PhObject3d &o : objects)
    (o.label == 0 ? person : box) = &o;
  ASSERT_TRUE(person && box);
  EXPECT_FLOAT_EQ(person->score, 0.9f);
  // Seen from the front: its face, from the floor's margin up.
  EXPECT_NEAR(person->centre.x(), 0.0f, 0.02f);
  EXPECT_NEAR(person->size.x(), 0.5f, 0.03f);
  EXPECT_NEAR(person->centre.z(), 3.0f, 0.05f);
  EXPECT_NEAR(person->centre.y() + 0.5f * person->size.y(), 0.7f, 0.02f);
  for (const PhVector3f &p : person->points)
    EXPECT_LT(p.z(), 3.35f); // nothing of the wall
  // Its top seen from below a slant, its side too: one box, not slices.
  EXPECT_NEAR(box->size.z(), 0.6f, 0.1f);
  EXPECT_EQ(box->label, -1);
  EXPECT_NEAR(box->centre.x(), 1.1f, 0.05f);
  EXPECT_NEAR(box->centre.y() + 0.5f * box->size.y(), -0.4f, 0.02f);
}

// Two people one behind the other, one piece in a semantic picture: apart,
// they are two.
TEST(PhObjects3d, ASemanticPieceComesApartInDepth) {
  Scene scene;
  scene.boxes.push_back({{-0.5f, -1.0f, 2.0f}, {0.0f, 0.7f, 2.3f}});
  scene.boxes.push_back({{-0.2f, -1.0f, 3.5f}, {0.4f, 0.8f, 3.8f}});
  std::vector<int> hit;
  const auto depth = render(scene, hit);
  const PhSegmentation s = segmentsOf(hit, {{0, 1}}, 0);
  const PhDepthPoints seen =
      phDepthPoints(*depth, lens(), PhMatrix4f::Identity(), 1, 0.0f, &s);
  PhObjects3dOptions options;
  options.unnamed = false;
  const auto floor = phFloorPlane(seen.points);
  EXPECT_EQ(phFindObjects3d(seen, &s, false, floor, options).size(), 1u);
  const auto apart = phFindObjects3d(seen, &s, true, floor, options);
  ASSERT_EQ(apart.size(), 2u);
  EXPECT_EQ(apart[0].label, 0);
  EXPECT_EQ(apart[1].label, 0);
  EXPECT_NE(std::round(apart[0].centre.z()), std::round(apart[1].centre.z()));
}

// The real models on a picture, against the same steps in Python with
// onnxruntime (each pixel's class + 1 as a PNG). Set
// PHANTOM_SEGMENTATION_MODELS (a folder with maskrcnn.onnx, lraspp.onnx and
// deeplab.onnx -- any of them -- as torchvision exports them, the semantic
// ones with their class names in their metadata), PHANTOM_SEGMENTATION_IMAGE
// and PHANTOM_SEGMENTATION_REFERENCE (the folder of the PNGs, named after the
// models).
TEST(PhSegmentationModels, TheModelsSegmentAsTheReferenceDid) {
  const auto models = env("PHANTOM_SEGMENTATION_MODELS");
  const auto imagePath = env("PHANTOM_SEGMENTATION_IMAGE");
  const auto reference = env("PHANTOM_SEGMENTATION_REFERENCE");
  if (models.empty() || imagePath.empty() || reference.empty())
    GTEST_SKIP() << "PHANTOM_SEGMENTATION_* are not set";
  ASSERT_TRUE(PhEngine::instance().initialize());
  PhImage picture;
  PhReadImage(imagePath.string(), picture);
  ASSERT_TRUE(picture.isValid());
  int tried = 0;
  for (const char *name : {"maskrcnn", "lraspp", "deeplab"}) {
    const auto file = models / (std::string(name) + ".onnx");
    if (!std::filesystem::exists(file))
      continue;
    ++tried;
    PhModelDesc desc;
    desc.path = file.string();
    auto session = phCreateMlSession(desc);
    ASSERT_TRUE(session) << "no ML backend reads .onnx (PH_ENABLE_ONNXRUNTIME)";
    PhSegmenter segmenter(std::move(session));
    ASSERT_TRUE(segmenter.isValid()) << name << ": " << segmenter.problem();
    const auto began = std::chrono::steady_clock::now();
    const PhSegmentation s = segmenter.segment(picture, 0.5f, 1);
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - began)
                          .count();
    // A semantic model's every piece, as the reference has them.
    const PhSegmentation all = segmenter.kind() == PhSegmenterKind::Semantic
                                   ? segmenter.segment(picture, 0.0f, 1)
                                   : s;
    const auto labels = phSegmentLabels(all);
    ASSERT_TRUE(labels);
    PhImage expected;
    PhReadImage((reference / (std::string(name) + ".png")).string(), expected);
    ASSERT_TRUE(expected.isValid()) << name;
    const auto grey = PhImageOps::convert(expected, PhPixelFormat::R8);
    ASSERT_EQ(grey->width(), labels->width());
    size_t same = 0;
    const size_t n = static_cast<size_t>(labels->width()) * labels->height();
    for (size_t i = 0; i < n; ++i)
      same += labels->data()[i] == grey->data()[i];
    const double agreement = static_cast<double>(same) / n;
    EXPECT_GT(agreement, 0.995) << name;
    std::printf("%s: %zu segments, agreement %.5f, %.0f ms\n", name,
                s.segments.size(), agreement, ms);
  }
  EXPECT_GT(tried, 0) << "no model in " << models;
  PhEngine::instance().finalize();
}

// ── The asset and the node ───────────────────────────────────────────────

namespace {

// Reads ".fakesemantic" and ".fakeinstances" files as the two fakes.
class FakeSegmentationBackend final : public PhMlBackend {
public:
  std::string name() const override { return "fakesegmentation"; }
  std::vector<std::string> supportedExtensions() const override {
    return {".fakesemantic", ".fakeinstances"};
  }
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &desc) override {
    return std::make_unique<FakeSegmenter>(
        std::filesystem::path(desc.path).extension() == ".fakeinstances");
  }
};

// A depth camera seeing a room (Scene), its colour red where `red` boxes are.
class FakeDepthCamera final : public PhSensorSourceResource {
public:
  FakeDepthCamera() { setSensors({depth}); }
  std::shared_ptr<PhDepthSensor> depth =
      std::make_shared<PhDepthSensor>("Depth");
  int64_t time = 1'000'000'000;
  void show(const Scene &scene, const std::vector<int> &red) {
    std::vector<int> hit;
    PhDepthFrame frame;
    frame.depth = render(scene, hit);
    frame.intrinsics = lens();
    auto colour = std::make_shared<PhImage>(
        frame.intrinsics.width, frame.intrinsics.height, PhPixelFormat::RGB8);
    for (size_t i = 0; i < hit.size(); ++i) {
      const bool isRed = std::ranges::find(red, hit[i]) != red.end();
      colour->data()[i * 3] = isRed ? 230 : 90;
      colour->data()[i * 3 + 1] = colour->data()[i * 3 + 2] = 90;
    }
    frame.color = colour;
    time += 33'000'000;
    frame.stamp.hostTimeNs = time;
    depth->publish(std::move(frame));
  }
};

bool waitFor(const std::function<bool()> &condition, double seconds = 8.0) {
  const auto start = std::chrono::steady_clock::now();
  while (std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
             .count() < seconds) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return condition();
}

class PhSegmentationFixture : public ::testing::Test {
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
    providers = std::make_unique<PhTestProviders>();
    providers->add(std::make_shared<FakeSegmentationBackend>());
  }
  void TearDown() override { providers.reset(); }
  std::shared_ptr<PhModelResource> model(const char *file,
                                         const char *classes = "") {
    auto resource = std::make_shared<PhModelResource>();
    resource->loadSource(file);
    resource->setClassNames(classes);
    return resource;
  }
  std::unique_ptr<PhTestProviders> providers;
};

bool PhSegmentationFixture::_ready = false;

} // namespace

TEST_F(PhSegmentationFixture, TheNodeGivesSegmentsAsDetectObjectsGivesBoxes) {
  PhSegmentNode node;
  node.findInput("image")->setValue(PhVariant(redLeft(64, 48)));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_NE(node.findOutput("error")->value().toString(), "");

  node.setModel(
      PhRef<PhModelResource>(model("red.fakesemantic", "background, person")));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  const auto rows = node.findOutput("segments")->value().getAs<PhTensor>();
  ASSERT_TRUE(rows);
  ASSERT_EQ(rows->dim(0), 1);
  ASSERT_EQ(rows->dim(1), 6);
  EXPECT_FLOAT_EQ(rows->floatData()[0], 0.0f);  // x
  EXPECT_FLOAT_EQ(rows->floatData()[2], 32.0f); // width
  EXPECT_FLOAT_EQ(rows->floatData()[5], 1.0f);  // label
  EXPECT_EQ(node.findOutput("names")->value().toString(), "background, person");
  const auto mask = node.findOutput("mask")->value().getAs<PhImage>();
  const auto labels = node.findOutput("labels")->value().getAs<PhImage>();
  ASSERT_TRUE(mask && labels);
  EXPECT_EQ(mask->data()[10 * 64 + 5], 255);
  EXPECT_EQ(mask->data()[10 * 64 + 50], 0);
  EXPECT_EQ(labels->data()[10 * 64 + 5], 2);

  // Kept only of other classes, there is none.
  node.setClasses("chair");
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_EQ(node.findOutput("count")->value().toDouble(), 0.0);
}

// A depth camera looking at a room with a person and a box in it: without a
// model both are things of no class; with one, the person is a person,
// standing on the floor, and keeps its id.
TEST_F(PhSegmentationFixture, ADepthCamerasThingsAreFoundAndNamed) {
  Scene scene;
  scene.boxes.push_back({{-0.6f, -1.0f, 3.0f}, {-0.1f, 0.7f, 3.3f}});
  scene.boxes.push_back({{0.8f, -1.0f, 2.5f}, {1.4f, -0.4f, 3.1f}});
  auto camera = std::make_shared<FakeDepthCamera>();
  auto segmentation = std::make_shared<PhSegmentationResource>();
  segmentation->setSource(PhRef<PhSensorSourceResource>(camera));
  EXPECT_EQ(segmentation->sensorOptions(), "Depth");
  segmentation->enable();
  const auto objects = segmentation->find<PhObjectSensor>("Objects");
  const auto points = segmentation->find<PhPointCloudSensor>("Points");
  const auto picture = segmentation->find<PhCameraSensor>("Picture");
  ASSERT_TRUE(objects && points && picture);

  const auto found = [&](size_t count, bool named) {
    return waitFor([&] {
      camera->show(scene, {0});
      const auto frame = objects->latest();
      if (!frame || frame->objects.size() != count)
        return false;
      return std::ranges::any_of(frame->objects, [&](const auto &o) {
        return named == (o.label == "person");
      });
    });
  };
  ASSERT_TRUE(found(2, false))
      << segmentation->status().message << ", "
      << (objects->latest() ? objects->latest()->objects.size() : 0)
      << " objects: " <<
      [&] {
        std::string said;
        if (const auto frame = objects->latest())
          for (const auto &o : frame->objects)
            said += std::format("[{} at {:.2f} {:.2f} {:.2f}, {:.2f} x {:.2f} "
                                "x {:.2f}] ",
                                o.label, o.position.x(), o.position.y(),
                                o.position.z(), o.width, o.height, o.depth);
        return said;
      }();
  for (const PhTrackedObject &o : objects->latest()->objects)
    EXPECT_EQ(o.label, "");

  segmentation->setModel(
      PhRef<PhModelResource>(model("red.fakesemantic", "background, person")));
  ASSERT_TRUE(found(2, true)) << segmentation->status().message;
  const auto frame = objects->latest();
  const auto person = std::ranges::find(frame->objects, std::string("person"),
                                        &PhTrackedObject::label);
  ASSERT_NE(person, frame->objects.end());
  EXPECT_GT(person->score, 0.9f);
  EXPECT_NEAR(person->position.x(), -0.35f, 0.03f);
  EXPECT_NEAR(person->position.y(), -0.96f, 0.03f); // on the floor
  EXPECT_NEAR(person->position.z(), 3.0f, 0.05f);
  EXPECT_NEAR(person->height, 1.66f, 0.04f);
  // Less the segment's edge pixels, left out for a mask's bleed.
  EXPECT_NEAR(person->width, 0.5f, 0.05f);
  const int id = person->id;
  for (int i = 0; i < 5; ++i)
    camera->show(scene, {0});
  ASSERT_TRUE(waitFor(
      [&] { return objects->latest()->stamp.hostTimeNs == camera->time; }));
  EXPECT_TRUE(std::ranges::any_of(objects->latest()->objects, [&](auto &o) {
    return o.id == id && o.label == "person";
  }));
  ASSERT_TRUE(points->latest() && points->latest()->points);
  EXPECT_GT(points->latest()->points->pointCount(), 500u);
  ASSERT_TRUE(picture->latest() && picture->latest()->image);
  EXPECT_EQ(picture->latest()->image->format(), PhPixelFormat::RGBA8);
  segmentation->disable();
}

// A recorded walk through the Segmentation asset, as it would be live: each
// depth frame (and the IMU's samples before it) published, then waited for.
// Set PHANTOM_SEGMENTATION_TAKE (a Sensor Recorder's .mcap of a depth camera
// with its colour), PHANTOM_SEGMENTATION_MODEL (a segmentation .onnx; none
// finds things without classes) and PHANTOM_SEGMENTATION_OUT (a folder) for
// the painted pictures every second.
TEST_F(PhSegmentationFixture, ARecordedWalkIsLookedAt) {
  const auto take = env("PHANTOM_SEGMENTATION_TAKE");
  if (take.empty())
    GTEST_SKIP() << "PHANTOM_SEGMENTATION_TAKE is not set";
  PhSensorRecordingReader reader;
  std::string error;
  ASSERT_TRUE(reader.open(take, error)) << error;

  class Played final : public PhSensorSourceResource {
  public:
    Played() { setSensors({depth, imu}); }
    std::shared_ptr<PhDepthSensor> depth =
        std::make_shared<PhDepthSensor>("Depth");
    std::shared_ptr<PhImuSensor> imu =
        std::make_shared<PhImuSensor>("IMU", 512);
  };
  auto camera = std::make_shared<Played>();
  int depthAt = -1, imuAt = -1;
  for (size_t i = 0; i < reader.sensors().size(); ++i) {
    const PhRecordedSensor &sensor = reader.sensors()[i];
    if (sensor.kind == PhDepthFrame::kKind) {
      depthAt = static_cast<int>(i);
      camera->depth->setToDevice(sensor.toDevice);
    } else if (sensor.kind == PhImuFrame::kKind) {
      imuAt = static_cast<int>(i);
      camera->imu->setToDevice(sensor.toDevice);
    }
  }
  ASSERT_GE(depthAt, 0) << "no depth in the take";

  auto segmentation = std::make_shared<PhSegmentationResource>();
  segmentation->setSource(PhRef<PhSensorSourceResource>(camera));
  if (const auto file = env("PHANTOM_SEGMENTATION_MODEL"); !file.empty()) {
    auto model = std::make_shared<PhModelResource>();
    model->loadSource(file.string());
    segmentation->setModel(PhRef<PhModelResource>(model));
  }
  segmentation->enable();
  const auto objects = segmentation->find<PhObjectSensor>("Objects");
  const auto picture = segmentation->find<PhCameraSensor>("Picture");
  const auto out = env("PHANTOM_SEGMENTATION_OUT");
  if (!out.empty())
    std::filesystem::create_directories(out);

  int frames = 0, seconds = -1;
  size_t found = 0;
  std::map<std::string, int> seen;
  std::set<int> ids;
  int64_t first = 0;
  const auto began = std::chrono::steady_clock::now();
  ASSERT_TRUE(reader.read(0, [&](size_t which, int64_t hostNs, uint64_t,
                                 std::span<const std::byte> data) {
    if (static_cast<int>(which) == imuAt)
      phSensorRecordingCodec(PhImuFrame::kKind)->play(*camera->imu, data, 0);
    if (static_cast<int>(which) != depthAt)
      return true;
    const uint64_t before = objects->frameCount();
    phSensorRecordingCodec(PhDepthFrame::kKind)->play(*camera->depth, data, 0);
    if (!waitFor([&] { return objects->frameCount() > before; }, 30.0)) {
      ADD_FAILURE() << segmentation->status().message;
      return false;
    }
    ++frames;
    const auto frame = objects->latest();
    found += frame->objects.size();
    for (const PhTrackedObject &o : frame->objects) {
      ++seen[o.label.empty() ? "(unnamed)" : o.label];
      ids.insert(o.id);
    }
    if (!first)
      first = hostNs;
    if (const int now = static_cast<int>((hostNs - first) / 1'000'000'000);
        now != seconds) {
      seconds = now;
      std::string said;
      for (const PhTrackedObject &o : frame->objects)
        said +=
            std::format(" [{} {} at {:.1f} {:.1f} {:.1f}, {:.1f} m tall]", o.id,
                        o.label.empty() ? "-" : o.label, o.position.x(),
                        o.position.y(), o.position.z(), o.height);
      std::printf("%3d s:%s\n", now, said.c_str());
      if (!out.empty() && picture->latest() && picture->latest()->image) {
        PhWriteImage((out / std::format("{:03}.png", now)).string(),
                     *picture->latest()->image);
        // The things' points over the depth, as the asset coloured them.
        const auto depthFrame = camera->depth->latest();
        const auto cloud = segmentation->find<PhPointCloudSensor>("Points");
        const PhCameraIntrinsics &k = depthFrame->intrinsics;
        PhImage shown(k.width, k.height, PhPixelFormat::RGB8);
        std::fill(shown.data(), shown.data() + k.width * k.height * 3, 0);
        if (const auto latest = cloud->latest(); latest && latest->points) {
          const Eigen::Matrix4f toOptical =
              (camera->depth->toDevice().inverse() * cloud->toDevice())
                  .toEigen();
          for (uint32_t i = 0; i < latest->points->pointCount(); ++i) {
            PhVector3f p;
            PhColor c;
            latest->points->readPosition(i, p);
            latest->points->readColor(i, c);
            const Eigen::Vector4f o =
                toOptical * Eigen::Vector4f(p.x(), p.y(), p.z(), 1.0f);
            if (o.z() <= 0.0f)
              continue;
            const PhVector2f at = k.project(PhVector3f(o.x(), o.y(), o.z()));
            const int x = static_cast<int>(at.x()),
                      y = static_cast<int>(at.y());
            for (int dy = 0; dy < 2; ++dy)
              for (int dx = 0; dx < 2; ++dx)
                if (x + dx >= 0 && y + dy >= 0 && x + dx < k.width &&
                    y + dy < k.height) {
                  uint8_t *q = shown.data() + ((y + dy) * k.width + x + dx) * 3;
                  q[0] = PhColor::floatToByte(c.r);
                  q[1] = PhColor::floatToByte(c.g);
                  q[2] = PhColor::floatToByte(c.b);
                }
          }
        }
        PhWriteImage((out / std::format("{:03}_things.png", now)).string(),
                     shown);
      }
    }
    return true;
  }));
  const double took =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - began)
          .count();
  segmentation->disable();
  std::printf("%d frames, %.0f ms each, %.1f things a frame, %zu ids\n", frames,
              frames ? took * 1000.0 / frames : 0.0,
              frames ? static_cast<double>(found) / frames : 0.0, ids.size());
  for (const auto &[label, count] : seen)
    std::printf("  %s: in %d frames\n", label.c_str(), count);
  EXPECT_GT(frames, 0);
}
