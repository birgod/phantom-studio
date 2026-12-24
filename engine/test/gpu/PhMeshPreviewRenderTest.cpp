#include <PhEngine.hpp>
#include <codec/3d/Ph3dCodec.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <scene/3d/PhMaterial3dPreview.hpp>
#include <scene/3d/PhScene3dPreview.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// The mesh preview (thumbnails and the property panel's orbit) exists so a
// shape can be read at a glance, which takes shading contrast: a preview that
// saturates is a silhouette, and a duck stops looking like a duck. The neutral
// material it puts the mesh on is what buys that contrast, so the property
// belongs to the preview rather than to whatever the file's materials say.
namespace {

class PhMeshPreviewRender : public ::testing::Test {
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

bool PhMeshPreviewRender::_engineReady = false;

// Luminance of every pixel the mesh actually covers, sorted, so percentiles
// read directly. The background is cleared transparent, which is what tells
// the shape apart from what is behind it.
std::vector<float> sortedShapeLuminance(const PhImage &frame) {
  std::vector<float> values;
  for (int y = 0; y < frame.height(); ++y)
    for (int x = 0; x < frame.width(); ++x) {
      const PhColor c = frame.getPixel(x, y);
      if (c.a < 0.9f)
        continue;
      values.push_back(0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b);
    }
  std::sort(values.begin(), values.end());
  return values;
}

} // namespace

TEST_F(PhMeshPreviewRender, TheShapeIsShadedRatherThanSaturated) {
  PhScene3dPreview preview;
  ASSERT_TRUE(preview.openMesh(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeSphereGeometry())));

  auto frame = preview.render(128);
  ASSERT_NE(frame, nullptr);
  const auto lum = sortedShapeLuminance(*frame);
  ASSERT_GT(lum.size(), 500u) << "the sphere covered almost none of the frame";

  const float p10 = lum[lum.size() / 10];
  const float p50 = lum[lum.size() / 2];
  const float p90 = lum[lum.size() * 9 / 10];

  // The bulk of the surface sits where the tone curve still separates one
  // normal from the next. A white albedo under the default headlight put it at
  // 0.86 instead, which is why the duck thumbnail turned into a white blob.
  EXPECT_LT(p50, 0.80f) << "the shape sits at the top of the curve (p50=" << p50
                        << ")";
  // And the two sides of the sphere stay far enough apart to be seen as shape
  // rather than silhouette. ⚠️ Measured on the shading alone: the sphere's
  // own spread is about 0.21. A figure above that came from the dark rim FXAA
  // used to leave around a shape on a transparent background -- opaque, so
  // counted here, and well below anything the light makes.
  EXPECT_GT(p90 - p10, 0.18f)
      << "too little shading contrast (p10=" << p10 << " p90=" << p90 << ")";
}

namespace {

int coveredPixels(const PhImage &frame) {
  int covered = 0;
  for (int y = 0; y < frame.height(); ++y)
    for (int x = 0; x < frame.width(); ++x)
      covered += frame.getPixel(x, y).a > 0.9f;
  return covered;
}

bool samePicture(const PhImage &a, const PhImage &b) {
  return a.totalBytes() == b.totalBytes() &&
         std::equal(a.data(), a.data() + a.totalBytes(), b.data());
}

} // namespace

// Each shape a material can be shown on is drawn, and is a different shape:
// changing it swaps the geometry under the material rather than leaving the
// sphere.
TEST_F(PhMeshPreviewRender, AMaterialIsShownOnEveryShape) {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 0.0f, 0.0f));
  PhMaterial3dPreview preview;

  std::vector<int> coverage;
  for (auto shape :
       {PhMaterialPreviewShape::Sphere, PhMaterialPreviewShape::Box,
        PhMaterialPreviewShape::Plane, PhMaterialPreviewShape::Cylinder,
        PhMaterialPreviewShape::Torus, PhMaterialPreviewShape::Capsule}) {
    preview.setShape(shape);
    auto frame = preview.render(material, 128);
    ASSERT_NE(frame, nullptr) << static_cast<int>(shape);
    const int covered = coveredPixels(*frame);
    EXPECT_GT(covered, 128 * 128 / 8)
        << "shape " << static_cast<int>(shape) << " is barely in the frame";
    EXPECT_LT(covered, 128 * 128 * 9 / 10)
        << "shape " << static_cast<int>(shape) << " is cut off by the frame";
    coverage.push_back(covered);
  }
  std::sort(coverage.begin(), coverage.end());
  EXPECT_EQ(std::adjacent_find(coverage.begin(), coverage.end()),
            coverage.end())
      << "two shapes covered exactly the same pixels";
}

// The material preview turns as the model preview does, and comes back.
TEST_F(PhMeshPreviewRender, AMaterialPreviewTurnsAndResets) {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  PhMaterial3dPreview preview;
  preview.setShape(PhMaterialPreviewShape::Box);

  auto home = preview.render(material, 64);
  ASSERT_NE(home, nullptr);
  preview.rotate(0.8f, 2.0f); // past straight up
  auto turned = preview.render(material, 64);
  ASSERT_NE(turned, nullptr);
  EXPECT_FALSE(samePicture(*home, *turned));
  EXPECT_GT(coveredPixels(*turned), 64 * 64 / 8);

  preview.resetView();
  auto back = preview.render(material, 64);
  ASSERT_NE(back, nullptr);
  EXPECT_TRUE(samePicture(*home, *back));
}

namespace {

// A ball lit by next to nothing.
class DimBall : public PhSceneContainer3dResource {
  struct Codec : Ph3dCodecInterface {
    const char *name() const override { return "ball"; }
    const std::vector<std::string> &extensions() const override {
      static const std::vector<std::string> none;
      return none;
    }
    bool decode(const std::string & /*filepath*/, Ph3dDecodeResult &out,
                const Ph3dDecodeParams & /*params*/) const override {
      const auto ball = PhPrimitiveMesh3d::makeSphereGeometry();
      out.primitives.resize(1);
      Ph3dDecodeMesh &mesh = out.primitives[0].mesh;
      for (const PhMesh3d::Vertex &vertex : ball->vertices())
        mesh.vertices.push_back({vertex.position, vertex.normal,
                                 PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                                 vertex.texCoord});
      mesh.indices.resize(ball->indexData().size() / sizeof(uint32_t));
      std::memcpy(mesh.indices.data(), ball->indexData().data(),
                  mesh.indices.size() * sizeof(uint32_t));
      out.lights.resize(1);
      out.lights[0].kind = Ph3dDecodeLight::Kind::Directional;
      out.lights[0].intensity = 1e-4f;
      out.nodes.resize(2);
      out.nodes[0].name = "Ball";
      out.nodes[0].primitives = {0};
      out.nodes[1].name = "Lamp";
      out.nodes[1].light = 0;
      return true;
    }
  };
  mutable Codec _codec;

protected:
  Ph3dCodecInterface *codecFor(const std::string & /*path*/) const override {
    return &_codec;
  }
};

} // namespace

// A model is looked at in the preview's light, not in that of the stage it was
// made on.
TEST_F(PhMeshPreviewRender, AModelsOwnLightsLeaveItReadable) {
  DimBall model;
  ASSERT_TRUE(model.loadSource("a.ball"));
  PhScene3dPreview preview;
  ASSERT_TRUE(preview.openAnimation(
      model, std::make_shared<PhAnimationClipResource>()));
  const auto frame = preview.render(128);
  ASSERT_NE(frame, nullptr);
  const auto lum = sortedShapeLuminance(*frame);
  ASSERT_GT(lum.size(), 500u);
  EXPECT_GT(lum[lum.size() * 9 / 10], 0.3f);
}
