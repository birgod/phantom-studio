#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <render/PhPostProcessChain.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhGridRendererComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>

#include <gtest/gtest.h>

// The grid is the one thing in the viewport that is not drawn forwards from its
// own geometry: it is a full-screen pass that rebuilds a world position from
// the inverse view-projection, and the far end of every one of those rays is a
// thousand units away. Two separate consequences of that put the lattice
// somewhere other than where the world says it is, both of them worse the
// deeper the view is zoomed, and both varying with the camera -- so the grid
// slid around as the view orbited while the polygons beside it stayed put.
//
// The tests below pin the two down separately, because they are fixed in
// different places and either one alone still leaves a visible drift.
namespace {

constexpr int kView = 512;
constexpr PhColor kClear{0.0f, 0.0f, 0.0f, 1.0f};
constexpr float kFov = 60.0f;
constexpr float kFar = 1000.0f;
constexpr float kElevation = 35.0f;

// The floor of every measurement here is half a pixel diagonally -- the nearest
// lit pixel is the one the exact answer falls in -- so one pixel is the
// tightest honest bound.
constexpr double kTolerancePixels = 1.0;

float radians(float degrees) {
  return degrees * std::numbers::pi_v<float> / 180.0f;
}

class PhGridStabilityRender : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};

bool PhGridStabilityRender::_engineReady = false;

struct GridScene {
  PhScene3d scene;
  PhNode3d *cameraNode = nullptr;
  std::shared_ptr<PhCameraComponent3d> camera;
  PhVector3f pivot = PhVector3f::Zero();
  float elevation = kElevation;

  GridScene() {
    auto *gridNode =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Grid"));
    gridNode->addComponent(std::make_shared<PhGridRendererComponent3d>());

    cameraNode =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
  }

  // Orbit the pivot the way the editor camera does, with the near plane it
  // tracks at that distance. The pivot stays at the centre of the frame.
  void orbit(float distance, float azimuthDegrees) {
    const float az = radians(azimuthDegrees), el = radians(elevation);
    const PhVector3f offset(std::cos(el) * std::sin(az), std::sin(el),
                            std::cos(el) * std::cos(az));
    camera->setResolution({512, 512});
    camera->setPerspective(kFov, std::clamp(distance * 0.01f, 0.001f, 0.1f),
                           kFar);
    cameraNode->transform().setPosition(pivot + offset * distance);
    cameraNode->transform().lookAt(pivot);
  }

  // The orthographic box the controller builds at this zoom. Its depth range is
  // symmetric about the camera, so NDC 0 lies a far plane behind the viewer.
  void useOrthographic(float distance) {
    const float halfHeight = distance * std::tan(radians(kFov * 0.5f));
    camera->setOrthographic(-halfHeight, halfHeight, -halfHeight, halfHeight,
                            -kFar, kFar);
  }

  // Look straight up from just above the plane, so the plane lies behind the
  // camera's own plane. In a parallel projection the pivot is then directly
  // behind the viewer, which still lands at the centre of the frame.
  void lookAwayFromThePlane() {
    cameraNode->transform().setPosition(pivot + PhVector3f(0.0f, 0.3f, 0.0f));
    cameraNode->transform().lookAt(pivot + PhVector3f(0.0f, 2.0f, 0.0f));
  }
};

// A world line projects to a straight line, whatever the angle. Its
// coefficients here are scaled so dot(line, (ndc, 1)) is a distance in pixels.
Eigen::Vector3d projectedAxis(const PhMatrix4f &vp,
                              const Eigen::Vector3d &dir) {
  const Eigen::Vector4d point =
      vp.toEigen().cast<double>() * Eigen::Vector4d(0, 0, 0, 1);
  const Eigen::Vector4d along = vp.toEigen().cast<double>() *
                                Eigen::Vector4d(dir.x(), dir.y(), dir.z(), 0);
  Eigen::Vector3d line =
      Eigen::Vector3d(point.x(), point.y(), point.w())
          .cross(Eigen::Vector3d(along.x(), along.y(), along.w()));
  const double gradient =
      std::hypot(line.x() * 2.0 / kView, line.y() * 2.0 / kView);
  return gradient > 1e-12 ? Eigen::Vector3d(line / gradient)
                          : Eigen::Vector3d(0, 0, 1e9);
}

void configure(PhScene3dRenderer &renderer) {
  renderer.setSize(kView, kView);
  renderer.setClearColor(kClear);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
}

bool lit(const PhImage &image, int x, int y) {
  const PhColor p = image.getPixel(x, y);
  return p.r > 0.02f || p.g > 0.02f || p.b > 0.02f;
}

// Distance in pixels from a point in the frame to the nearest grid pixel, or -1
// if there is none within `radius`. A count of lit pixels would not do: the
// lattice is still fully drawn when it has slid off the world, just no longer
// where the world says it is.
double nearestLine(const PhImage &image, double sx, double sy, int radius) {
  double best = -1.0;
  for (int y = std::max(0, int(sy) - radius);
       y < std::min(image.height(), int(sy) + radius + 1); ++y)
    for (int x = std::max(0, int(sx) - radius);
         x < std::min(image.width(), int(sx) + radius + 1); ++x) {
      if (!lit(image, x, y))
        continue;
      const double d = std::hypot(x + 0.5 - sx, y + 0.5 - sy);
      if (best < 0.0 || d < best)
        best = d;
    }
  return best;
}

// -1 says the render failed, which no expectation should read as "the line is
// far from where it belongs".
double centreOffset(GridScene &fixture, PhScene3dRenderer &renderer) {
  if (!renderer.render(fixture.scene, *fixture.camera))
    return -1.0;
  const PhImage *image = renderer.image();
  return image ? nearestLine(*image, kView * 0.5, kView * 0.5, kView / 2)
               : -1.0;
}

} // namespace

// One: the points are rebuilt in absolute world coordinates, so their accuracy
// is set by how far the scene is from the world origin -- and the far plane is
// what spends that precision. Orbiting a pivot a thousand units out put the
// lattice up to 20 px from where it belonged.
//
// The invariant is the one a person sees: the camera orbits a pivot, so the
// pivot is always at the centre of the frame; put the pivot on a grid
// intersection and the centre must be on a grid line from every angle.
TEST_F(PhGridStabilityRender, TheLatticeStaysOnThePivotFarFromTheOrigin) {
  GridScene fixture;
  // On a line of every decade, so the test does not depend on which one the
  // adaptive lattice picks at this zoom.
  fixture.pivot = PhVector3f(1000.0f, 0.0f, 1000.0f);
  PhScene3dRenderer renderer;
  configure(renderer);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";

  for (float azimuth = 0.0f; azimuth < 360.0f; azimuth += 23.0f) {
    fixture.orbit(0.1f, azimuth);
    const double offset = centreOffset(fixture, renderer);
    ASSERT_GE(offset, 0.0) << "nothing was drawn at azimuth " << azimuth;
    EXPECT_LE(offset, kTolerancePixels)
        << "at azimuth " << azimuth << " the grid line through the pivot was "
        << offset << " px off centre -- the lattice moved with the camera";
  }
}

// Two: the ray used to be built per vertex and interpolated across the quad.
// Its far end is a thousand units long, the hardware interpolator is not exact
// fp32, and what it leaves on a vector that large survives being multiplied by
// the very small ray parameter a deep zoom produces. Nothing about that depends
// on being far from the origin, so this one sits at the origin and sweeps the
// zoom instead -- and it samples along the axes rather than at the pivot, since
// the drift is not the same everywhere in the frame.
TEST_F(PhGridStabilityRender, TheAxesHoldTheirPlaceAtEveryZoom) {
  GridScene fixture;
  PhScene3dRenderer renderer;
  configure(renderer);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";

  for (float distance : {5.0f, 1.0f, 0.2f, 0.1f}) {
    for (float azimuth = 0.0f; azimuth < 360.0f; azimuth += 17.0f) {
      fixture.orbit(distance, azimuth);
      ASSERT_TRUE(renderer.render(fixture.scene, *fixture.camera));
      const PhImage *image = renderer.image();
      ASSERT_NE(image, nullptr);
      const PhMatrix4f vp = fixture.camera->getViewProjectionMatrix();

      for (int axis = 0; axis < 2; ++axis) {
        for (int step = -40; step <= 40; ++step) {
          // Skip where the two axes cross: which colour wins there is a
          // separate question from where the lines are.
          if (std::abs(step) < 4)
            continue;
          const float u = step * distance * 0.05f;
          const Eigen::Vector4f world = axis == 0 ? Eigen::Vector4f(u, 0, 0, 1)
                                                  : Eigen::Vector4f(0, 0, u, 1);
          const Eigen::Vector4f clip = vp.toEigen() * world;
          if (clip.w() <= 1e-9f)
            continue;
          const double sx = (clip.x() / clip.w() * 0.5 + 0.5) * kView;
          const double sy = (0.5 - clip.y() / clip.w() * 0.5) * kView;
          if (sx < 6 || sy < 6 || sx > kView - 6 || sy > kView - 6)
            continue;

          const double offset = nearestLine(*image, sx, sy, 12);
          ASSERT_GE(offset, 0.0)
              << "no grid at all near the " << (axis == 0 ? "X" : "Z")
              << " axis at " << u << ", zoom " << distance << ", azimuth "
              << azimuth;
          EXPECT_LE(offset, kTolerancePixels)
              << "the " << (axis == 0 ? "X" : "Z") << " axis at " << u
              << " was drawn " << offset << " px from where it belongs (zoom "
              << distance << ", azimuth " << azimuth << ")";
        }
      }
    }
  }
}

// The same invariant in the other projection. Orthographic axis views read
// measurements off the grid, and ask for a finer one, so they are the least
// forgiving of a lattice that drifts.
TEST_F(PhGridStabilityRender, TheLatticeStaysOnThePivotInAnOrthographicView) {
  GridScene fixture;
  fixture.pivot = PhVector3f(1000.0f, 0.0f, 1000.0f);
  PhScene3dRenderer renderer;
  configure(renderer);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";

  for (float azimuth = 0.0f; azimuth < 360.0f; azimuth += 23.0f) {
    fixture.orbit(0.1f, azimuth);
    fixture.useOrthographic(0.1f);
    const double offset = centreOffset(fixture, renderer);
    ASSERT_GE(offset, 0.0) << "nothing was drawn at azimuth " << azimuth;
    EXPECT_LE(offset, kTolerancePixels)
        << "at azimuth " << azimuth << " the grid line through the pivot was "
        << offset << " px off centre";
  }
}

// An orthographic view sees behind itself, and the ray the grid walks starts at
// the camera rather than at the far end of that range -- so how far back it is
// allowed to reach has to be said explicitly. Get it wrong and the grid simply
// disappears in half the axis views, which is the kind of thing a test that
// only ever looks forwards will never see.
TEST_F(PhGridStabilityRender, AnOrthographicViewStillSeesThePlaneBehindIt) {
  GridScene fixture;
  fixture.useOrthographic(0.1f);
  fixture.lookAwayFromThePlane();
  PhScene3dRenderer renderer;
  configure(renderer);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";

  const double offset = centreOffset(fixture, renderer);
  ASSERT_GE(offset, 0.0) << "the grid vanished once it was behind the camera";
  EXPECT_LE(offset, kTolerancePixels)
      << "the grid line through the pivot was " << offset << " px off centre";
}

// The axis lines are coloured by how far the fragment is from the axis, and
// that distance used to be estimated by dividing the world coordinate by its
// screen derivative. It is a linearisation, and at a grazing angle the ground
// plane is anything but linear: one pixel from the horizon spans thousands of
// world units, so every fragment along the whole width read as "on the axis"
// and the horizon came out painted red and blue.
//
// So: a pixel may only carry an axis colour if it is on that axis. Shallow
// enough that the horizon is in frame, and zoomed in far enough that the grid
// reaches it rather than fading out first.
TEST_F(PhGridStabilityRender, TheAxisColoursStayOnTheirAxes) {
  GridScene fixture;
  fixture.elevation = 8.0f;
  PhScene3dRenderer renderer;
  configure(renderer);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";

  for (float azimuth = 0.0f; azimuth < 360.0f; azimuth += 25.0f) {
    fixture.orbit(0.1f, azimuth);
    ASSERT_TRUE(renderer.render(fixture.scene, *fixture.camera));
    const PhImage *image = renderer.image();
    ASSERT_NE(image, nullptr);

    const PhMatrix4f vp = fixture.camera->getViewProjectionMatrix();
    const Eigen::Vector3d lineX = projectedAxis(vp, Eigen::Vector3d(1, 0, 0));
    const Eigen::Vector3d lineZ = projectedAxis(vp, Eigen::Vector3d(0, 0, 1));

    double worstRed = 0.0, worstBlue = 0.0;
    for (int y = 0; y < kView; ++y)
      for (int x = 0; x < kView; ++x) {
        const PhColor p = image->getPixel(x, y);
        const bool red = p.r > 0.20f && p.r > p.b * 1.5f && p.r > p.g * 1.5f;
        const bool blue = p.b > 0.20f && p.b > p.r * 1.5f && p.b > p.g * 1.5f;
        if (!red && !blue)
          continue;
        const Eigen::Vector3d at((x + 0.5) * 2.0 / kView - 1.0,
                                 1.0 - (y + 0.5) * 2.0 / kView, 1.0);
        const double d = std::abs((red ? lineX : lineZ).dot(at));
        (red ? worstRed : worstBlue) = std::max(red ? worstRed : worstBlue, d);
      }

    // The band is 1.5 px to either side plus its antialiasing ramp.
    EXPECT_LE(worstRed, 3.0)
        << "at azimuth " << azimuth << " the X axis colour reached " << worstRed
        << " px from the X axis";
    EXPECT_LE(worstBlue, 3.0)
        << "at azimuth " << azimuth << " the Z axis colour reached "
        << worstBlue << " px from the Z axis";
  }
}

// Where the plane meets the horizon it stops resolving: a single pixel spans an
// unbounded range of it, and the LOD -- which reads the local derivative --
// answers by asking for a lattice far coarser than anything else on screen. Its
// few lines sweep across that band as the camera turns, and the band itself
// piles every remaining decade into a couple of rows. What one sees is a hard
// bright line along the horizon that shimmers while the view moves.
//
// The band is faded out now, so the measurable property is that it is gone: the
// grid dissolves into the distance rather than ending in an edge, so no row is
// far brighter than the ones below it.
TEST_F(PhGridStabilityRender, TheGridDissolvesRatherThanEndingAtTheHorizon) {
  GridScene fixture;
  // Shallow enough to put the horizon in frame, and zoomed in far enough that
  // the grid reaches it rather than fading out on distance first.
  fixture.elevation = 8.0f;
  PhScene3dRenderer renderer;
  configure(renderer);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";

  // Well away from looking straight down an axis, where one whole family of
  // lattice lines lies flat across the frame and every row it lands on is a
  // bright row for an honest reason.
  for (float azimuth : {25.0f, 55.0f, 115.0f, 145.0f, 205.0f, 325.0f}) {
    fixture.orbit(0.1f, azimuth);
    ASSERT_TRUE(renderer.render(fixture.scene, *fixture.camera));
    const PhImage *image = renderer.image();
    ASSERT_NE(image, nullptr);

    std::vector<double> rowLuma(kView, 0.0);
    for (int y = 0; y < kView; ++y) {
      double sum = 0.0;
      for (int x = 0; x < kView; ++x) {
        const PhColor p = image->getPixel(x, y);
        // The axis lines run the width of the frame at some angles; they are
        // not the lattice and not what is being measured here.
        if ((p.r > 0.20f && p.r > p.b * 1.5f) ||
            (p.b > 0.20f && p.b > p.r * 1.5f))
          continue;
        sum += 0.30 * p.r + 0.59 * p.g + 0.11 * p.b;
      }
      rowLuma[y] = sum / kView;
    }

    const int brightest =
        int(std::max_element(rowLuma.begin(), rowLuma.end()) - rowLuma.begin());
    // Compared with the rows below it, which are always drawn -- above the
    // brightest row may be nothing but sky, and a median of that is zero.
    std::vector<double> below(
        rowLuma.begin() + std::min(kView - 1, brightest + 1),
        rowLuma.begin() + std::min(kView, brightest + 60));
    ASSERT_FALSE(below.empty()) << "the grid drew only at the bottom edge";
    std::sort(below.begin(), below.end());
    const double median = below[below.size() / 2];
    ASSERT_GT(median, 1e-6) << "nothing was drawn at azimuth " << azimuth;

    EXPECT_LE(rowLuma[brightest] / median, 2.5)
        << "at azimuth " << azimuth << " row " << brightest << " was "
        << rowLuma[brightest] / median
        << "x the rows below it -- the grid ends in a hard line at the horizon,"
           " which is the band that shimmers as the view moves";
  }
}
