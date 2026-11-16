#include <math/PhCameraIntrinsics.hpp>
#include <math/PhMatrix.hpp>
#include <math/PhProjection3d.hpp>

#include <cmath>
#include <numbers>

#include <gtest/gtest.h>

namespace {

PhCameraIntrinsics measured() {
  PhCameraIntrinsics k;
  k.width = 1920;
  k.height = 1080;
  k.fx = 1500.0f;
  k.fy = 1490.0f;
  k.cx = 975.5f;
  k.cy = 520.25f;
  return k;
}

// Where the GPU puts an optical-frame point, as a pixel with its centre at a
// whole coordinate: what a matrix made from intrinsics has to agree with.
PhVector2f drawnAt(const PhProjection3d &projection, const PhVector3f &optical,
                   int width, int height) {
  // A scene camera looks down its +z with y up; the GPU's view space flips z.
  const PhVector4f view(optical.x(), -optical.y(), -optical.z(), 1.0f);
  const PhVector4f clip(projection.getMatrix() * view);
  const float ndcX = clip.x() / clip.w();
  const float ndcY = clip.y() / clip.w();
  return PhVector2f((ndcX * 0.5f + 0.5f) * width - 0.5f,
                    (0.5f - ndcY * 0.5f) * height - 0.5f);
}

} // namespace

TEST(PhCameraIntrinsics, PinholeProjectsAndDeprojects) {
  const PhCameraIntrinsics k = PhCameraIntrinsics::fromFovY(640, 480, 1.0f);
  EXPECT_FLOAT_EQ(k.cx, 319.5f); // pixel centres at whole coordinates
  EXPECT_FLOAT_EQ(k.fx, k.fy);
  const PhVector3f p = k.deproject(100.0f, 50.0f, 2.5f);
  EXPECT_FLOAT_EQ(p.z(), 2.5f);
  const PhVector2f uv = k.project(p);
  EXPECT_NEAR(uv.x(), 100.0f, 1e-3f);
  EXPECT_NEAR(uv.y(), 50.0f, 1e-3f);
}

// Worked by hand from OpenCV's documented model, so a sign or an order slip in
// the polynomial cannot agree with itself.
TEST(PhCameraIntrinsics, BrownConradyIsOpenCvsModel) {
  PhCameraIntrinsics k = measured();
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {0.1f, 0.01f, 0.001f, 0.002f, 0.0001f};

  const double x = 0.3;
  const double y = -0.2;
  const double r2 = x * x + y * y; // 0.13
  const double radial = 1.0 + 0.1 * r2 + 0.01 * r2 * r2 + 0.0001 * r2 * r2 * r2;
  const double dx =
      x * radial + 2.0 * 0.001 * x * y + 0.002 * (r2 + 2.0 * x * x);
  const double dy =
      y * radial + 0.001 * (r2 + 2.0 * y * y) + 2.0 * 0.002 * x * y;

  const PhVector2f d = k.distort(PhVector2f(0.3f, -0.2f));
  EXPECT_NEAR(d.x(), dx, 1e-6);
  EXPECT_NEAR(d.y(), dy, 1e-6);

  const PhVector2f uv = k.project(PhVector3f(0.6f, -0.4f, 2.0f));
  EXPECT_NEAR(uv.x(), dx * 1500.0 + 975.5, 1e-3);
  EXPECT_NEAR(uv.y(), dy * 1490.0 + 520.25, 1e-3);
}

TEST(PhCameraIntrinsics, TheRationalModelDividesByItsDenominator) {
  PhCameraIntrinsics k = measured();
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {0.2f, 0.0f, 0.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f};
  const double r2 = 0.25;
  const PhVector2f d = k.distort(PhVector2f(0.5f, 0.0f));
  EXPECT_NEAR(d.x(), 0.5 * (1.0 + 0.2 * r2) / (1.0 + 0.5 * r2), 1e-6);
}

TEST(PhCameraIntrinsics, EveryModelComesBackThroughItsInverse) {
  struct Lens {
    PhLensDistortion model;
    std::array<float, 8> coeffs;
  };
  const Lens lenses[] = {
      {PhLensDistortion::BrownConrady,
       {-0.28f, 0.09f, 0.001f, -0.002f, -0.01f}},
      {PhLensDistortion::BrownConrady,
       {0.4f, -0.1f, 0.0f, 0.0f, 0.02f, 0.3f, -0.05f, 0.01f}},
      {PhLensDistortion::InverseBrownConrady,
       {0.12f, -0.03f, 0.001f, 0.001f, 0.0f}},
      {PhLensDistortion::KannalaBrandt4, {0.02f, -0.01f, 0.003f, -0.001f}},
  };
  for (const Lens &lens : lenses) {
    PhCameraIntrinsics k = measured();
    k.distortion = lens.model;
    k.coeffs = lens.coeffs;
    for (float x = -0.5f; x <= 0.5f; x += 0.125f)
      for (float y = -0.3f; y <= 0.3f; y += 0.1f) {
        const PhVector2f back = k.undistort(k.distort(PhVector2f(x, y)));
        EXPECT_NEAR(back.x(), x, 1e-5f);
        EXPECT_NEAR(back.y(), y, 1e-5f);
      }
    const PhVector2f uv = k.project(k.deproject(1200.0f, 300.0f, 3.0f));
    EXPECT_NEAR(uv.x(), 1200.0f, 5e-2f);
    EXPECT_NEAR(uv.y(), 300.0f, 5e-2f);
  }
}

// cv::fisheye's own definition: theta_d = theta * (1 + k1 t^2 + ...), and the
// point keeps its direction at radius theta_d.
TEST(PhCameraIntrinsics, KannalaBrandtBendsByTheAngle) {
  PhCameraIntrinsics k = measured();
  k.distortion = PhLensDistortion::KannalaBrandt4;
  k.coeffs = {0.1f, 0.0f, 0.0f, 0.0f};
  const double theta = std::atan(1.0);
  const double thetaD = theta * (1.0 + 0.1 * theta * theta);
  const PhVector2f d = k.distort(PhVector2f(1.0f, 0.0f));
  EXPECT_NEAR(d.x(), thetaD, 1e-6);
  EXPECT_NEAR(d.y(), 0.0, 1e-9);
}

TEST(PhCameraIntrinsics, AFisheyeUndistortsPastNinetyDegreesWithoutBlowingUp) {
  PhCameraIntrinsics k = measured();
  k.distortion = PhLensDistortion::KannalaBrandt4;
  k.coeffs = {0.01f, 0.0f, 0.0f, 0.0f};
  const PhVector2f n = k.undistort(PhVector2f(3.0f, 0.0f));
  EXPECT_TRUE(std::isfinite(n.x()));
  EXPECT_GT(n.x(), 0.0f);
}

TEST(PhCameraIntrinsics, AllZeroCoefficientsBendNothing) {
  PhCameraIntrinsics k = measured();
  k.distortion = PhLensDistortion::BrownConrady;
  EXPECT_FALSE(k.hasDistortion());
  const PhVector2f p(0.25f, -0.75f);
  EXPECT_EQ(k.distort(p), p);
  EXPECT_EQ(k.undistort(p), p);
}

TEST(PhCameraIntrinsics, ResizingKeepsThePictureEdgesInPlace) {
  const PhCameraIntrinsics k = PhCameraIntrinsics::fromFovY(1920, 1080, 0.6f);
  const PhCameraIntrinsics half = k.resized(960, 540);
  // Centred stays centred, in the new grid's whole-coordinate centres.
  EXPECT_FLOAT_EQ(half.cx, 479.5f);
  EXPECT_FLOAT_EQ(half.cy, 269.5f);
  EXPECT_FLOAT_EQ(half.fx, k.fx * 0.5f);
  // The same ray: pixel 0's left edge is -0.5 on both grids.
  const PhVector3f p(0.3f, -0.1f, 1.0f);
  const PhVector2f a = k.project(p);
  const PhVector2f b = half.project(p);
  EXPECT_NEAR((a.x() + 0.5f) * 0.5f, b.x() + 0.5f, 1e-3f);
  EXPECT_NEAR((a.y() + 0.5f) * 0.5f, b.y() + 0.5f, 1e-3f);
}

TEST(PhCameraIntrinsics, FillingCropsToTheMiddleOfTheFrame) {
  const PhCameraIntrinsics k = PhCameraIntrinsics::fromFovY(1920, 1080, 0.6f);
  // Wider than the frame: its width fits, top and bottom go.
  const PhCameraIntrinsics wide = k.filling(1920, 800);
  EXPECT_FLOAT_EQ(wide.fy, k.fy);
  EXPECT_FLOAT_EQ(wide.cy, 399.5f);
  // The same shape is a plain resize.
  const PhCameraIntrinsics half = k.filling(960, 540);
  EXPECT_FLOAT_EQ(half.fx, k.resized(960, 540).fx);
  EXPECT_FLOAT_EQ(half.cx, k.resized(960, 540).cx);
  // A point keeps its place relative to the middle, off-centre lens included.
  PhCameraIntrinsics shifted = k;
  shifted.cx += 40.0f;
  const PhCameraIntrinsics tall = shifted.filling(1000, 1000);
  const float scale = 1000.0f / 1080.0f;
  const PhVector3f p(0.1f, -0.05f, 1.0f);
  const PhVector2f before = shifted.project(p);
  const PhVector2f after = tall.project(p);
  EXPECT_NEAR(after.x() - 499.5f, (before.x() - 959.5f) * scale, 1e-2f);
  EXPECT_NEAR(after.y() - 499.5f, (before.y() - 539.5f) * scale, 1e-2f);
}

// The whole point: a virtual camera with measured intrinsics draws a point on
// the pixel the real camera saw it at.
TEST(PhProjection3d, IntrinsicsDrawAPointOnThePixelTheyProjectItTo) {
  const PhCameraIntrinsics k = measured();
  PhProjection3d projection;
  projection.setIntrinsics(k, 0.1f, 100.0f);
  for (const PhVector3f &p :
       {PhVector3f(0.0f, 0.0f, 1.0f), PhVector3f(0.5f, -0.25f, 2.0f),
        PhVector3f(-1.0f, 0.5f, 4.0f), PhVector3f(0.1f, 0.2f, 0.5f)}) {
    const PhVector2f expected = k.project(p);
    const PhVector2f drawn = drawnAt(projection, p, k.width, k.height);
    EXPECT_NEAR(drawn.x(), expected.x(), 2e-2f);
    EXPECT_NEAR(drawn.y(), expected.y(), 2e-2f);
  }
}

TEST(PhProjection3d, ACentredPinholeIsPlainPerspective) {
  PhProjection3d projection;
  projection.setIntrinsics(
      PhCameraIntrinsics::fromFovY(1280, 720,
                                   40.0f * std::numbers::pi_v<float> / 180.0f),
      0.1f, 100.0f);
  EXPECT_NEAR(projection.getFieldOfView(), 40.0f, 1e-4f);
  EXPECT_FLOAT_EQ(projection.getAspectRatio(), 1280.0f / 720.0f);
  EXPECT_FLOAT_EQ(projection.getPixelAspect(), 1.0f);
  EXPECT_NEAR(projection.getLensShift().x(), 0.0f, 1e-6f);
  EXPECT_NEAR(projection.getLensShift().y(), 0.0f, 1e-6f);
}

TEST(PhProjection3d, IntrinsicsReadBackAsTheyWentIn) {
  const PhCameraIntrinsics k = measured();
  PhProjection3d projection;
  projection.setIntrinsics(k, 0.1f, 100.0f);
  const PhCameraIntrinsics back = projection.getIntrinsics(k.width, k.height);
  EXPECT_NEAR(back.fx, k.fx, 5e-2f);
  EXPECT_NEAR(back.fy, k.fy, 5e-2f);
  EXPECT_NEAR(back.cx, k.cx, 5e-3f);
  EXPECT_NEAR(back.cy, k.cy, 5e-3f);
  EXPECT_EQ(back.distortion, PhLensDistortion::None);
}

TEST(PhProjection3d, AnOrthographicProjectionHasNoIntrinsics) {
  PhProjection3d projection;
  projection.setOrthographic(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 10.0f);
  EXPECT_FALSE(projection.getIntrinsics(640, 480).isValid());
}
