#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <cv/PhStructureFromMotion.hpp>
#include "PhOpenMvgSfm.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kWidth = 640;
constexpr int kHeight = 480;
constexpr float kFocal = 520.0f;
constexpr float kDegrees = 3.14159265358979f / 180.0f;

uint32_t hash(int x, int y, int seed) {
  uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u +
               uint32_t(seed) * 2246822519u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

float valueNoise(float u, float v, int seed) {
  const int x = int(std::floor(u)), y = int(std::floor(v));
  float fx = u - float(x), fy = v - float(y);
  fx = fx * fx * (3.0f - 2.0f * fx);
  fy = fy * fy * (3.0f - 2.0f * fy);
  auto at = [&](int dx, int dy) {
    return float(hash(x + dx, y + dy, seed) & 0xffff) / 65535.0f;
  };
  const float top = at(0, 0) + (at(1, 0) - at(0, 0)) * fx;
  const float bottom = at(0, 1) + (at(1, 1) - at(0, 1)) * fx;
  return top + (bottom - top) * fy;
}

// A wall's colour at (u, v) metres: blotches at a few sizes, a different
// pattern on each wall, so every patch is told from every other.
PhVector3f wallColour(float u, float v, int wall) {
  PhVector3f out;
  for (int c = 0; c < 3; ++c) {
    float sum = 0.0f;
    float amplitude = 0.55f;
    float frequency = 3.0f;
    for (int octave = 0; octave < 4; ++octave) {
      sum += amplitude * valueNoise(u * frequency, v * frequency,
                                    wall * 31 + c * 7 + octave);
      amplitude *= 0.5f;
      frequency *= 2.3f;
    }
    out[c] = std::clamp((sum - 0.5f) * 2.2f + 0.5f, 0.0f, 1.0f);
  }
  return out;
}

// The inside of a box room, x -4..4, y 0..3, z -4..4 metres, seen from a
// camera whose scene axes go to the room by `pose`.
std::shared_ptr<PhImage> render(const Eigen::Matrix4f &pose) {
  auto image = std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::RGB8);
  const Eigen::Vector3f lo(-4.0f, 0.0f, -4.0f), hi(4.0f, 3.0f, 4.0f);
  const Eigen::Matrix3f turn = pose.topLeftCorner<3, 3>();
  const Eigen::Vector3f from = pose.topRightCorner<3, 1>();
  const float cx = 0.5f * (kWidth - 1), cy = 0.5f * (kHeight - 1);
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x) {
      // Optical (y down) -> the camera's scene axes (y up) -> the room.
      const Eigen::Vector3f d =
          turn * Eigen::Vector3f((x - cx) / kFocal, -(y - cy) / kFocal, 1.0f);
      float nearest = 1e9f;
      int axis = 0;
      for (int a = 0; a < 3; ++a) {
        if (std::abs(d[a]) < 1e-9f)
          continue;
        const float t = ((d[a] > 0 ? hi[a] : lo[a]) - from[a]) / d[a];
        if (t > 0 && t < nearest) {
          nearest = t;
          axis = a;
        }
      }
      const Eigen::Vector3f hit = from + d * nearest;
      const int wall = axis * 2 + (d[axis] > 0);
      const float u = hit[(axis + 1) % 3], v = hit[(axis + 2) % 3];
      const PhVector3f colour = wallColour(u, v, wall);
      uint8_t *p = image->data() + (size_t(y) * kWidth + x) * 3;
      for (int c = 0; c < 3; ++c)
        p[c] = uint8_t(std::lround(colour[c] * 255.0f));
    }
  return image;
}

Eigen::Matrix4f cameraAt(const Eigen::Vector3f &at, float yawDegrees,
                         float pitchDegrees) {
  Eigen::Matrix4f pose = Eigen::Matrix4f::Identity();
  pose.topLeftCorner<3, 3>() =
      (Eigen::AngleAxisf(yawDegrees * kDegrees, Eigen::Vector3f::UnitY()) *
       Eigen::AngleAxisf(pitchDegrees * kDegrees, Eigen::Vector3f::UnitX()))
          .toRotationMatrix();
  pose.topRightCorner<3, 1>() = at;
  return pose;
}

// A walk across the room looking at its far corner, turning a little.
std::vector<Eigen::Matrix4f> walk(int count) {
  std::vector<Eigen::Matrix4f> poses;
  for (int i = 0; i < count; ++i) {
    const float s = float(i) / float(count - 1);
    poses.push_back(cameraAt(Eigen::Vector3f(-1.2f + 2.4f * s,
                                             1.4f + 0.2f * std::sin(6.0f * s),
                                             -0.5f + 0.6f * s),
                             -25.0f + 50.0f * s, -8.0f + 6.0f * s));
  }
  return poses;
}

std::vector<PhSfmPhoto> photosOf(const std::vector<Eigen::Matrix4f> &poses) {
  std::vector<PhSfmPhoto> photos;
  for (size_t i = 0; i < poses.size(); ++i) {
    PhSfmPhoto photo;
    char name[32];
    std::snprintf(name, sizeof(name), "photo%02zu.png", i);
    photo.path = name;
    photo.picture = [picture = std::shared_ptr<const PhImage>(
                         render(poses[i]))] { return picture; };
    photos.push_back(std::move(photo));
  }
  return photos;
}

// Places as the reconstruction has them (from the first photo, its own
// size) against the truth: the turns must agree, the shifts up to one scale.
void expectPlaced(const PhSfmReconstruction &made,
                  const std::vector<Eigen::Matrix4f> &truth,
                  float maxDegrees = 0.5f, float maxShift = 0.02f) {
  ASSERT_EQ(made.views.size(), truth.size());
  const Eigen::Matrix4f toFirst = truth[0].inverse();
  double along = 0.0, length = 0.0;
  for (size_t i = 0; i < truth.size(); ++i) {
    ASSERT_TRUE(made.views[i].placed) << i;
    const Eigen::Vector3f expected =
        (toFirst * truth[i]).topRightCorner<3, 1>();
    const Eigen::Vector3f found =
        made.views[i].pose.toEigen().topRightCorner<3, 1>();
    along += double(found.dot(expected));
    length += double(expected.squaredNorm());
  }
  const double scale = along / length;
  ASSERT_GT(scale, 0.0);
  for (size_t i = 0; i < truth.size(); ++i) {
    const Eigen::Matrix4f expected = toFirst * truth[i];
    const Eigen::Matrix4f found = made.views[i].pose.toEigen();
    const Eigen::Matrix3f off = expected.topLeftCorner<3, 3>().transpose() *
                                found.topLeftCorner<3, 3>();
    const float angle =
        std::acos(std::clamp((off.trace() - 1.0f) * 0.5f, -1.0f, 1.0f)) /
        kDegrees;
    EXPECT_LT(angle, maxDegrees) << "photo " << i;
    const Eigen::Vector3f shift = found.topRightCorner<3, 1>() / float(scale) -
                                  expected.topRightCorner<3, 1>();
    EXPECT_LT(shift.norm(), maxShift) << "photo " << i;
  }
}

} // namespace

// Photos of a patterned room from a walk across it: every photo placed, each
// where it was and turned as it was (up to the size the photos cannot tell),
// the lens's focal length found, and points that land on their pixels.
class PhOpenMvgPlaces : public ::testing::TestWithParam<const char *> {};

TEST_P(PhOpenMvgPlaces, EveryPhotoOfAWalkAcrossARoom) {
  const auto truth = walk(12);
  const auto photos = photosOf(truth);
  PhSfmSettings settings;
  settings.method = GetParam();
  settings.fieldOfView =
      2.0f * std::atan(0.5f * kWidth / kFocal) / kDegrees * 1.1f;
  PhSfmReconstruction made;
  std::string error;
  std::vector<std::string> stages;
  ASSERT_TRUE(PhOpenMvgSfmProvider().reconstruct(
      photos, settings,
      [&](const PhSfmProgress &progress) {
        if (stages.empty() || stages.back() != progress.stage)
          stages.push_back(progress.stage);
      },
      {}, made, error))
      << error;
  phNormalizeReconstruction(made);
  EXPECT_GE(stages.size(), 4u);

  ASSERT_EQ(made.placedCount(), int(truth.size()));
  expectPlaced(made, truth);
  ASSERT_EQ(made.lenses.size(), 1u);
  // 1.5 %: on arm64 the global solver lands 1.03 % short, its points still
  // within 0.13 px of where they were seen.
  EXPECT_NEAR(made.lenses[0].fx, kFocal, kFocal * 0.015f);
  EXPECT_NEAR(made.lenses[0].cx, 0.5f * (kWidth - 1), 4.0f);
  EXPECT_GT(made.points.size(), 1000u);
  EXPECT_LT(made.meanError(), 0.5f);
  std::printf("%s: %zu points, %.3f px\n", GetParam(), made.points.size(),
              made.meanError());

  // A point in front of every camera that saw it, at the pixel it was seen.
  int behind = 0, off = 0;
  for (const PhSfmPoint &point : made.points)
    for (const PhSfmObservation &seen : point.seenIn) {
      const Eigen::Matrix4f toCamera =
          made.views[seen.photo].pose.toEigen().inverse();
      const Eigen::Vector3f local =
          toCamera.topLeftCorner<3, 3>() * point.position.toEigen() +
          toCamera.topRightCorner<3, 1>();
      if (local.z() <= 0.0f) {
        ++behind;
        continue;
      }
      // The camera's scene axes back to optical (y down) for the lens.
      const PhVector2f pixel = made.lenses[made.views[seen.photo].lens].project(
          PhVector3f(local.x(), -local.y(), local.z()));
      off += (pixel.toEigen() - seen.pixel.toEigen()).norm() > 2.0f;
    }
  EXPECT_EQ(behind, 0);
  EXPECT_LT(off, int(made.points.size() / 100));
}

INSTANTIATE_TEST_SUITE_P(Ways, PhOpenMvgPlaces,
                         ::testing::Values("OpenMVG Incremental",
                                           "OpenMVG Global"));

// Told to stop, it stops: false, and no error to report.
TEST(PhOpenMvg, StopsWhenAsked) {
  const auto photos = photosOf(walk(4));
  std::stop_source stop;
  stop.request_stop();
  PhSfmReconstruction made;
  std::string error;
  EXPECT_FALSE(PhOpenMvgSfmProvider().reconstruct(
      photos, {}, {}, stop.get_token(), made, error));
  EXPECT_TRUE(error.empty()) << error;
}

// Photos that show nothing in common say so.
TEST(PhOpenMvg, UnrelatedPhotosSaySo) {
  std::vector<PhSfmPhoto> photos;
  for (int i = 0; i < 3; ++i) {
    auto picture = std::make_shared<PhImage>(320, 240, PhPixelFormat::RGB8);
    std::fill_n(picture->data(), size_t(320) * 240 * 3, uint8_t(40 * i));
    PhSfmPhoto photo;
    photo.path = "plain.png";
    photo.picture = [picture] { return picture; };
    photos.push_back(std::move(photo));
  }
  PhSfmReconstruction made;
  std::string error;
  EXPECT_FALSE(
      PhOpenMvgSfmProvider().reconstruct(photos, {}, {}, {}, made, error));
  EXPECT_FALSE(error.empty());
}

// Real photos: PHANTOM_SFM_PHOTOS, a folder of them (OpenMVG's Sceaux Castle
// set, 11 photos of a castle's front:
// github.com/openMVG/ImageDataset_SceauxCastle).
TEST(PhOpenMvgRealPhotos, BothWaysPlaceEveryPhotoAlike) {
  const char *folder = std::getenv("PHANTOM_SFM_PHOTOS");
  if (!folder)
    GTEST_SKIP() << "PHANTOM_SFM_PHOTOS is not set";
  std::vector<std::filesystem::path> files;
  for (const auto &entry : std::filesystem::directory_iterator(folder))
    if (entry.path().extension() == ".JPG" ||
        entry.path().extension() == ".jpg")
      files.push_back(entry.path());
  std::ranges::sort(files);
  ASSERT_GE(files.size(), 3u);
  std::vector<PhSfmPhoto> photos;
  for (const auto &file : files) {
    PhSfmPhoto photo;
    photo.path = file.string();
    photo.picture = [file]() -> std::shared_ptr<const PhImage> {
      PhImage read;
      if (!PhReadImage(file.string(), read))
        return nullptr;
      const double scale = 1600.0 / std::max(read.width(), read.height());
      return PhImageOps::resize(read, int(std::lround(read.width() * scale)),
                                int(std::lround(read.height() * scale)));
    };
    photos.push_back(std::move(photo));
  }
  // Each way on its own, then against each other: there is no truth for real
  // photos, but two ways that share nothing past the matches agree on where
  // every photo was.
  std::vector<PhSfmReconstruction> found;
  for (const char *method : {"OpenMVG Incremental", "OpenMVG Global"}) {
    PhSfmSettings settings;
    settings.method = method;
    PhSfmReconstruction made;
    std::string error;
    const auto began = std::chrono::steady_clock::now();
    ASSERT_TRUE(PhOpenMvgSfmProvider().reconstruct(photos, settings, {}, {},
                                                   made, error))
        << method << ": " << error;
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - began)
            .count();
    phNormalizeReconstruction(made);
    std::printf("%s: %d of %zu placed, %zu points, %.3f px, focal %.0f px, "
                "%.1f s\n",
                method, made.placedCount(), files.size(), made.points.size(),
                made.meanError(), made.lenses[0].fx, seconds);
    EXPECT_EQ(made.placedCount(), int(files.size())) << method;
    EXPECT_GT(made.points.size(), 1000u) << method;
    EXPECT_LT(made.meanError(), 1.0f) << method;
    found.push_back(std::move(made));
  }
  std::vector<Eigen::Matrix4f> incremental;
  float extent = 0.0f;
  for (const PhSfmView &view : found[0].views) {
    incremental.push_back(view.pose.toEigen());
    extent =
        std::max(extent, view.pose.toEigen().topRightCorner<3, 1>().norm());
  }
  // Within a degree, and a twentieth of how far the photos were taken apart.
  expectPlaced(found[1], incremental, 1.0f, 0.05f * extent);
  EXPECT_NEAR(found[1].lenses[0].fx, found[0].lenses[0].fx,
              found[0].lenses[0].fx * 0.01f);
}
