#include <core/PhPrimitiveMesh3d.hpp>
#include <math/PhHalf.hpp>
#include <render/PhSceneShot.hpp>
#include "PhCyclesProvider.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What a scene is to Cycles: as bright, and the same way round, as the engine
// has it. On the processor, where nothing has to be made ready; PH_CYCLES_GPU
// says otherwise.
namespace {
constexpr float kPi = std::numbers::pi_v<float>;
constexpr int kSize = 48;

using Shot = PhSceneShot;
using Surface = PhSceneShot::Surface;
using Rgba = std::array<float, 4>;

struct Seen {
  PhShotPicture picture;
  std::map<std::string, int> leftOut;
  // From the top left, 0 to 1.
  Rgba at(float x, float y) const {
    const int column =
        std::min(int(x * float(picture.width)), picture.width - 1);
    const int row =
        std::min(int(y * float(picture.height)), picture.height - 1);
    Rgba sum{};
    // A few, for what noise there is.
    for (int dy = -1; dy <= 1; ++dy)
      for (int dx = -1; dx <= 1; ++dx) {
        const int px = std::clamp(column + dx, 0, picture.width - 1);
        const int py = std::clamp(row + dy, 0, picture.height - 1);
        for (size_t k = 0; k < 4; ++k)
          sum[k] +=
              picture.pixels[(size_t(py) * size_t(picture.width) + size_t(px)) *
                                 4 +
                             k] /
              9.0f;
      }
    return sum;
  }
};

class PhantomCyclesTest : public ::testing::Test {
protected:
  void SetUp() override {
    std::string error;
    _renderer = PhCyclesProvider(PH_CYCLES_KERNELS,
                                 std::getenv("PH_CYCLES_GPU") == nullptr)
                    .create(error);
    ASSERT_NE(_renderer, nullptr) << error;
  }

  // Of a picture four metres wide that shows the place z = 0 from in front.
  static Shot shot() {
    Shot made;
    made.width = made.height = kSize;
    made.camera.position = {0.0f, 0.0f, -4.0f};
    made.camera.left = made.camera.bottom = -0.5f;
    made.camera.rightSide = made.camera.top = 0.5f;
    return made;
  }
  // `size` metres across, towards the camera, its picture upright.
  static std::shared_ptr<const PhMesh3d>
  pane(float size, const PhColor &left = {1.0f, 1.0f, 1.0f, 1.0f},
       const PhColor &right = {1.0f, 1.0f, 1.0f, 1.0f}) {
    const float h = 0.5f * size;
    const PhVector3f back(0.0f, 0.0f, -1.0f);
    const std::vector<PhMesh3d::Vertex> vertices = {
        {{-h, -h, 0.0f}, back, left, {0.0f, 1.0f}},
        {{-h, h, 0.0f}, back, left, {0.0f, 0.0f}},
        {{h, h, 0.0f}, back, right, {1.0f, 0.0f}},
        {{h, -h, 0.0f}, back, right, {1.0f, 1.0f}}};
    const std::vector<uint32_t> indices = {0, 1, 2, 0, 2, 3};
    auto mesh = std::make_shared<PhMesh3d>();
    mesh->setVertexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                    vertices.size() * sizeof(PhMesh3d::Vertex)),
        uint32_t(vertices.size()));
    mesh->setIndexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                    indices.size() * sizeof(uint32_t)),
        uint32_t(indices.size()));
    return mesh;
  }
  // The same lying down, its front up.
  static std::shared_ptr<const PhMesh3d> ground(float size) {
    const auto upright = pane(size);
    std::vector<PhMesh3d::Vertex> vertices(upright->vertices().begin(),
                                           upright->vertices().end());
    for (auto &vertex : vertices) {
      vertex.position = {vertex.position.x(), 0.0f, vertex.position.y()};
      vertex.normal = {0.0f, 1.0f, 0.0f};
    }
    auto mesh = std::make_shared<PhMesh3d>(*upright);
    mesh->setVertexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                    vertices.size() * sizeof(PhMesh3d::Vertex)),
        uint32_t(vertices.size()));
    return mesh;
  }
  // White, dull, and nothing but that.
  static Surface chalk() {
    Surface surface;
    surface.baseColor = {1.0f, 1.0f, 1.0f, 1.0f};
    surface.specularWeight = 0.0f;
    surface.specularRoughness = 1.0f;
    return surface;
  }
  static Shot::Thing &put(Shot &shot, std::shared_ptr<const PhMesh3d> mesh,
                          Surface surface,
                          const PhVector3f &at = {0.0f, 0.0f, 0.0f}) {
    Shot::Thing thing;
    thing.mesh = std::move(mesh);
    thing.surfaces = {int(shot.surfaces.size())};
    shot.surfaces.push_back(std::move(surface));
    Shot::Place place;
    for (int i = 0; i < 3; ++i)
      place.toWorld(i, 3) = at[i];
    thing.places = {place};
    shot.things.push_back(std::move(thing));
    return shot.things.back();
  }
  static PhLightRenderData &shine(Shot &shot, PhLightKind kind) {
    Shot::Light light;
    light.light.kind = kind;
    light.light.intensity = 1.0f;
    light.light.isInUnits = true;
    light.light.position = {0.0f, 0.0f, -2.0f};
    light.light.direction = {0.0f, 0.0f, 1.0f};
    shot.lights.push_back(light);
    return shot.lights.back().light;
  }
  // Two by two: the first row is the upper.
  static Shot::Map map(std::array<std::array<uint8_t, 4>, 4> texels) {
    auto picture = std::make_shared<Shot::Picture>();
    picture->width = picture->height = 64;
    for (int y = 0; y < 64; ++y)
      for (int x = 0; x < 64; ++x)
        for (const uint8_t value : texels[size_t(y / 32 * 2 + x / 32)])
          picture->pixels.push_back(value);
    Shot::Map made;
    made.picture = picture;
    return made;
  }

  Seen seen(const Shot &shot, int rays = 64) {
    Seen made;
    std::string error;
    PhShotQuality quality;
    quality.rays = rays;
    quality.denoise = _denoise;
    quality.seed = _seed;
    EXPECT_TRUE(
        _renderer->render(shot, quality, made.picture, made.leftOut, error, {}))
        << error;
    EXPECT_EQ(made.picture.width, shot.width);
    EXPECT_EQ(made.picture.height, shot.height);
    if (made.picture.pixels.empty())
      made.picture = {1, 1, {-1.0f, -1.0f, -1.0f, -1.0f}};
    return made;
  }

  std::unique_ptr<PhShotRenderer> _renderer;
  bool _denoise = false;
  int _seed = 0;
};
} // namespace

// ── Lights ───────────────────────────────────────────────────────────────────

TEST_F(PhantomCyclesTest, ASunIsAsBrightAsInTheEngine) {
  Shot shot = this->shot();
  put(shot, pane(8.0f), chalk());
  shine(shot, PhLightKind::Directional);
  const Rgba middle = seen(shot).at(0.5f, 0.5f);
  EXPECT_NEAR(middle[0], 1.0f / kPi, 0.01f);
  EXPECT_NEAR(middle[3], 1.0f, 0.001f);
  // However wide it looks.
  shot.lights[0].light.size = 0.1f;
  EXPECT_NEAR(seen(shot, 256).at(0.5f, 0.5f)[0], 1.0f / kPi, 0.015f);
}

TEST_F(PhantomCyclesTest, ALampGoesByItsCandelas) {
  for (const PhLightKind kind : {PhLightKind::Point, PhLightKind::Spot,
                                 PhLightKind::Rectangle, PhLightKind::Disk})
    for (const float size : {0.0f, 0.1f}) {
      SCOPED_TRACE(std::to_string(int(kind)) + ", " + std::to_string(size));
      Shot shot = this->shot();
      put(shot, pane(8.0f), chalk());
      auto &light = shine(shot, kind);
      light.intensity = 10.0f;
      light.size = size;
      light.halfAcross = {0.05f + size, 0.0f, 0.0f};
      light.halfUp = {0.0f, 0.05f + size, 0.0f};
      EXPECT_NEAR(seen(shot, 256).at(0.5f, 0.5f)[0], 10.0f / 4.0f / kPi, 0.04f);
    }
}

TEST_F(PhantomCyclesTest, ASpotEndsAtItsCone) {
  Shot shot = this->shot();
  put(shot, pane(8.0f), chalk());
  auto &light = shine(shot, PhLightKind::Spot);
  light.intensity = 10.0f;
  // Half a metre each way, two metres on.
  light.cosOuter = std::cos(std::atan(0.25f));
  light.cosInner = std::cos(std::atan(0.2f));
  const Seen seen = this->seen(shot);
  EXPECT_GT(seen.at(0.5f, 0.5f)[0], 0.5f);
  EXPECT_GT(seen.at(0.58f, 0.5f)[0], 0.5f);
  EXPECT_NEAR(seen.at(0.7f, 0.5f)[0], 0.0f, 0.001f);
}

TEST_F(PhantomCyclesTest, ASurfaceLightShowsItsPictureUpright) {
  Shot shot = this->shot();
  // In a mirror behind the camera's back, as it were: the lamp is where the
  // camera looks, turned to it, and a smooth metal shows it.
  Surface mirror;
  mirror.metalness = 1.0f;
  mirror.baseColor = {1.0f, 1.0f, 1.0f, 1.0f};
  mirror.specularRoughness = 0.0f;
  put(shot, pane(8.0f), mirror);
  auto &light = shine(shot, PhLightKind::Rectangle);
  light.position = {0.0f, 0.0f, -4.5f};
  light.intensity = 64.0f;
  light.halfAcross = {4.0f, 0.0f, 0.0f};
  light.halfUp = {0.0f, 4.0f, 0.0f};
  shot.lights[0].picture = map({{{255, 0, 0, 255},
                                 {0, 255, 0, 255},
                                 {0, 0, 255, 255},
                                 {255, 255, 255, 255}}});
  const Seen seen = this->seen(shot);
  // Upright to who looks at it, and the mirror turns that round.
  const Rgba left = seen.at(0.3f, 0.3f), right = seen.at(0.7f, 0.3f),
             below = seen.at(0.7f, 0.7f);
  EXPECT_GT(left[1], 0.2f);
  EXPECT_LT(left[0], 0.05f);
  EXPECT_GT(right[0], 0.2f);
  EXPECT_LT(right[1], 0.05f);
  EXPECT_GT(below[2], 0.2f);
  EXPECT_LT(below[1], 0.05f);
}

// ── The sky ──────────────────────────────────────────────────────────────────

TEST_F(PhantomCyclesTest, LightFromAllRoundIsAsBrightAsItIs) {
  Shot shot = this->shot();
  put(shot, pane(1.0f), chalk());
  shot.sky.color = {0.5f, 0.25f, 0.1f, 1.0f};
  const Seen open = seen(shot, 256);
  EXPECT_NEAR(open.at(0.5f, 0.5f)[0], 0.5f, 0.02f);
  EXPECT_NEAR(open.at(0.5f, 0.5f)[1], 0.25f, 0.02f);
  // Not to be seen, it leaves the picture open.
  EXPECT_NEAR(open.at(0.1f, 0.1f)[3], 0.0f, 0.001f);
  shot.sky.isSeen = true;
  shot.sky.lights = 2.0f;
  const Seen seen = this->seen(shot, 256);
  EXPECT_NEAR(seen.at(0.1f, 0.1f)[0], 0.5f, 0.01f);
  EXPECT_NEAR(seen.at(0.1f, 0.1f)[3], 1.0f, 0.001f);
  EXPECT_NEAR(seen.at(0.5f, 0.5f)[0], 1.0f, 0.04f);
}

TEST_F(PhantomCyclesTest, TheSkyIsTurnedAsInTheEngine) {
  // Eight parts from left to right, each of its own brightness, the lower half
  // blue.
  auto picture = std::make_shared<Shot::Picture>();
  picture->width = 128;
  picture->height = 64;
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 128; ++x)
      for (const uint8_t value : {uint8_t(x / 16 * 32), uint8_t(0),
                                  uint8_t(y < 32 ? 0 : 255), uint8_t(255)})
        picture->pixels.push_back(value);
  for (const float turned : {0.0f, 1.0f, -2.5f})
    for (const PhVector3f ahead :
         {PhVector3f(0.0f, 0.0f, 1.0f), PhVector3f(1.0f, 0.0f, 0.0f),
          PhVector3f(-0.8f, 0.0f, -0.6f)}) {
      Shot shot = this->shot();
      shot.sky.picture.picture = picture;
      shot.sky.color = {1.0f, 1.0f, 1.0f, 1.0f};
      shot.sky.isSeen = true;
      shot.sky.turned = turned;
      shot.camera.ahead = ahead;
      shot.camera.right = {ahead.z(), 0.0f, -ahead.x()};
      const Seen seen = this->seen(shot, 16);
      for (const float x : {0.2f, 0.6f}) {
        // environment.hlsli's.
        PhVector3f way(Eigen::Vector3f(
            ahead.toEigen() + shot.camera.right.toEigen() * (x - 0.5f) +
            Eigen::Vector3f(0.0f, 0.3f, 0.0f)));
        const float s = std::sin(turned), c = std::cos(turned);
        way = {c * way.x() + s * way.z(), way.y(), -s * way.x() + c * way.z()};
        float u = 0.5f + std::atan2(-way.x(), -way.z()) / (2.0f * kPi);
        const float part = std::floor((u - std::floor(u)) * 8.0f);
        const float edge = (u - std::floor(u)) * 8.0f - part;
        if (edge < 0.15f || edge > 0.85f)
          continue;
        const Rgba at = seen.at(x, 0.2f);
        EXPECT_NEAR(at[0], std::pow(part * 32.0f / 255.0f, 2.2f), 0.02f)
            << turned << ", " << x;
        EXPECT_LT(at[2], 0.05f);
        EXPECT_GT(seen.at(x, 0.9f)[2], 0.9f);
      }
    }
}

// ── Surfaces ─────────────────────────────────────────────────────────────────

TEST_F(PhantomCyclesTest, APictureLiesAsInTheEngine) {
  Shot shot = this->shot();
  Surface surface;
  surface.kind = Surface::Kind::Glowing;
  surface.emission = {1.0f, 1.0f, 1.0f, 1.0f};
  surface.map(PhPbrMap::EmissionColor) = map({{{255, 0, 0, 255},
                                               {0, 255, 0, 255},
                                               {0, 0, 255, 255},
                                               {128, 128, 128, 255}}});
  put(shot, pane(4.0f), surface);
  Seen seen = this->seen(shot, 16);
  EXPECT_NEAR(seen.at(0.25f, 0.25f)[0], 1.0f, 0.01f);
  EXPECT_NEAR(seen.at(0.75f, 0.25f)[1], 1.0f, 0.01f);
  EXPECT_NEAR(seen.at(0.25f, 0.75f)[2], 1.0f, 0.01f);
  EXPECT_NEAR(seen.at(0.75f, 0.75f)[0], std::pow(128.0f / 255.0f, 2.2f), 0.01f);
  // Turned, twice as often, and moved.
  PhUvPlacement &lies = shot.surfaces[0].map(PhPbrMap::EmissionColor).lies;
  lies = {{2.0f, 2.0f}, {0.1f, 0.3f}, 30.0f, 0};
  seen = this->seen(shot, 16);
  const std::array<Rgba, 4> colors = {
      {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {0.22f, 0.22f, 0.22f, 1}}};
  int tried = 0;
  for (float y = 0.06f; y < 1.0f; y += 0.11f)
    for (float x = 0.06f; x < 1.0f; x += 0.11f) {
      const PhVector2f uv = lies.at({x, y});
      const float u = (uv.x() - std::floor(uv.x())) * 2.0f;
      const float v = (uv.y() - std::floor(uv.y())) * 2.0f;
      const auto isIn = [](float value) {
        const float part = value - std::floor(value);
        return part > 0.2f && part < 0.8f;
      };
      if (!isIn(u) || !isIn(v))
        continue;
      ++tried;
      const Rgba &expected = colors[size_t(int(v) * 2 + int(u))];
      for (size_t k = 0; k < 3; ++k)
        EXPECT_NEAR(seen.at(x, y)[k], expected[k], 0.03f) << x << ", " << y;
    }
  EXPECT_GT(tried, 10);
}

TEST_F(PhantomCyclesTest, ANormalMapLeansTheSameWay) {
  // To the picture's right, and up.
  for (const bool isUp : {false, true})
    for (const float turned : {0.0f, 90.0f}) {
      SCOPED_TRACE(std::to_string(isUp) + ", " + std::to_string(turned));
      Shot shot = this->shot();
      Surface surface = chalk();
      const std::array<uint8_t, 4> lean = {uint8_t(isUp ? 128 : 218),
                                           uint8_t(isUp ? 218 : 128), 218, 255};
      surface.map(PhPbrMap::Normal) = map({{lean, lean, lean, lean}});
      surface.map(PhPbrMap::Normal).lies.rotation = turned;
      put(shot, pane(8.0f), surface);
      auto &light = shine(shot, PhLightKind::Directional);
      const auto from = [&](const PhVector3f &way) {
        light.direction =
            PhVector3f(Eigen::Vector3f(-way.toEigen().normalized()));
        return seen(shot, 16).at(0.5f, 0.5f)[0];
      };
      // Which way the picture's right and up are on the surface.
      const PhUvPlacement &lies = shot.surfaces[0].map(PhPbrMap::Normal).lies;
      const auto axes = lies.axes();
      // u = axes * (x, -y): right is along its rise.
      const Eigen::Vector3f right(axes[0], -axes[1], 0.0f);
      const Eigen::Vector3f up(-axes[2], axes[3], 0.0f);
      const Eigen::Vector3f leans = isUp ? up : right;
      const Eigen::Vector3f front(0.0f, 0.0f, -1.0f);
      EXPECT_NEAR(from(PhVector3f(Eigen::Vector3f(front + leans))), 1.0f / kPi,
                  0.02f);
      EXPECT_NEAR(from(PhVector3f(Eigen::Vector3f(front - leans))), 0.0f,
                  0.02f);
    }
}

TEST_F(PhantomCyclesTest, ColoursOfCornersAndPlacesAreTaken) {
  Shot shot = this->shot();
  Shot::Thing &thing =
      put(shot, pane(1.0f, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}),
          chalk(), {-1.0f, 0.0f, 0.0f});
  Shot::Place other = thing.places[0];
  other.toWorld(0, 3) = 1.0f;
  other.color = {0.5f, 0.5f, 0.5f, 1.0f};
  thing.places.push_back(other);
  shine(shot, PhLightKind::Directional).intensity = kPi;
  const Seen seen = this->seen(shot);
  const Rgba red = seen.at(0.15f, 0.5f), green = seen.at(0.85f, 0.5f);
  EXPECT_NEAR(red[0], 0.9f, 0.05f);
  EXPECT_NEAR(red[1], 0.1f, 0.05f);
  EXPECT_NEAR(green[1], 0.45f, 0.05f);
  EXPECT_NEAR(seen.at(0.5f, 0.5f)[3], 0.0f, 0.001f);
}

TEST_F(PhantomCyclesTest, OpacityIsBlendedCutOrAdded) {
  Shot shot = this->shot();
  Surface back;
  back.kind = Surface::Kind::Glowing;
  back.emission = {0.0f, 1.0f, 0.0f, 1.0f};
  put(shot, pane(8.0f), back, {0.0f, 0.0f, 1.0f});
  Surface front;
  front.kind = Surface::Kind::Glowing;
  front.emission = {1.0f, 0.0f, 0.0f, 1.0f};
  front.baseColor.a = 0.25f;
  put(shot, pane(8.0f), front);
  const auto middle = [&] { return seen(shot, 256).at(0.5f, 0.5f); };
  Surface &surface = shot.surfaces[1];
  EXPECT_NEAR(middle()[0], 1.0f, 0.001f); // opaque, whatever its alpha
  surface.isBlended = true;
  EXPECT_NEAR(middle()[0], 0.25f, 0.03f);
  EXPECT_NEAR(middle()[1], 0.75f, 0.03f);
  surface.isBlended = false;
  surface.alphaCutoff = 0.5f;
  EXPECT_NEAR(middle()[0], 0.0f, 0.001f);
  surface.alphaCutoff = 0.1f;
  EXPECT_NEAR(middle()[0], 1.0f, 0.001f);
  surface.alphaCutoff = 0.0f;
  surface.addsLight = true;
  EXPECT_NEAR(middle()[0], 0.25f, 0.03f);
  EXPECT_NEAR(middle()[1], 1.0f, 0.03f);
}

TEST_F(PhantomCyclesTest, ASingleSideIsNotSeenFromBehind) {
  Shot shot = this->shot();
  put(shot, pane(8.0f), chalk());
  shot.surfaces[0].isDoubleSided = false;
  shine(shot, PhLightKind::Directional);
  EXPECT_NEAR(seen(shot, 16).at(0.5f, 0.5f)[3], 1.0f, 0.001f);
  // Turned about the way up.
  shot.things[0].places[0].toWorld(0, 0) = -1.0f;
  shot.things[0].places[0].toWorld(2, 2) = -1.0f;
  EXPECT_NEAR(seen(shot, 16).at(0.5f, 0.5f)[3], 0.0f, 0.001f);
}

TEST_F(PhantomCyclesTest, AHoldoutCutsAHole) {
  Shot shot = this->shot();
  put(shot, pane(8.0f), chalk(), {0.0f, 0.0f, 1.0f});
  Surface holdout;
  holdout.kind = Surface::Kind::Holdout;
  put(shot, pane(1.0f), holdout);
  shine(shot, PhLightKind::Directional);
  const Seen seen = this->seen(shot, 16);
  EXPECT_NEAR(seen.at(0.5f, 0.5f)[3], 0.0f, 0.001f);
  EXPECT_NEAR(seen.at(0.1f, 0.5f)[3], 1.0f, 0.001f);
}

TEST_F(PhantomCyclesTest, OfAShadowCatcherOnlyShadowsAreSeen) {
  Shot shot = this->shot();
  Surface catcher;
  catcher.kind = Surface::Kind::ShadowCatcher;
  put(shot, pane(8.0f), catcher);
  // Not before it for the camera, only for the sun.
  put(shot, pane(1.0f), chalk(), {-2.0f, 0.0f, -1.0f});
  shine(shot, PhLightKind::Directional).direction = {0.8f, 0.0f, 0.6f};
  const Seen seen = this->seen(shot, 128);
  // At -2 + 4/3.
  EXPECT_GT(seen.at(0.335f, 0.5f)[3], 0.8f);
  EXPECT_LT(seen.at(0.335f, 0.5f)[0], 0.05f);
  EXPECT_LT(seen.at(0.8f, 0.5f)[3], 0.1f);
}

TEST_F(PhantomCyclesTest, WhatIsNotSeenStillThrowsItsShadow) {
  Shot shot = this->shot();
  put(shot, pane(8.0f), chalk());
  Surface black = chalk(); // else it lights the wall with what it gets of it
  black.baseColor = {0.0f, 0.0f, 0.0f, 1.0f};
  Shot::Thing &before = put(shot, pane(1.0f), black, {0.0f, 0.0f, -1.0f});
  before.isSeen = false;
  shine(shot, PhLightKind::Directional);
  EXPECT_NEAR(seen(shot, 16).at(0.5f, 0.5f)[0], 0.0f, 0.001f);
  before.castsShadows = false;
  EXPECT_NEAR(seen(shot, 64).at(0.5f, 0.5f)[0], 1.0f / kPi, 0.02f);
  before.castsShadows = true;
  shot.lights[0].castsShadows = false;
  EXPECT_NEAR(seen(shot, 64).at(0.5f, 0.5f)[0], 1.0f / kPi, 0.02f);
}

TEST_F(PhantomCyclesTest, GlassLetsALampThrough) {
  Shot shot = this->shot();
  Surface back = chalk();
  put(shot, pane(8.0f), back, {0.0f, 0.0f, 1.0f});
  Surface glass;
  glass.transmissionWeight = 1.0f;
  glass.transmissionColor = {1.0f, 0.5f, 0.25f, 1.0f};
  glass.specularRoughness = 0.0f;
  glass.isThin = true;
  // Between the lamp and the wall, beside what the camera looks at.
  put(shot, pane(1.0f), glass, {-2.0f, 0.0f, -1.0f});
  shine(shot, PhLightKind::Directional).direction = {0.7071f, 0.0f, 0.7071f};
  const Rgba at = seen(shot, 64).at(0.5f, 0.5f);
  const float all = 0.7071f / kPi;
  EXPECT_NEAR(at[0], all, 0.02f);
  EXPECT_NEAR(at[1], 0.5f * all, 0.02f);
  EXPECT_NEAR(at[2], 0.25f * all, 0.02f);
}

TEST_F(PhantomCyclesTest, DeepWaterHasItsColour) {
  Shot shot = this->shot();
  // Straight down at it.
  shot.camera.position = {0.0f, 4.0f, 0.0f};
  shot.camera.ahead = {0.0f, -1.0f, 0.0f};
  shot.camera.up = {0.0f, 0.0f, 1.0f};
  Surface water;
  water.isWater = true;
  water.transmissionWeight = 1.0f;
  water.specularIor = 1.33f;
  water.specularRoughness = 0.0f;
  water.waterColor = {0.1f, 0.3f, 0.4f, 1.0f};
  water.transmissionDepth = 2.0f;
  Shot::Thing &thing = put(shot, ground(50.0f), water);
  thing.castsShadows = false;
  shine(shot, PhLightKind::Directional).intensity = kPi;
  shot.lights[0].light.direction = {0.0f, -1.0f, 0.0f};
  const Rgba deep = seen(shot, 128).at(0.3f, 0.3f);
  EXPECT_NEAR(deep[0], 0.1f, 0.02f);
  EXPECT_NEAR(deep[1], 0.3f, 0.03f);
  EXPECT_NEAR(deep[2], 0.4f, 0.03f);
  // On white ground a metre down: as much as is left each way, and its own.
  put(shot, ground(50.0f), chalk(), {0.0f, -1.0f, 0.0f});
  const Rgba shallow = seen(shot, 128).at(0.3f, 0.3f);
  EXPECT_GT(shallow[2], deep[2] + 0.1f);
  EXPECT_GT(shallow[2], shallow[0] * 2.0f);
}

TEST_F(PhantomCyclesTest, WavesTooSmallForTheMeshAreSeen) {
  Shot shot = this->shot();
  shot.camera.position = {0.0f, 4.0f, 0.0f};
  shot.camera.ahead = {0.0f, -1.0f, 0.0f};
  shot.camera.up = {0.0f, 0.0f, 1.0f};
  Surface water;
  water.isWater = true;
  water.transmissionWeight = 1.0f;
  water.specularIor = 1.33f;
  water.specularRoughness = 0.2f;
  water.transmissionDepth = 2.0f;
  // As steep as that in the middle, and the other way elsewhere.
  const auto steep = [&](float x, float z) {
    auto picture = std::make_shared<Shot::Picture>();
    picture->width = 2;
    picture->height = 1;
    picture->isLight = true;
    const std::array<uint16_t, 8> halves{
        phFloatToHalf(-x), phFloatToHalf(-z), 0, 0,
        phFloatToHalf(x),  phFloatToHalf(z),  0, 0};
    picture->pixels.resize(sizeof(halves));
    std::memcpy(picture->pixels.data(), halves.data(), sizeof(halves));
    Shot::Map map;
    map.picture = picture;
    map.lies.offset = {0.25f, 0.0f};
    return map;
  };
  put(shot, ground(50.0f), water);
  // It glints up at the camera where the water goes down towards it.
  shine(shot, PhLightKind::Directional).intensity = 1.0f;
  shot.lights[0].light.direction = {-0.8f, -0.6f, 0.0f};
  const float still = seen(shot, 64).at(0.5f, 0.5f)[1];
  shot.surfaces[0].slopes = {steep(-0.3f, 0.1f), steep(-0.2f, -0.1f)};
  const float towards = seen(shot, 64).at(0.5f, 0.5f)[1];
  shot.surfaces[0].slopes = {steep(0.5f, 0.0f)};
  const float away = seen(shot, 64).at(0.5f, 0.5f)[1];
  EXPECT_GT(towards, 0.05f);
  EXPECT_LT(still, 0.2f * towards);
  EXPECT_LT(away, 0.1f * towards);
}

// ── Fur, smoke ───────────────────────────────────────────────────────────────

TEST_F(PhantomCyclesTest, FurHasItsColoursAndItsWidth) {
  Shot shot = this->shot();
  Shot::Strands strands;
  strands.pointsOfEach = 4;
  strands.look.rootColor = strands.look.tipColor = {0.9f, 0.3f, 0.3f, 1.0f};
  for (int i = 0; i < 2000; ++i) {
    const float x = -1.0f + 2.0f * float(i) / 1999.0f;
    for (int k = 0; k < 4; ++k)
      strands.points.emplace_back(x, -1.0f + 2.0f * float(k) / 3.0f,
                                  0.05f * float(i % 7), 0.01f);
    strands.colors.emplace_back(1.0f, 1.0f, 1.0f);
  }
  shot.strands.push_back(strands);
  shot.sky.color = {1.0f, 1.0f, 1.0f, 1.0f};
  const Seen seen = this->seen(shot, 128);
  const Rgba middle = seen.at(0.5f, 0.5f);
  EXPECT_NEAR(middle[3], 1.0f, 0.02f);
  EXPECT_GT(middle[0], 0.3f);
  EXPECT_LT(middle[1], 0.5f * middle[0]);
  EXPECT_NEAR(seen.at(0.1f, 0.5f)[3], 0.0f, 0.001f);
}

TEST_F(PhantomCyclesTest, SmokeHidesByTheMetreAndLiesInItsBox) {
  Shot shot = this->shot();
  Surface back;
  back.kind = Surface::Kind::Glowing;
  back.emission = {1.0f, 1.0f, 1.0f, 1.0f};
  put(shot, pane(20.0f), back, {0.0f, 0.0f, 3.0f});
  Shot::Smoke smoke;
  smoke.cells = {8, 4, 6};
  smoke.size = {2.0f, 1.0f, 1.5f};
  smoke.look.opacity = 1.0f;
  // Black, and only in the half to the right.
  for (uint32_t z = 0; z < 6; ++z)
    for (uint32_t y = 0; y < 4; ++y)
      for (uint32_t x = 0; x < 8; ++x)
        smoke.smoke.push_back({0.0f, 0.0f, 0.0f, x < 4 ? 0.0f : 1.0f});
  shot.smokes.push_back(smoke);
  const Seen seen = this->seen(shot, 256);
  EXPECT_NEAR(seen.at(0.35f, 0.5f)[0], 1.0f, 0.02f);
  EXPECT_NEAR(seen.at(0.64f, 0.5f)[0], std::exp(-1.5f), 0.05f);
  EXPECT_NEAR(seen.at(0.64f, 0.1f)[0], 1.0f, 0.02f);
  // A box twice as large hides as much.
  for (int i = 0; i < 3; ++i)
    shot.smokes[0].toWorld(i, i) = 2.0f;
  EXPECT_NEAR(this->seen(shot, 256).at(0.7f, 0.5f)[0], std::exp(-1.5f), 0.06f);
}

TEST_F(PhantomCyclesTest, AFlameGlows) {
  Shot shot = this->shot();
  Shot::Smoke smoke;
  smoke.cells = {4, 4, 4};
  smoke.size = {1.0f, 1.0f, 1.0f};
  smoke.look.flame = 2.0f;
  smoke.look.flameColors =
      PhGradient({{0.0f, PhColor(1.0f, 0.5f, 0.0f, 1.0f)},
                  {1.0f, PhColor(1.0f, 0.5f, 0.0f, 1.0f)}});
  smoke.smoke.assign(64, {0.0f, 0.0f, 0.0f, 0.0f});
  smoke.heat.assign(64, 1.0f);
  shot.smokes.push_back(smoke);
  const Rgba middle = seen(shot, 256).at(0.5f, 0.5f);
  EXPECT_NEAR(middle[0], 2.0f, 0.15f);
  EXPECT_NEAR(middle[1], 2.0f * std::pow(0.5f, 2.2f), 0.06f);
}

// ── The camera ───────────────────────────────────────────────────────────────

TEST_F(PhantomCyclesTest, TheWindowMayBeToOneSideOrStraight) {
  Shot shot = this->shot();
  Surface surface;
  surface.kind = Surface::Kind::Glowing;
  surface.emission = {1.0f, 1.0f, 1.0f, 1.0f};
  put(shot, pane(0.5f), surface, {1.0f, 1.0f, 0.0f});
  shot.width = 2 * kSize;
  // From 0 to 4 across and from -1 to 1.5 up, four metres on.
  shot.camera.left = 0.0f;
  shot.camera.rightSide = 1.0f;
  shot.camera.bottom = -0.25f;
  shot.camera.top = 0.375f;
  Seen seen = this->seen(shot, 16);
  EXPECT_NEAR(seen.at(0.25f, 0.2f)[3], 1.0f, 0.001f);
  EXPECT_NEAR(seen.at(0.4f, 0.2f)[3], 0.0f, 0.001f);
  EXPECT_NEAR(seen.at(0.25f, 0.6f)[3], 0.0f, 0.001f);
  // The same of a picture that shows metres.
  shot.camera.isOrthographic = true;
  shot.camera.left = 0.0f;
  shot.camera.rightSide = 4.0f;
  shot.camera.bottom = -1.0f;
  shot.camera.top = 1.5f;
  seen = this->seen(shot, 16);
  EXPECT_NEAR(seen.at(0.25f, 0.2f)[3], 1.0f, 0.001f);
  EXPECT_NEAR(seen.at(0.4f, 0.2f)[3], 0.0f, 0.001f);
}

TEST_F(PhantomCyclesTest, WhatIsNotInFocusIsBlurred) {
  Shot shot = this->shot();
  Surface surface;
  surface.kind = Surface::Kind::Glowing;
  surface.emission = {1.0f, 1.0f, 1.0f, 1.0f};
  put(shot, pane(1.0f), surface);
  shot.camera.apertureRadius = 0.3f;
  shot.camera.focus = 4.0f;
  // Just beyond its edge.
  EXPECT_LT(seen(shot, 64).at(0.66f, 0.5f)[3], 0.05f);
  shot.camera.focus = 2.0f;
  EXPECT_GT(seen(shot, 64).at(0.66f, 0.5f)[3], 0.1f);
  // Of an anamorphic lens higher than it is wide.
  shot.camera.bokehAspect = 0.3f;
  const Seen seen = this->seen(shot, 256);
  EXPECT_GT(seen.at(0.5f, 0.34f)[3], seen.at(0.34f, 0.5f)[3] + 0.05f);
}

// ── The rest ─────────────────────────────────────────────────────────────────

TEST_F(PhantomCyclesTest, NoiseIsSmoothedAwayAndAnotherEachTime) {
  Shot shot = this->shot();
  put(shot, pane(8.0f), chalk());
  auto &light = shine(shot, PhLightKind::Rectangle);
  light.intensity = 10.0f;
  light.halfAcross = {1.0f, 0.0f, 0.0f};
  light.halfUp = {0.0f, 1.0f, 0.0f};
  put(shot, pane(0.5f), chalk(), {0.3f, 0.3f, -0.5f});
  const Seen clean = seen(shot, 2048);
  const auto wrong = [&](const Seen &seen) {
    float sum = 0.0f;
    for (size_t i = 0; i < clean.picture.pixels.size(); ++i)
      sum += std::abs(seen.picture.pixels[i] - clean.picture.pixels[i]);
    return sum;
  };
  const Seen raw = seen(shot, 4);
  _denoise = true;
  EXPECT_LT(wrong(seen(shot, 4)), 0.5f * wrong(raw));
  _denoise = false;
  // The same again is the same, but for the order a GPU adds up in, and with
  // another seed it is not.
  const auto off = [&](const Seen &seen) {
    float most = 0.0f;
    for (size_t i = 0; i < raw.picture.pixels.size(); ++i)
      most = std::max(most,
                      std::abs(seen.picture.pixels[i] - raw.picture.pixels[i]));
    return most;
  };
  EXPECT_LT(off(seen(shot, 4)), 1e-5f);
  _seed = 1;
  EXPECT_GT(off(seen(shot, 4)), 1e-2f);
}

TEST_F(PhantomCyclesTest, AProjectorIsLeftOutByName) {
  Shot shot = this->shot();
  put(shot, pane(8.0f), chalk());
  shine(shot, PhLightKind::Projector);
  EXPECT_EQ(seen(shot, 1).leftOut,
            (std::map<std::string, int>{{"projector", 1}}));
}

TEST_F(PhantomCyclesTest, AskedToStopItDoes) {
  Shot shot = this->shot();
  put(shot, pane(8.0f), chalk());
  std::stop_source source;
  source.request_stop();
  PhShotPicture picture;
  std::map<std::string, int> leftOut;
  std::string error;
  EXPECT_FALSE(
      _renderer->render(shot, {}, picture, leftOut, error, source.get_token()));
  EXPECT_FALSE(error.empty());
}

TEST(PhantomCyclesProviderTest, WithoutItsKernelsItSaysSo) {
  std::string error;
  EXPECT_EQ(PhCyclesProvider("/nowhere", true).create(error), nullptr);
  EXPECT_NE(error.find("/nowhere"), std::string::npos);
}
