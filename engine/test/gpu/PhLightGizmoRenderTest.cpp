#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhBonesComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhGridRendererComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhTransformGizmoComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// The light gizmo is what tells you a light is there and lets you click it.
// It is drawn in the overlay pass, so it is untouched by tone mapping and its
// colours arrive exactly as chosen -- which is what makes these measurable.
namespace {

constexpr PhColor kClearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);

class PhLightGizmoRender : public ::testing::Test {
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
  }
};

bool PhLightGizmoRender::_engineReady = false;

// One light at the origin and a camera looking at it. Nothing else, so every
// lit pixel in the frame belongs to the gizmo.
struct GizmoSceneFixture {
  PhScene3d scene;
  PhLightComponent3d *light = nullptr;
  PhNode3d *lightNode = nullptr;
  PhCameraComponent3d *camera = nullptr;
  PhNode3d *cameraNode = nullptr;

  explicit GizmoSceneFixture(PhLightComponent3d::LightType type =
                                 PhLightComponent3d::LightType::Point) {
    lightNode = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Light"));
    lightNode->transform().lookAt(PhVector3f(0.0f, -1.0f, 0.0f));
    auto component = std::make_shared<PhLightComponent3d>();
    component->setLightType(type);
    component->setRange(2.0f);
    component->setSpotAngle(30.0f);
    light = component.get();
    lightNode->addComponent(std::move(component));

    cameraNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto cameraComponent = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(cameraComponent);
    cameraNode->transform().setPosition({0.0f, 0.0f, 10.0f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    cameraComponent->setResolution({512, 512});
    cameraComponent->setPerspective(60.0f, 0.1f, 100.0f);
    camera = cameraComponent.get();
    scene.setRuntimeCamera(cameraComponent.get());
  }
};

struct GizmoImage {
  int litPixels = 0;
  PhColor brightest = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  // Widest horizontal run of lit pixels, as a stand-in for how large the gizmo
  // draws on screen.
  int widestSpan = 0;

  int size = 0;
  std::vector<bool> lit;
  // Red leading green leading blue: the selection's colour.
  std::vector<bool> orange;

  bool orangeNear(const PhVector2f &p, int radius) const {
    for (int dy = -radius; dy <= radius; ++dy)
      for (int dx = -radius; dx <= radius; ++dx) {
        const int x = static_cast<int>(p.x()) + dx;
        const int y = static_cast<int>(p.y()) + dy;
        if (x >= 0 && y >= 0 && x < size && y < size &&
            orange[static_cast<size_t>(y) * size + x])
          return true;
      }
    return false;
  }

  bool at(int x, int y) const {
    if (x < 0 || y < 0 || x >= size || y >= size)
      return false;
    return lit[static_cast<size_t>(y) * size + x];
  }

  // Any lit pixel within `radius` of (x, y). Lines are rasterized where the
  // maths says, not where a single sample happens to land.
  bool near(float x, float y, int radius) const {
    for (int dy = -radius; dy <= radius; ++dy)
      for (int dx = -radius; dx <= radius; ++dx)
        if (at(static_cast<int>(x) + dx, static_cast<int>(y) + dy))
          return true;
    return false;
  }

  // How far the drawing reaches from the middle of the frame.
  float radiusFromCenter() const {
    const float center = size * 0.5f;
    float furthest = 0.0f;
    for (int y = 0; y < size; ++y)
      for (int x = 0; x < size; ++x)
        if (at(x, y)) {
          const float dx = x - center;
          const float dy = y - center;
          furthest = std::max(furthest, std::sqrt(dx * dx + dy * dy));
        }
    return furthest;
  }

  // The topmost lit pixel. In these scenes the cone's rim reaches higher than
  // anything else, so this is a rim pixel without having to work out where the
  // rim is.
  bool topmostLit(int &outX, int &outY) const {
    for (int y = 0; y < size; ++y)
      for (int x = 0; x < size; ++x)
        if (at(x, y)) {
          outX = x;
          outY = y;
          return true;
        }
    return false;
  }

  // How close the lit shape containing (startX, startY) gets to (x, y).
  // The cone's outline is the only thing joining the rim to the apex, so this
  // says whether it was drawn without depending on which rim points it chose.
  float shapeReach(int startX, int startY, float x, float y) const {
    std::vector<bool> seen(lit.size(), false);
    std::vector<int> stack{startY * size + startX};
    seen[stack.front()] = true;
    float closest = static_cast<float>(size);
    while (!stack.empty()) {
      const int index = stack.back();
      stack.pop_back();
      const int cx = index % size;
      const int cy = index / size;
      const float dx = cx - x;
      const float dy = cy - y;
      closest = std::min(closest, std::sqrt(dx * dx + dy * dy));
      for (int oy = -1; oy <= 1; ++oy)
        for (int ox = -1; ox <= 1; ++ox) {
          const int nx = cx + ox;
          const int ny = cy + oy;
          if (nx < 0 || ny < 0 || nx >= size || ny >= size)
            continue;
          const int n = ny * size + nx;
          if (lit[n] && !seen[n]) {
            seen[n] = true;
            stack.push_back(n);
          }
        }
    }
    return closest;
  }

  int litPixelsInBand(float inner, float outer) const {
    const float center = size * 0.5f;
    int count = 0;
    for (int y = 0; y < size; ++y)
      for (int x = 0; x < size; ++x) {
        if (!at(x, y))
          continue;
        const float dx = x - center;
        const float dy = y - center;
        const float r = std::sqrt(dx * dx + dy * dy);
        if (r >= inner && r <= outer)
          ++count;
      }
    return count;
  }
};

// Where a world point lands in the frame, taken from the same matrix the
// renderer uses rather than worked out by hand.
PhVector2f project(PhCameraComponent3d &camera, const PhVector3f &world,
                   int size) {
  const PhMatrix4f viewProjection = camera.viewProjectionMatrix();
  const auto clip =
      viewProjection * PhVector4f(world.x(), world.y(), world.z(), 1.0f);
  const float w = clip(3);
  return PhVector2f((clip(0) / w * 0.5f + 0.5f) * size,
                    (0.5f - clip(1) / w * 0.5f) * size);
}

// Renders through renderEditor, which is the path that draws gizmos at all.
bool renderGizmo(PhScene3d &scene, std::vector<PhNode3d *> selection,
                 GizmoImage &out, int size = 128) {
  PhScene3dRenderer renderer;
  renderer.setSize(size, size);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);

  auto *camera = scene.runtimeCamera();
  if (!camera)
    return false;
  if (!renderer.renderEditor(scene, *camera, selection))
    return false;

  const PhImage *image = renderer.image();
  if (!image)
    return false;

  out = GizmoImage{};
  out.size = size;
  out.lit.assign(static_cast<size_t>(size) * size, false);
  out.orange.assign(static_cast<size_t>(size) * size, false);
  for (int y = 0; y < image->height(); ++y) {
    int span = 0;
    for (int x = 0; x < image->width(); ++x) {
      const PhColor p = image->getPixel(x, y);
      const bool lit = p.r + p.g + p.b > 0.08f;
      if (lit) {
        ++out.litPixels;
        ++span;
        out.lit[static_cast<size_t>(y) * size + x] = true;
        out.orange[static_cast<size_t>(y) * size + x] =
            p.r > p.g + 0.1f && p.g > p.b + 0.1f;
        if (p.r + p.g + p.b >
            out.brightest.r + out.brightest.g + out.brightest.b)
          out.brightest = p;
      } else {
        span = 0;
      }
      out.widestSpan = std::max(out.widestSpan, span);
    }
  }
  return true;
}

bool renderGizmo(PhScene3d &scene, PhNode3d *selected, GizmoImage &out,
                 int size = 128) {
  std::vector<PhNode3d *> selection;
  if (selected)
    selection.push_back(selected);
  return renderGizmo(scene, std::move(selection), out, size);
}

} // namespace

// ── The marker ───────────────────────────────────────────────────────────────

// It is drawn whether or not the light is selected: it is the only thing
// saying a light is there, and it is what a click has to land on.
TEST_F(PhLightGizmoRender, MarkerIsDrawnWhenNotSelected) {
  GizmoSceneFixture fixture;

  GizmoImage image;
  if (!renderGizmo(fixture.scene, nullptr, image))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(image.litPixels, 0) << "an unselected light drew nothing at all";
}

// White normally, and the camera gizmo's orange when selected, so a selection
// reads the same whatever kind of object it is.
TEST_F(PhLightGizmoRender, SelectionTurnsTheGizmoOrange) {
  GizmoSceneFixture fixture;

  GizmoImage plain;
  if (!renderGizmo(fixture.scene, nullptr, plain))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(plain.litPixels, 0);
  // White: the channels agree.
  EXPECT_NEAR(plain.brightest.r, plain.brightest.b, 0.1f);
  EXPECT_NEAR(plain.brightest.g, plain.brightest.b, 0.1f);

  GizmoImage selected;
  ASSERT_TRUE(renderGizmo(fixture.scene, fixture.lightNode, selected));
  // Orange: red leads, blue trails.
  EXPECT_GT(selected.brightest.r, selected.brightest.g);
  EXPECT_GT(selected.brightest.g, selected.brightest.b);
}

// A multi-selection is all orange, not just the first of it.
TEST_F(PhLightGizmoRender, EverySelectedLightTurnsOrange) {
  GizmoSceneFixture fixture;
  auto secondOwned = std::make_unique<PhNode3d>("Second");
  auto *second = secondOwned.get();
  second->transform().setPosition({3.0f, 0.0f, 0.0f});
  second->addComponent(std::make_shared<PhLightComponent3d>());
  fixture.scene.rootNode()->addChild(std::move(secondOwned));
  const PhVector2f first =
      project(*fixture.camera, fixture.lightNode->transform().position(), 128);
  const PhVector2f other = project(*fixture.camera, {3.0f, 0.0f, 0.0f}, 128);

  GizmoImage one;
  if (!renderGizmo(fixture.scene, fixture.lightNode, one))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_TRUE(one.orangeNear(first, 6));
  EXPECT_FALSE(one.orangeNear(other, 6));

  GizmoImage both;
  ASSERT_TRUE(renderGizmo(fixture.scene, {fixture.lightNode, second}, both));
  EXPECT_TRUE(both.orangeNear(first, 6));
  EXPECT_TRUE(both.orangeNear(other, 6))
      << "the second of the set stayed white";
}

// A selected object marks its origin with a dot, even one with nothing of its
// own to draw; an unselected one does not.
TEST_F(PhLightGizmoRender, ASelectedObjectShowsItsOrigin) {
  GizmoSceneFixture fixture;
  auto emptyOwned = std::make_unique<PhNode3d>("Empty");
  auto *empty = emptyOwned.get();
  empty->transform().setPosition({3.0f, 2.0f, 0.0f});
  fixture.scene.rootNode()->addChild(std::move(emptyOwned));
  const PhVector2f origin = project(*fixture.camera, {3.0f, 2.0f, 0.0f}, 128);

  GizmoImage plain;
  if (!renderGizmo(fixture.scene, nullptr, plain))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_FALSE(plain.near(origin.x(), origin.y(), 3));

  GizmoImage selected;
  ASSERT_TRUE(renderGizmo(fixture.scene, empty, selected));
  EXPECT_TRUE(selected.orangeNear(origin, 2));
}

// Sized in pixels, so moving the camera away must not shrink it. This is the
// difference between a marker and a piece of world geometry.
TEST_F(PhLightGizmoRender, MarkerKeepsItsSizeOnScreen) {
  GizmoSceneFixture fixture;

  GizmoImage near;
  if (!renderGizmo(fixture.scene, nullptr, near))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(near.litPixels, 0);

  fixture.cameraNode->transform().setPosition({0.0f, 0.0f, 40.0f});
  fixture.cameraNode->transform().lookAt(PhVector3f::Zero());

  GizmoImage far;
  ASSERT_TRUE(renderGizmo(fixture.scene, nullptr, far));

  // Four times further away. World-sized geometry would cover a sixteenth of
  // the pixels; this should be within a rounding of the same.
  EXPECT_NEAR(static_cast<float>(far.litPixels),
              static_cast<float>(near.litPixels),
              static_cast<float>(near.litPixels) * 0.25f);
}

// On an enlarged screen the picture has more pixels than the view: all that is
// drawn over the scene is as large in the view, its lines as wide.
TEST_F(PhLightGizmoRender, OverlaysKeepTheirSizeInAFinerPicture) {
  constexpr int kView = 240;
  enum Kind { Marker, Handles, Outline, Grid };
  for (const Kind kind : {Marker, Handles, Outline, Grid}) {
    GizmoSceneFixture fixture;
    std::vector<PhNode3d *> selection;
    if (kind != Marker) {
      fixture.scene.rootNode()->takeChild(fixture.lightNode);
      auto *node = fixture.scene.rootNode()->addChild(
          std::make_unique<PhNode3d>("Node"));
      if (kind == Handles) {
        auto gizmo = std::make_shared<PhTransformGizmoComponent3d>();
        gizmo->setMode(PhTransformGizmoMode::Rotate);
        gizmo->setView(fixture.camera, kView, kView);
        node->addComponent(gizmo);
      } else if (kind == Outline) {
        auto mesh = std::make_shared<PhMeshComponent3d>();
        mesh->setMesh(
            PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
                PhPrimitiveMesh3d::makeBoxGeometry(4.0f, 4.0f, 4.0f))));
        node->addComponent(mesh);
        selection.push_back(node);
      } else {
        node->addComponent(std::make_shared<PhGridRendererComponent3d>());
        fixture.cameraNode->transform().setPosition({3.0f, 6.0f, 9.0f});
        fixture.cameraNode->transform().lookAt(PhVector3f::Zero());
      }
    }

    // How much light there is and how far it reaches, by the view's pixels.
    struct Drawn {
      float light = 0.0f;
      float reach = 0.0f;
    };
    const auto drawn = [&](float ratio) {
      PhScene3dRenderer renderer;
      const int size = static_cast<int>(std::lround(kView * ratio));
      renderer.setSize(size, size, ratio);
      renderer.setClearColor(kClearColor);
      renderer.postProcess().setToneMapping(PhToneMapping::None);
      renderer.postProcess().setFxaaEnabled(false);
      Drawn out;
      if (!renderer.renderEditor(fixture.scene, *fixture.camera, selection) ||
          !renderer.image())
        return out;
      for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
          const PhColor c = renderer.image()->getPixel(x, y);
          const float light = c.r + c.g + c.b;
          out.light += light / (ratio * ratio);
          if (light > 0.3f)
            out.reach = std::max(out.reach, std::hypot(x + 0.5f - size * 0.5f,
                                                       y + 0.5f - size * 0.5f) /
                                                ratio);
        }
      return out;
    };
    const Drawn plain = drawn(1.0f);
    ASSERT_GT(plain.light, 20.0f) << kind;
    for (const float ratio : {1.5f, 2.0f, 3.0f}) {
      const Drawn fine = drawn(ratio);
      EXPECT_NEAR(fine.light / plain.light, 1.0f, 0.12f)
          << kind << " " << ratio;
      EXPECT_NEAR(fine.reach, plain.reach, 1.5f) << kind << " " << ratio;
    }
  }
}

// ── What the light covers, only while selected ───────────────────────────────

// A point light's range ring, a spot's cone, a directional's arrow: all of them
// answer a question you ask about the light you are editing, and all of them
// would bury the viewport if every light drew them at once.
TEST_F(PhLightGizmoRender, RangeShapesAppearOnlyWhenSelected) {
  for (auto type : {PhLightComponent3d::LightType::Point,
                    PhLightComponent3d::LightType::Spot,
                    PhLightComponent3d::LightType::Directional,
                    PhLightComponent3d::LightType::Rectangle,
                    PhLightComponent3d::LightType::Disk}) {
    GizmoSceneFixture fixture(type);
    fixture.light->setAreaWidth(3.0f);

    GizmoImage plain;
    if (!renderGizmo(fixture.scene, nullptr, plain))
      GTEST_SKIP() << "offscreen render unavailable";

    GizmoImage selected;
    ASSERT_TRUE(renderGizmo(fixture.scene, fixture.lightNode, selected));

    EXPECT_GT(selected.litPixels, plain.litPixels)
        << "selecting drew nothing extra, for light type "
        << static_cast<int>(type);
    // The shapes are world-sized and much larger than the marker, so they
    // widen the drawing well beyond it.
    EXPECT_GT(selected.widestSpan, plain.widestSpan)
        << "the range shape is no wider than the marker, for light type "
        << static_cast<int>(type);
  }
}

// A point light's ring is world-sized: its range is a distance in the scene,
// so doubling it doubles the circle.
TEST_F(PhLightGizmoRender, PointRangeRingIsWorldSized) {
  GizmoSceneFixture fixture(PhLightComponent3d::LightType::Point);

  GizmoImage small;
  if (!renderGizmo(fixture.scene, fixture.lightNode, small))
    GTEST_SKIP() << "offscreen render unavailable";

  fixture.light->setRange(4.0f);
  GizmoImage large;
  ASSERT_TRUE(renderGizmo(fixture.scene, fixture.lightNode, large));

  EXPECT_GT(large.widestSpan, small.widestSpan + 5);
}

// ── The spot cone's outline ──────────────────────────────────────────────────

// Not a test: prints where a gizmo actually lands, for picking the regions the
// tests below measure. Sampling points worked out by hand has been wrong every
// time it was tried here. Run with --gtest_also_run_disabled_tests.
TEST_F(PhLightGizmoRender, DISABLED_DumpSpotGizmo) {
  GizmoSceneFixture fixture(PhLightComponent3d::LightType::Spot);
  fixture.light->setRange(4.0f);
  fixture.light->setSpotAngle(30.0f);
  fixture.lightNode->transform().lookAt(PhVector3f(1.0f, 0.0f, 0.0f));

  GizmoImage image;
  ASSERT_TRUE(renderGizmo(fixture.scene, fixture.lightNode, image, 256));

  const PhVector2f apex = project(*fixture.camera, PhVector3f::Zero(), 256);
  const PhVector2f end =
      project(*fixture.camera, PhVector3f(4.0f, 0.0f, 0.0f), 256);
  std::printf("apex (%.1f, %.1f)  cone end (%.1f, %.1f)\n", apex.x(), apex.y(),
              end.x(), end.y());
  for (int y = 0; y < image.size; y += 2) {
    std::string row;
    for (int x = 0; x < image.size; ++x)
      row += image.at(x, y) ? '#' : '.';
    std::printf("%3d %s\n", y, row.c_str());
  }
}

// Seen from the side, the two lines that bound the cone run from the apex to
// the rim, and they are what makes it read as a cone rather than a circle
// floating in front of a light.
TEST_F(PhLightGizmoRender, SpotConeOutlineReachesTheRimFromTheSide) {
  // A range well past where the direction arrow stops, in a frame large enough
  // that the gap between them is real: the test reads "the rim leads back to
  // the apex", and the arrow must not be able to answer that by itself.
  constexpr int kSize = 256;
  GizmoSceneFixture fixture(PhLightComponent3d::LightType::Spot);
  fixture.light->setRange(4.0f);
  fixture.light->setSpotAngle(30.0f);
  // Across the view, so the whole cone is in profile.
  fixture.lightNode->transform().lookAt(PhVector3f(1.0f, 0.0f, 0.0f));

  GizmoImage image;
  if (!renderGizmo(fixture.scene, fixture.lightNode, image, kSize))
    GTEST_SKIP() << "offscreen render unavailable";

  // Start from the rim and follow the drawing. Only the outline leads from
  // there back to the apex.
  int rimX = 0;
  int rimY = 0;
  ASSERT_TRUE(image.topmostLit(rimX, rimY));
  const PhVector2f apex = project(*fixture.camera, PhVector3f::Zero(), kSize);
  ASSERT_GT(std::abs(rimY - apex.y()), 30.0f)
      << "the topmost pixel is the marker, not the rim";

  EXPECT_LT(image.shapeReach(rimX, rimY, apex.x(), apex.y()), 6.0f)
      << "the rim does not lead back to the apex; the cone has no outline";
}

// Looking into the cone, the apex falls inside the rim and the cone has no
// outline: any pair of lines drawn then would cut across the circle instead of
// bounding it. The band between the marker and the rim has to stay empty.
TEST_F(PhLightGizmoRender, SpotConeDropsItsOutlineWhenSeenFromWithin) {
  GizmoSceneFixture fixture(PhLightComponent3d::LightType::Spot);
  fixture.light->setRange(3.0f);
  fixture.light->setSpotAngle(45.0f);
  // Straight back at the viewer, so the rim surrounds the apex on screen.
  fixture.lightNode->transform().lookAt(PhVector3f(0.0f, 0.0f, 1.0f));

  GizmoImage marker;
  if (!renderGizmo(fixture.scene, nullptr, marker))
    GTEST_SKIP() << "offscreen render unavailable";
  // The marker's own reach, measured rather than assumed, so the band below is
  // known to be clear of it.
  const float markerRadius = marker.radiusFromCenter();

  const float radius = 3.0f * std::tan(45.0f * 3.14159265f / 180.0f);
  const PhVector2f apex = project(*fixture.camera, PhVector3f::Zero(), 128);
  const PhVector2f rim =
      project(*fixture.camera, PhVector3f(radius, 0.0f, 3.0f), 128);
  const float rimRadius = (rim - apex).norm();
  ASSERT_GT(rimRadius, markerRadius + 8.0f)
      << "the rim is not clear of the marker; the band proves nothing";

  GizmoImage image;
  ASSERT_TRUE(renderGizmo(fixture.scene, fixture.lightNode, image));
  EXPECT_EQ(image.litPixelsInBand(markerRadius + 3.0f, rimRadius - 3.0f), 0)
      << "the cone drew an outline while the viewer was inside it";
}

// ── Picking ──────────────────────────────────────────────────────────────────

// Clicking the marker selects the light. Without this a light can only be
// reached from the outliner.
TEST_F(PhLightGizmoRender, ClickingTheMarkerPicksTheLight) {
  GizmoSceneFixture fixture;

  // The light sits at the origin, which the camera looks straight at, so it
  // projects to the middle of the viewport.
  auto *hit = fixture.scene.pickNode(64.0f, 64.0f, *fixture.camera, 128, 128);
  EXPECT_EQ(hit, fixture.lightNode);

  // A corner is nowhere near it.
  auto *miss = fixture.scene.pickNode(4.0f, 4.0f, *fixture.camera, 128, 128);
  EXPECT_EQ(miss, nullptr);
}

// The marker is drawn at a fixed pixel size, so it has to be picked at one
// too: a world-space test would shrink the target exactly where the drawing
// does not, and a distant light would become unclickable.
TEST_F(PhLightGizmoRender, MarkerStaysPickableFromFarAway) {
  GizmoSceneFixture fixture;

  fixture.cameraNode->transform().setPosition({0.0f, 0.0f, 200.0f});
  fixture.cameraNode->transform().lookAt(PhVector3f::Zero());

  auto *hit = fixture.scene.pickNode(64.0f, 64.0f, *fixture.camera, 128, 128);
  EXPECT_EQ(hit, fixture.lightNode);
}

// ── Bones ────────────────────────────────────────────────────────────────────

// A bone is drawn as an octahedron, its square waist turned with the head
// joint: seen from the front, the waist's corners are where the head's x axis
// puts them, and turning the joint about the bone moves them in.
TEST_F(PhLightGizmoRender, ABoneShowsWhichWayItIsRolled) {
  for (const float roll : {0.0f, 45.0f}) {
    PhScene3d scene;
    auto *figure =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Figure"));
    figure->addComponent(std::make_shared<PhBonesComponent3d>());
    auto *hips = figure->addChild(std::make_unique<PhNode3d>("Hips"));
    hips->transform().setPosition({0.0f, -2.0f, 0.0f});
    hips->transform().setRotation(
        PhQuaternionf(PhVector3f(0, 1, 0), roll * 3.14159265f / 180.0f));
    auto *spine = hips->addChild(std::make_unique<PhNode3d>("Spine"));
    // Straight up in the world, whatever the roll.
    spine->transform().setPosition(hips->transform().rotation().conjugate() *
                                   PhVector3f(0, 4, 0));

    auto *cameraNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 0.0f, 6.0f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({256, 256});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());

    GizmoImage image;
    ASSERT_TRUE(renderGizmo(scene, {}, image, 256));
    // The waist is a tenth of the way up and a tenth of the length across.
    const PhVector2f wide = project(*camera, {0.4f, -1.6f, 0.0f}, 256);
    const PhVector2f turned = project(*camera, {0.283f, -1.6f, 0.0f}, 256);
    const PhVector2f tip = project(*camera, {0.0f, 2.0f, 0.0f}, 256);
    EXPECT_TRUE(image.near(tip.x(), tip.y(), 1)) << "roll " << roll;
    if (roll == 0.0f) {
      EXPECT_TRUE(image.near(wide.x(), wide.y(), 1));
    } else {
      EXPECT_FALSE(image.near(wide.x(), wide.y(), 1));
      EXPECT_TRUE(image.near(turned.x(), turned.y(), 1));
    }
  }
}

// An emitter is a marker to click, and once chosen the shape its particles are
// born on and the way they set off, turned and stretched as its node is.
TEST_F(PhLightGizmoRender, AnEmitterShowsWhereItsParticlesSetOff) {
  constexpr int size = 256;
  GizmoSceneFixture fixture;
  auto *node =
      fixture.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Emitter"));
  fixture.scene.rootNode()->takeChild(fixture.lightNode);
  auto particles = std::make_shared<PhParticleResource>();
  PhParticleSettings settings;
  settings.shape = PhParticleShape::Cone;
  settings.shapeSize = {1.0f, 0.0f, 0.0f};
  settings.spread = 30.0f;
  settings.speed = {1.0f, 4.0f};
  particles->setSettings(settings);
  auto emitter = std::make_shared<PhParticleComponent3d>();
  emitter->setParticles(PhRef<PhParticleResource>(particles));
  node->addComponent(emitter);

  GizmoImage image;
  ASSERT_TRUE(renderGizmo(fixture.scene, {}, image, size));
  EXPECT_GT(image.litPixels, 10);
  EXPECT_LT(image.radiusFromCenter(), 24.0f);

  // Two metres on, leaning out by a half of that.
  const float reach = 1.0f + 2.0f * std::sin(std::numbers::pi_v<float> / 6);
  const float height = 2.0f * std::cos(std::numbers::pi_v<float> / 6);
  const auto shows = [&](const PhVector3f &local) {
    const auto world =
        node->worldMatrix() * PhVector4f(local.x(), local.y(), local.z(), 1.0f);
    return image.orangeNear(
        project(*fixture.camera, {world(0), world(1), world(2)}, size), 2);
  };
  ASSERT_TRUE(renderGizmo(fixture.scene, {node}, image, size));
  EXPECT_TRUE(shows({1.0f, 0.0f, 0.0f}));
  EXPECT_TRUE(shows({reach, height, 0.0f}));
  EXPECT_TRUE(shows({-reach, height, 0.0f}));

  node->transform().setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), std::numbers::pi_v<float> / 2.0f));
  node->transform().setScale({1.0f, 0.5f, 1.0f});
  ASSERT_TRUE(renderGizmo(fixture.scene, {node}, image, size));
  EXPECT_TRUE(shows({reach, height, 0.0f}));
  EXPECT_TRUE(shows({-reach, height, 0.0f}));

  settings.shape = PhParticleShape::Box;
  settings.shapeSize = {4.0f, 2.0f, 1.0f};
  particles->setSettings(settings);
  ASSERT_TRUE(renderGizmo(fixture.scene, {node}, image, size));
  EXPECT_TRUE(shows({2.0f, 1.0f, 0.5f}));
  EXPECT_TRUE(shows({-2.0f, -1.0f, 0.5f}));

  PhPickContext pick;
  pick.viewProjection = fixture.camera->viewProjectionMatrix();
  pick.viewportWidth = pick.viewportHeight = size;
  pick.rayOrigin = {0.0f, 0.0f, 10.0f};
  pick.rayDirection = {0.0f, 0.0f, -1.0f};
  pick.cursor = {size * 0.5f + 6.0f, size * 0.5f - 12.0f};
  EXPECT_NEAR(emitter->pick(pick), 10.0f, 1e-3f);
  pick.cursor = {size * 0.5f + 40.0f, size * 0.5f};
  EXPECT_LT(emitter->pick(pick), 0.0f);
}
