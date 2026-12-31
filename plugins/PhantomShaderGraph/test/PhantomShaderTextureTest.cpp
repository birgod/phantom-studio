#include <core/PhMeshModify.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include "PhShaderCodeNode.hpp"
#include "PhShaderInputNodes.hpp"
#include "PhShaderSceneTesting.hpp"
#include "PhShaderSurfaceNode.hpp"
#include "PhShaderTextureKindNodes.hpp"
#include "PhShaderTextureNodes.hpp"

#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// What a graph makes of a texture besides showing it: a level of it, what it
// has in a direction, one picture of a sheet of them, a depth.
namespace {

using Paint = std::function<PhColor(int x, int y)>;

std::shared_ptr<PhImageTextureResource>
painted(int width, int height, const Paint &paint, bool mipmaps = false) {
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x)
      image->setPixel(x, y, paint(x, y));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setMipmaps(mipmaps);
  texture->setImage(image);
  texture->prepareGpuResources();
  return texture;
}

// Told apart by its number.
PhColor numbered(int i) {
  return {0.2f + 0.2f * float(i % 4), 0.2f + 0.3f * float(i / 4 % 3), 0.5f,
          1.0f};
}

class PhShaderTextureRender : public PhShaderSceneTest {
protected:
  PhNode3d *floor = nullptr;

  void SetUp() override {
    PhShaderSceneTest::SetUp();
    if (!_engineReady)
      return;
    floor = show(resource(PhPrimitiveMesh3d::makePlaneGeometry(4.0f, 4.0f)),
                 material);
    floor->transform().setPosition({0.0f, 0.3f, 0.0f});
  }

  // What an unlit surface is that shows an output, in the middle of the view.
  PhColor seen(Drawing &drawing, PhGraphNode *node, const char *output) {
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
    drawing.wire(node, output, surface, "baseColor");
    compile(drawing);
    return middle();
  }
  PhColor middle() {
    const PhImage drawn = picture();
    return drawn.isValid() ? drawn.getPixel(kSize / 2, kSize / 2) : PhColor();
  }
};

void expectNear(const PhColor &seen, const PhColor &wanted,
                const std::string &what, float off = 0.012f) {
  EXPECT_NEAR(seen.r, wanted.r, off) << what;
  EXPECT_NEAR(seen.g, wanted.g, off) << what;
  EXPECT_NEAR(seen.b, wanted.b, off) << what;
}

PhColor mixed(const PhColor &a, const PhColor &b) {
  // The textures are mixed as they are stored.
  return {(a.r + b.r) / 2.0f, (a.g + b.g) / 2.0f, (a.b + b.b) / 2.0f, 1.0f};
}

} // namespace

// ── Levels ───────────────────────────────────────────────────────────────────

TEST_F(PhShaderTextureRender, ReadsTheLevelItIsTold) {
  const auto stripes = [](int x, int) {
    return x % 2 ? PhColor(1.0f, 1.0f, 1.0f, 1.0f)
                 : PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  };
  auto texture = painted(64, 64, stripes);
  EXPECT_EQ(texture->gpuTexture()->mipLevels(), 1u);
  Drawing drawing;
  auto *node = drawing.add<PhShaderTextureNode>();
  auto *uv = drawing.add<PhShaderVector2Node>();
  uv->setValue({0.5f / 64.0f, 0.5f});
  auto *level = drawing.add<PhShaderFloatNode>();
  level->setParameter("level");
  level->setValue(3.0f);
  drawing.wire(uv, "out", node, "uv");
  drawing.wire(level, "out", node, "level");
  material->setTexture("texture", texture);
  expectNear(seen(drawing, node, "color"), PhColor(0.0f, 0.0f, 0.0f, 1.0f),
             "no others");

  // Asked for once it is drawn already.
  texture->setMipmaps(true);
  EXPECT_EQ(texture->gpuTexture()->mipLevels(), 7u);
  expectNear(middle(), PhColor(0.5f, 0.5f, 0.5f, 1.0f), "a third");
  material->setValue("level", PhVariant(0.0));
  expectNear(middle(), PhColor(0.0f, 0.0f, 0.0f, 1.0f), "itself");
  texture->setMipmaps(false);
  EXPECT_EQ(texture->gpuTexture()->mipLevels(), 1u);
}

// Fine stripes over the whole floor: grey where it is read softer.
TEST_F(PhShaderTextureRender, IsAsSoftAsItsBiasHasIt) {
  auto texture = painted(
      64, 64,
      [](int x, int) {
        return x / 8 % 2 ? PhColor(1.0f, 1.0f, 1.0f, 1.0f)
                         : PhColor(0.0f, 0.0f, 0.0f, 1.0f);
      },
      true);
  material->setTexture("texture", texture);
  const auto range = [&](float bias) {
    Drawing drawing;
    auto *node = drawing.add<PhShaderTextureNode>();
    node->setBias(bias);
    seen(drawing, node, "color");
    const PhImage drawn = picture();
    float low = 1.0f;
    float high = 0.0f;
    for (int x = kSize / 3; x < kSize * 2 / 3; ++x) {
      const float value = drawn.getPixel(x, kSize / 2).g;
      low = std::min(low, value);
      high = std::max(high, value);
    }
    return high - low;
  };
  EXPECT_GT(range(0.0f), 0.9f);
  EXPECT_LT(range(8.0f), 0.05f);
}

// ── Sheets ───────────────────────────────────────────────────────────────────

TEST_F(PhShaderTextureRender, AFlipbookShowsOneOfThem) {
  // Four across and two down, 8 texels each.
  material->setTexture("texture", painted(32, 16, [](int x, int y) {
                         return numbered(x / 8 + y / 8 * 4);
                       }));
  Drawing drawing;
  auto *node = drawing.add<PhShaderFlipbookNode>();
  node->setColumns(4);
  node->setRows(2);
  auto *frame = drawing.add<PhShaderFloatNode>();
  frame->setParameter("frame");
  auto *uv = drawing.add<PhShaderVector2Node>();
  // At its edge: none of the one beside it.
  uv->setValue({0.999f, 0.001f});
  drawing.wire(uv, "out", node, "uv");
  drawing.wire(frame, "out", node, "frame");
  seen(drawing, node, "color");
  const std::pair<double, int> frames[] = {{0.0, 0},  {1.9, 1},  {3.0, 3},
                                           {4.0, 4},  {7.0, 7},  {8.0, 0},
                                           {-1.0, 7}, {21.5, 5}, {1003.0, 3}};
  for (const auto &[at, which] : frames) {
    material->setValue("frame", PhVariant(at));
    expectNear(middle(), numbered(which), std::to_string(at));
  }

  node->setBlended(true);
  node->setCount(6);
  compile(drawing);
  material->setValue("frame", PhVariant(2.5));
  expectNear(middle(), mixed(numbered(2), numbered(3)), "between");
  material->setValue("frame", PhVariant(5.5));
  expectNear(middle(), mixed(numbered(5), numbered(0)), "round");
}

TEST_F(PhShaderTextureRender, AVolumeIsReadBetweenItsSlices) {
  // Two by two, each darker at its lower half.
  material->setTexture("texture", painted(16, 16, [](int x, int y) {
                         PhColor color = numbered(x / 8 + y / 8 * 2);
                         color.b = y % 8 < 4 ? 1.0f : 0.0f;
                         return color;
                       }));
  Drawing drawing;
  auto *node = drawing.add<PhShaderVolumeNode>();
  node->setColumns(2);
  node->setRows(2);
  auto *place = drawing.add<PhShaderVector3Node>();
  place->setParameter("place");
  drawing.wire(place, "out", node, "position");
  seen(drawing, node, "color");
  const auto at = [&](float x, float y, float z) {
    material->setValue(
        "place", PhVariant(std::make_shared<std::vector<PhVariant>>(
                     std::vector<PhVariant>{double(x), double(y), double(z)})));
    return middle();
  };
  const auto slice = [](int i, float up) {
    PhColor color = numbered(i);
    color.b = up;
    return color;
  };
  expectNear(at(0.5f, 0.75f, 0.125f), slice(0, 1.0f), "first, above");
  expectNear(at(0.5f, 0.25f, 0.375f), slice(1, 0.0f), "second, below");
  expectNear(at(0.5f, 0.75f, 0.875f), slice(3, 1.0f), "last");
  expectNear(at(0.5f, 0.75f, 0.5f), mixed(slice(1, 1.0f), slice(2, 1.0f)),
             "between");
  expectNear(at(2.5f, 0.75f, 1.0f), mixed(slice(3, 1.0f), slice(0, 1.0f)),
             "round");
  node->setRepeats(false);
  compile(drawing);
  expectNear(at(2.5f, 3.0f, 1.0f), slice(3, 1.0f), "past the end");
  expectNear(at(0.5f, 3.0f, -4.0f), slice(0, 1.0f), "before the first");
}

// ── All around, and on every side ────────────────────────────────────────────

TEST_F(PhShaderTextureRender, APanoramaIsReadByADirection) {
  Drawing drawing;
  auto *node = drawing.add<PhShaderPanoramaNode>();
  auto *way = drawing.add<PhShaderVector3Node>();
  way->setParameter("way");
  way->setValue({0.0f, 0.0f, 1.0f});
  drawing.wire(way, "out", node, "direction");
  const auto towards = [&](float x, float y, float z) {
    material->setValue(
        "way", PhVariant(std::make_shared<std::vector<PhVariant>>(
                   std::vector<PhVariant>{double(x), double(y), double(z)})));
    return middle();
  };
  // Eight sectors round, two rows: the middle looks along -z, as an
  // environment's does.
  material->setTexture("texture", painted(64, 32, [](int x, int y) {
                         return numbered((x + 4) / 8 % 8 + (y < 16 ? 0 : 4));
                       }));
  seen(drawing, node, "color");
  expectNear(towards(0.0f, 0.2f, -1.0f), numbered(4), "ahead");
  expectNear(towards(-1.0f, 0.2f, 0.0f), numbered(6), "right of that");
  expectNear(towards(1.0f, 0.2f, 0.0f), numbered(2), "left of that");
  expectNear(towards(0.0f, -0.5f, -1.0f), numbered(8), "below");
  // Nothing of one pole is in the other, though the picture is repeated.
  material->setTexture("texture", painted(64, 32, [](int, int y) {
                         return numbered(y < 16 ? 0 : 11);
                       }));
  expectNear(towards(0.0f, 1.0f, 0.0f), numbered(0), "straight up");
  expectNear(towards(0.0f, -1.0f, 0.0f), numbered(11), "straight down");

  // The six sides, in four columns and three rows.
  material->setTexture("texture", painted(64, 48, [](int x, int y) {
                         return numbered(x / 16 + y / 16 * 4);
                       }));
  node->setLayout(PhShaderPanoramaNode::Layout::CubemapCross);
  compile(drawing);
  const std::pair<PhVector3f, int> sides[] = {
      {{0.0f, 1.0f, 0.0f}, 1},  {{-1.0f, 0.0f, 0.0f}, 4},
      {{0.0f, 0.0f, 1.0f}, 5},  {{1.0f, 0.0f, 0.0f}, 6},
      {{0.0f, 0.0f, -1.0f}, 7}, {{0.0f, -1.0f, 0.0f}, 9}};
  for (const auto &[to, side] : sides)
    expectNear(towards(to.x(), to.y(), to.z()), numbered(side),
               "side " + std::to_string(side));
}

// With no direction it is what is mirrored; and where the picture begins again
// there is no line of its smallest copy.
TEST_F(PhShaderTextureRender, APanoramaHasNoSeam) {
  floor->setActive(false);
  auto *ball = show(
      resource(PhPrimitiveMesh3d::makeSphereGeometry(1.5f, 64, 48)), material);
  ball->transform().setPosition({0.0f, 0.5f, 0.0f});
  // Bright at the seam, and dark on the whole.
  material->setTexture("texture",
                       painted(
                           256, 128,
                           [](int x, int) {
                             return std::abs(x - 128) > 64
                                        ? PhColor(1.0f, 1.0f, 1.0f, 1.0f)
                                        : PhColor(0.0f, 0.0f, 0.0f, 1.0f);
                           },
                           true));
  Drawing drawing;
  auto *node = drawing.add<PhShaderPanoramaNode>();
  auto *place = drawing.add<PhShaderGeometryNode>();
  drawing.wire(place, "normal", node, "direction");
  // The seam is towards +z, which is behind it.
  scene.runtimeCamera()->node()->transform().setPosition({0.0f, 0.5f, 5.0f});
  scene.runtimeCamera()->node()->transform().lookAt(
      PhVector3f(0.0f, 0.5f, 0.0f));
  seen(drawing, node, "color");
  const PhImage drawn = picture();
  ASSERT_TRUE(drawn.isValid());
  for (int x = kSize * 2 / 5; x < kSize * 3 / 5; ++x)
    EXPECT_GT(drawn.getPixel(x, kSize / 2).g, 0.98f) << x;
}

// As the primitives are wrapped: upright, and not mirrored.
TEST_F(PhShaderTextureRender, TriplanarLiesOnEachSideAsAQuadsOwnMapDoes) {
  const auto texture = painted(8, 8, [](int x, int y) {
    return PhColor(float(x) / 7.0f, float(y) / 7.0f, 0.5f, 1.0f);
  });
  material->setTexture("texture", texture);
  floor->setActive(false);
  // Its corner at the origin, so that the map of one unit begins with it.
  const auto quad = PhMeshModify::move(
      PhPrimitiveMesh3d::makeQuadGeometry(1.0f, 1.0f),
      [](const PhVector3f &p) { return p + PhVector3f(0.5f, 0.5f, 0.0f); });
  show(resource(quad), material);
  auto *eye = scene.runtimeCamera()->node();
  eye->transform().setPosition({0.5f, 0.5f, 1.6f});
  eye->transform().lookAt(PhVector3f(0.5f, 0.5f, 0.0f));
  Drawing plain;
  seen(plain, plain.add<PhShaderTextureNode>(), "color");
  const PhImage own = picture();
  Drawing drawing;
  seen(drawing, drawing.add<PhShaderTriplanarNode>(), "color");
  const PhImage sides = picture();
  EXPECT_GT(own.getPixel(kSize / 3, kSize / 3).a, 0.0f);
  EXPECT_LT(between(own, sides, 6).far, 40);
}

// ── Depth ────────────────────────────────────────────────────────────────────

// All of it at its lowest is a floor that much lower.
TEST_F(PhShaderTextureRender, ParallaxIsSeenAsDeepAsItIs) {
  constexpr float kDepth = 0.3f;
  material->setTexture("height", painted(4, 4, [](int, int) {
                         return PhColor(0.0f, 0.0f, 0.0f, 1.0f);
                       }));
  material->setTexture("texture", painted(64, 64, [](int x, int y) {
                         return numbered(x / 8 % 4 + y / 8 % 3 * 4);
                       }));
  Drawing plain;
  floor->transform().setPosition({0.0f, 0.3f - kDepth + 0.01f, 0.0f});
  // Above the scene's own floor, which is at 0.
  seen(plain, plain.add<PhShaderTextureNode>(), "color");
  const PhImage lower = picture();
  floor->transform().setPosition({0.0f, 0.3f + 0.01f, 0.0f});
  const PhImage higher = picture();
  Drawing drawing;
  auto *deep = drawing.add<PhShaderParallaxNode>();
  deep->setDepth(kDepth);
  auto *node = drawing.add<PhShaderTextureNode>();
  drawing.wire(deep, "uv", node, "uv");
  seen(drawing, node, "color");
  const PhImage drawn = picture();
  const auto off = [](const PhImage &a, const PhImage &b) {
    int count = 0;
    for (int y = kSize * 2 / 5; y < kSize * 3 / 5; ++y)
      for (int x = kSize * 2 / 5; x < kSize * 3 / 5; ++x)
        count += std::abs(a.getPixel(x, y).r - b.getPixel(x, y).r) > 0.05f ||
                 std::abs(a.getPixel(x, y).g - b.getPixel(x, y).g) > 0.05f;
    return count;
  };
  EXPECT_GT(off(higher, lower), 300);
  EXPECT_LT(off(drawn, lower), 40);
}

// ── In code by hand ──────────────────────────────────────────────────────────

TEST(PhShaderCodeTexture, IsSetByItsNameAndHasNoPin) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *node = drawing.add<PhShaderCodeNode>();
  node->setCode("float3 main(float2 uv, Texture bricks) {\n"
                "  return bricks.Sample(uv).rgb; }");
  ASSERT_EQ(node->inputs().size(), 1u);
  EXPECT_EQ(node->inputs()[0]->name(), "uv");
  drawing.wire(node, "out", surface, "baseColor");
  const auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  ASSERT_EQ(source.program.textures.size(), 1u);
  EXPECT_EQ(source.program.textures[0].name, "bricks");
  node->setCode("Texture main(Texture bricks) { return bricks; }");
  EXPECT_EQ(written(drawing).issues.size(), 1u);
  node->setCode("void main(out Texture bricks) { }");
  EXPECT_EQ(written(drawing).issues.size(), 1u);
}

TEST_F(PhShaderTextureRender, CodeReadsATexture) {
  Drawing drawing;
  auto *node = drawing.add<PhShaderCodeNode>();
  // Its colour as it is, unless there is something wrong with the rest.
  node->setCode(
      "float3 look(Texture from, float2 uv) { return from.Sample(uv).rgb; }\n"
      "float3 main(Texture bricks, Texture none) {\n"
      "  if (!bricks.IsSet() || none.IsSet()) return 0.0;\n"
      "  if (any(bricks.Size() != float2(16.0, 8.0))) return 0.0;\n"
      "  if (abs(bricks.Data((float2)0.25, 0.0).b - 0.5) > 0.01) return 0.0;\n"
      "  if (any(abs(bricks.SampleLevel((float2)0.25, 0.0) -\n"
      "              bricks.SampleGrad((float2)0.25, 0.0, 0.0)) > 0.01))\n"
      "    return 0.0;\n"
      "  return look(bricks, (float2)0.25); }");
  material->setTexture("bricks",
                       painted(16, 8, [](int, int) { return numbered(6); }));
  expectNear(seen(drawing, node, "out"), numbered(6), "colour");
}
