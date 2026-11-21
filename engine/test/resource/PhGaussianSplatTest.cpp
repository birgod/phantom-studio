#include "asset/PhAssetTypeDesc.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhGaussianSplats.hpp"
#include "core/PhPointCloud.hpp"
#include "resource/3d/PhGaussianSplatResource.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>

#include <gtest/gtest.h>

namespace {

std::filesystem::path env(const char *name) {
  const char *value = std::getenv(name);
  return value ? std::filesystem::path(value) : std::filesystem::path();
}

std::filesystem::path scratch(const std::string &name) {
  return std::filesystem::temp_directory_path() /
         ("ph-splat-" +
          std::to_string(::testing::UnitTest::GetInstance()->random_seed()) +
          "-" + name);
}

// A few splats, turned every way, with spherical harmonics of `degree`.
PhGaussianSplats someSplats(int degree, size_t count = 50) {
  std::mt19937 random(11);
  std::uniform_real_distribution<float> any(-1.0f, 1.0f);
  std::uniform_real_distribution<float> unit(0.05f, 0.95f);
  PhGaussianSplats out;
  out.shDegree = degree;
  for (size_t i = 0; i < count; ++i) {
    PhGaussianSplat splat;
    splat.position = PhVector3f(any(random), any(random), any(random));
    splat.scale = PhVector3f(unit(random) * 0.1f, unit(random) * 0.05f,
                             unit(random) * 0.02f);
    splat.rotation =
        PhQuaternionf(any(random), any(random), any(random), any(random))
            .normalized();
    splat.color =
        PhColor(unit(random), unit(random), unit(random), unit(random));
    out.splats.push_back(splat);
  }
  out.sh.resize(count * PhGaussianSplats::restCoefficients(degree) * 3);
  for (float &value : out.sh)
    value = any(random) * 0.3f;
  return out;
}

// The colour the spherical harmonics add, seen along `d` (unit), as 3DGS
// evaluates them.
PhVector3f harmonics(const PhGaussianSplats &splats, size_t i,
                     const Eigen::Vector3f &d) {
  const int rest = PhGaussianSplats::restCoefficients(splats.shDegree);
  const float x = d.x(), y = d.y(), z = d.z();
  const float xx = x * x, yy = y * y, zz = z * z;
  const float basis[15] = {-0.4886025f * y,
                           0.4886025f * z,
                           -0.4886025f * x,
                           1.0925484f * x * y,
                           -1.0925484f * y * z,
                           0.3153916f * (2 * zz - xx - yy),
                           -1.0925484f * x * z,
                           0.5462742f * (xx - yy),
                           -0.5900436f * y * (3 * xx - yy),
                           2.8906114f * x * y * z,
                           -0.4570458f * y * (4 * zz - xx - yy),
                           0.3731763f * z * (2 * zz - 3 * xx - 3 * yy),
                           -0.4570458f * x * (4 * zz - xx - yy),
                           1.4453057f * z * (xx - yy),
                           -0.5900436f * x * (xx - 3 * yy)};
  Eigen::Vector3f sum = Eigen::Vector3f::Zero();
  for (int k = 0; k < rest; ++k)
    for (int c = 0; c < 3; ++c)
      sum[c] += basis[k] * splats.sh[(i * rest + k) * 3 + c];
  return PhVector3f(sum);
}

Eigen::Matrix3f covariance(const PhGaussianSplat &splat) {
  const Eigen::Matrix3f r = splat.rotation.toRotationMatrix().toEigen();
  const Eigen::Vector3f s = splat.scale.toEigen();
  return r * s.cwiseProduct(s).asDiagonal() * r.transpose();
}

} // namespace

// Mirrored in depth, each splat is its mirror image: its covariance is
// M Sigma M, and seen along a mirrored direction its colour is the same.
TEST(PhGaussianSplats, MirroringInDepthMirrorsShapeAndColour) {
  const PhGaussianSplats before = someSplats(3);
  PhGaussianSplats after = before;
  after.mirrorDepth();
  const Eigen::Matrix3f m = Eigen::Vector3f(1, 1, -1).asDiagonal();
  std::mt19937 random(5);
  std::uniform_real_distribution<float> any(-1.0f, 1.0f);
  for (size_t i = 0; i < before.size(); ++i) {
    EXPECT_FLOAT_EQ(after.splats[i].position.z(),
                    -before.splats[i].position.z());
    EXPECT_TRUE(covariance(after.splats[i])
                    .isApprox(m * covariance(before.splats[i]) * m, 1e-4f))
        << i;
    const Eigen::Vector3f d =
        Eigen::Vector3f(any(random), any(random), any(random)).normalized();
    EXPECT_TRUE(harmonics(after, i, m * d)
                    .toEigen()
                    .isApprox(harmonics(before, i, d).toEigen(), 1e-4f))
        << i;
  }
  after.mirrorDepth();
  EXPECT_TRUE(after.splats[7].position.isApprox(before.splats[7].position));
}

// Written and read again, a .ply keeps everything, the harmonics too; a
// .splat keeps what it can in its bytes.
TEST(PhGaussianSplats, TheFilesKeepTheSplats) {
  const PhGaussianSplats splats = someSplats(3);
  const auto ply = scratch("round.ply");
  const auto file = scratch("round.splat");
  std::string error;
  auto *plyCodec = PhSplatCodecs().findIf(
      [](const PhSplatCodecInterface &c) { return c.canEncode("ply"); });
  auto *splatCodec = PhSplatCodecs().findIf(
      [](const PhSplatCodecInterface &c) { return c.canEncode("splat"); });
  ASSERT_TRUE(plyCodec && splatCodec);
  ASSERT_TRUE(plyCodec->encode(ply.string(), splats, error)) << error;
  ASSERT_TRUE(splatCodec->encode(file.string(), splats, error)) << error;

  ASSERT_EQ(PhSplatCodecFor(ply.string()), plyCodec);
  ASSERT_EQ(PhSplatCodecFor(file.string()), splatCodec);
  PhGaussianSplats fromPly, fromSplat;
  ASSERT_TRUE(plyCodec->decode(ply.string(), fromPly, error)) << error;
  ASSERT_TRUE(splatCodec->decode(file.string(), fromSplat, error)) << error;
  std::filesystem::remove(ply);
  std::filesystem::remove(file);

  ASSERT_EQ(fromPly.size(), splats.size());
  ASSERT_EQ(fromSplat.size(), splats.size());
  EXPECT_EQ(fromPly.shDegree, 3);
  EXPECT_EQ(fromSplat.shDegree, 0);
  for (size_t i = 0; i < splats.size(); ++i) {
    const PhGaussianSplat &a = splats.splats[i];
    for (const PhGaussianSplat *b :
         {&fromPly.splats[i], &fromSplat.splats[i]}) {
      EXPECT_TRUE(b->position.isApprox(a.position, 1e-6f)) << i;
      EXPECT_TRUE(b->scale.isApprox(a.scale, 1e-5f)) << i;
      // The same turn (or its negative), to the .splat's bytes.
      const float dot =
          b->rotation.w() * a.rotation.w() + b->rotation.x() * a.rotation.x() +
          b->rotation.y() * a.rotation.y() + b->rotation.z() * a.rotation.z();
      EXPECT_GT(std::abs(dot), 0.995f) << i;
      EXPECT_NEAR(b->color.r, a.color.r, 0.5f / 255.0f + 1e-5f) << i;
      EXPECT_NEAR(b->color.a, a.color.a, 0.5f / 255.0f + 1e-5f) << i;
    }
  }
  for (size_t k = 0; k < splats.sh.size(); ++k)
    ASSERT_NEAR(fromPly.sh[k], splats.sh[k], 1e-6f) << k;
}

// A .ply of splats is a splat asset, one of points a point cloud: the file
// says which.
TEST(PhGaussianSplats, APlyIsWhatItHolds) {
  const auto splatPly = scratch("splats.ply");
  const auto pointPly = scratch("points.ply");
  std::string error;
  auto *codec = PhSplatCodecs().findIf(
      [](const PhSplatCodecInterface &c) { return c.canEncode("ply"); });
  ASSERT_TRUE(codec && codec->encode(splatPly.string(), someSplats(0), error));
  PhPointCloud points;
  points.setPoints({{PhVector3f(0, 0, 1), PhColor::White, 0.0f}});
  auto *pointCodec = PhPointCloudCodecs().findIf(
      [](const PhPointCloudCodecInterface &c) { return c.canEncode("ply"); });
  ASSERT_TRUE(pointCodec && pointCodec->encode(pointPly.string(), points));

  EXPECT_TRUE(PhGaussianSplatResource::claimsFile(splatPly.string()));
  EXPECT_FALSE(PhGaussianSplatResource::claimsFile(pointPly.string()));
  EXPECT_EQ(PhAssetTypes::typeForFile(splatPly.string()),
            "GaussianSplatResource");
  EXPECT_EQ(PhAssetTypes::typeForFile(pointPly.string()), "PointCloudResource");
  EXPECT_EQ(PhAssetTypes::typeForExtension("ply"), "PointCloudResource");
  EXPECT_EQ(PhAssetTypes::typeForExtension(".splat"), "GaussianSplatResource");

  PhGaussianSplatResource resource;
  EXPECT_TRUE(resource.loadSource(splatPly.string()));
  EXPECT_EQ(resource.getSplatCount(), 50u);
  EXPECT_FALSE(resource.loadSource(pointPly.string()));
  EXPECT_FALSE(resource.getProblem().empty());
  std::filesystem::remove(splatPly);
  std::filesystem::remove(pointPly);
}

// Real files: PHANTOM_SPLAT_FILES, a folder with any of nike.splat,
// train.splat (antimatter15's) and lumix.ply (a 3DGS .ply with degree 3
// harmonics).
TEST(PhGaussianSplatFiles, RealFilesRead) {
  const auto folder = env("PHANTOM_SPLAT_FILES");
  if (folder.empty())
    GTEST_SKIP() << "PHANTOM_SPLAT_FILES is not set";
  int read = 0;
  for (const char *name : {"nike.splat", "train.splat", "lumix.ply"}) {
    const auto path = folder / name;
    if (!std::filesystem::exists(path))
      continue;
    ++read;
    auto *codec = PhSplatCodecFor(path.string());
    ASSERT_TRUE(codec) << name;
    PhGaussianSplats splats;
    std::string error;
    const auto began = std::chrono::steady_clock::now();
    ASSERT_TRUE(codec->decode(path.string(), splats, error)) << error;
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - began)
                          .count();
    size_t sane = 0;
    for (const PhGaussianSplat &s : splats.splats)
      sane += s.color.a >= 0.0f && s.color.a <= 1.0f &&
              s.scale.minCoeff() > 0 && std::isfinite(s.position.norm());
    EXPECT_EQ(sane, splats.size()) << name;
    const PhAABB box = splats.bounds();
    std::printf("%s: %zu splats, degree %d, %.0f ms, from %.2f %.2f %.2f to "
                "%.2f %.2f %.2f\n",
                name, splats.size(), splats.shDegree, ms, box.min.x(),
                box.min.y(), box.min.z(), box.max.x(), box.max.y(),
                box.max.z());
  }
  EXPECT_GT(read, 0);
}
