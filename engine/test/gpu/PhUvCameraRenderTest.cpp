#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhBloomComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include <scene/3d/components/PhUvCameraComponent3d.hpp>
#include <scene/PhSceneCapture.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A flat thing's picture by its texture coordinates is what a camera square on
// to it sees, so an ordinary one says what each light and material should look
// like laid out.
namespace {

constexpr int kSize = 128;

class PhUvCameraRender : public ::testing::Test {
protected:
  static bool _ready;
  static void SetUpTestSuite() { _ready = PhEngine::instance().initialize(); }
  static void TearDownTestSuite() {
    if (_ready)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_ready)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};

bool PhUvCameraRender::_ready = false;

using Pixel = std::array<int, 4>;

Pixel at(const PhImage &image, int x, int y) {
  const uint8_t *bytes =
      image.data() + (static_cast<size_t>(y) * image.width() + x) * 4;
  return {bytes[0], bytes[1], bytes[2], bytes[3]};
}

// The furthest any channel is from what `expected` says of the pixel.
int furthest(const PhImage &image, int size,
             const std::function<Pixel(int, int)> &expected) {
  if (!image.isValid() || image.width() != size || image.height() != size)
    return 256;
  int most = 0;
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x) {
      const Pixel is = at(image, x, y);
      const Pixel should = expected(x, y);
      for (size_t c = 0; c < 4; ++c)
        most = std::max(most, std::abs(is[c] - should[c]));
    }
  return most;
}

int difference(const PhImage &a, const PhImage &b) {
  if (!b.isValid())
    return 256;
  return furthest(a, b.width(), [&](int x, int y) { return at(b, x, y); });
}

std::shared_ptr<PhImageTextureResource>
textureOf(int size, const std::function<PhColor(int, int)> &shows) {
  auto image = std::make_shared<PhImage>(size, size, PhPixelFormat::RGBA8);
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x)
      image->setPixel(x, y, shows(x, y));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(image);
  texture->prepareGpuResources();
  return texture;
}

// No two of its rows or columns alike.
PhColor chequered(int x, int y) {
  return PhColor(static_cast<float>(x * 255 / kSize) / 255.0f,
                 static_cast<float>(y * 255 / kSize) / 255.0f,
                 (x / 8 + y / 8) % 2 ? 0.8f : 0.2f, 1.0f);
}

struct Stage {
  PhScene3d scene;
  PhNode3d *subject = nullptr;
  std::shared_ptr<PhUvCameraComponent3d> flat;
  std::shared_ptr<PhCameraComponent3d> ahead;
  std::vector<std::shared_ptr<void>> keep;

  Stage() {
    scene.setAmbientLight(PhColor(0.05f, 0.05f, 0.05f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    subject = add("Subject");
    // Both look from the same place, square on to a quad at the origin.
    auto *eye = add("Eye");
    eye->transform().setPosition({0.0f, 0.0f, 2.0f});
    eye->transform().setRotation(
        PhQuaternionf(PhVector3f(0.0f, 1.0f, 0.0f), std::numbers::pi_v<float>));
    flat = std::make_shared<PhUvCameraComponent3d>();
    flat->setResolution({kSize, kSize});
    flat->setBorder(0);
    flat->setSubject(PhRef<PhNode3d>(subject));
    eye->addComponent(flat);
    ahead = std::make_shared<PhCameraComponent3d>();
    ahead->setResolution({kSize, kSize});
    ahead->setOrthographic(-0.5f, 0.5f, -0.5f, 0.5f, 0.1f, 10.0f);
    ahead->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    auto *other = add("Ahead");
    other->transform() = eye->transform();
    other->addComponent(ahead);
  }

  PhNode3d *add(const std::string &name, PhNode3d *under = nullptr) {
    return (under ? under : scene.rootNode())
        ->addChild(std::make_unique<PhNode3d>(name));
  }

  static void shape(PhNode3d &node, std::shared_ptr<PhMesh3d> mesh,
                    std::shared_ptr<PhMaterial3dResource> material) {
    auto component = std::make_shared<PhMeshComponent3d>();
    component->setMesh(PhRef<PhMesh3dResource>(
        std::make_shared<PhMesh3dResource>(std::move(mesh))));
    node.addComponent(component);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials({std::move(material)});
    node.addComponent(renderer);
  }

  std::shared_ptr<PhLightComponent3d> light(PhLightComponent3d::LightType type,
                                            const PhVector3f &from,
                                            const PhColor &color,
                                            float intensity) {
    auto *node = add("Light");
    node->transform().setPosition(from);
    node->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(type);
    light->setColor(color);
    light->setIntensity(intensity);
    node->addComponent(light);
    return light;
  }

  template <typename Camera> PhImage draw(Camera &camera, int size = kSize) {
    PhScene3dRenderer renderer;
    renderer.setSize(size, size);
    renderer.setClearColor(scene.clearColor());
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(scene, camera) || !renderer.image())
      return {};
    const PhImage &drawn = *renderer.image();
    PhImage image(drawn.width(), drawn.height(), PhPixelFormat::RGBA8);
    std::memcpy(image.data(), drawn.data(),
                static_cast<size_t>(drawn.width()) * drawn.height() * 4);
    return image;
  }
};

// A square of the picture from `from` to `to` in texture coordinates, `turned`
// so that its triangles lie the other way round there.
std::shared_ptr<PhMesh3d> patch(float from, float to, bool turned = false) {
  const auto whole = PhPrimitiveMesh3d::makeQuadGeometry(1.0f, 1.0f);
  const PhMesh3d &quad = *whole;
  std::vector<PhMesh3d::Vertex> vertices(quad.vertexCount());
  std::memcpy(vertices.data(), quad.vertexData().data(),
              vertices.size() * sizeof(PhMesh3d::Vertex));
  for (auto &vertex : vertices) {
    const float u = turned ? 1.0f - vertex.texCoord.x() : vertex.texCoord.x();
    vertex.texCoord = {from + u * (to - from),
                       from + vertex.texCoord.y() * (to - from)};
  }
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(quad.indexData(), quad.indexCount());
  for (const auto &sub : quad.subMeshes())
    mesh->addSubMesh(sub);
  return mesh;
}

std::shared_ptr<PhUnlitMaterial3dResource> plain(const PhColor &color) {
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(color);
  return material;
}

} // namespace

TEST_F(PhUvCameraRender, ATextureComesBackAsItWas) {
  Stage stage;
  const auto texture = textureOf(kSize, chequered);
  auto material = plain(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  material->setBaseColorMap(PhRef<PhTextureResource>(texture));
  Stage::shape(*stage.subject, PhPrimitiveMesh3d::makeSphereGeometry(1.0f),
               material);
  // Wherever it is, and whichever way.
  stage.subject->transform().setPosition({3.0f, 5.0f, -20.0f});
  stage.subject->transform().setScale({-2.0f, 1.0f, 0.1f});
  const auto bytes = [](int x, int y) {
    const PhColor color = chequered(x, y);
    return Pixel{static_cast<int>(std::lround(color.r * 255.0f)),
                 static_cast<int>(std::lround(color.g * 255.0f)),
                 static_cast<int>(std::lround(color.b * 255.0f)), 255};
  };
  EXPECT_LE(furthest(stage.draw(*stage.flat), kSize, bytes), 1);
  stage.flat->setFlipsX(true);
  EXPECT_LE(furthest(stage.draw(*stage.flat), kSize,
                     [&](int x, int y) { return bytes(kSize - 1 - x, y); }),
            1);
  stage.flat->setFlipsX(false);
  stage.flat->setFlipsY(true);
  EXPECT_LE(furthest(stage.draw(*stage.flat), kSize,
                     [&](int x, int y) { return bytes(x, kSize - 1 - y); }),
            1);
}

// Shadows, shine, a normal map and a projector's picture, too.
TEST_F(PhUvCameraRender, ItIsLitAsItIsSeen) {
  for (const std::string look : {"pbr", "lit"})
    for (const bool projected : {false, true}) {
      SCOPED_TRACE(look + (projected ? ", projected" : ""));
      Stage stage;
      const auto bumps = textureOf(64, [](int x, int y) {
        return PhColor(0.5f + 0.2f * std::sin(x * 0.4f),
                       0.5f + 0.2f * std::cos(y * 0.3f), 0.95f, 1.0f);
      });
      std::shared_ptr<PhMaterial3dResource> material;
      if (look == "pbr") {
        auto pbr = std::make_shared<PhPbrMaterial3dResource>();
        pbr->setBaseColor(PhColor(0.7f, 0.5f, 0.3f, 1.0f));
        pbr->setSpecularRoughness(0.35f);
        pbr->setNormalMap(PhRef<PhTextureResource>(bumps));
        material = pbr;
      } else {
        auto lit = std::make_shared<PhLitMaterial3dResource>();
        lit->setBaseColor(PhColor(0.7f, 0.5f, 0.3f, 1.0f));
        material = lit;
      }
      Stage::shape(*stage.subject,
                   PhPrimitiveMesh3d::makeQuadGeometry(1.0f, 1.0f), material);
      using Type = PhLightComponent3d::LightType;
      stage
          .light(Type::Directional, {1.0f, 2.0f, 2.0f},
                 PhColor(1.0f, 0.9f, 0.8f, 1.0f), 0.6f)
          ->setCastShadows(true);
      stage.light(Type::Point, {-0.4f, 0.2f, 0.6f},
                  PhColor(0.4f, 0.6f, 1.0f, 1.0f), 0.3f);
      // Throws a shadow on it, and is in the way of neither: it is not the
      // subject, and above the camera's frame.
      auto *post = stage.add("Post");
      post->transform().setPosition({0.25f, 0.65f, 0.6f});
      Stage::shape(*post, PhPrimitiveMesh3d::makeBoxGeometry(0.2f, 0.2f, 0.2f),
                   plain(PhColor(1.0f, 0.0f, 1.0f, 1.0f)));
      if (projected) {
        auto *node = stage.add("Projector");
        node->transform().setPosition({0.3f, 0.0f, 3.0f});
        node->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
        auto projector = std::make_shared<PhProjectorComponent3d>();
        const auto slide = textureOf(kSize, chequered);
        stage.keep.push_back(slide);
        projector->setTexture(PhRef<PhTextureResource>(slide));
        projector->setIntensity(1.0f);
        node->addComponent(projector);
      }
      const PhImage laidOut = stage.draw(*stage.flat);
      const PhImage seen = stage.draw(*stage.ahead);
      ASSERT_TRUE(laidOut.isValid() && seen.isValid());
      // They are of something: not one colour all over.
      int least = 255, most = 0;
      for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
          least = std::min(least, at(laidOut, x, y)[1]);
          most = std::max(most, at(laidOut, x, y)[1]);
        }
      EXPECT_GT(most - least, 60);
      int apart = 0;
      std::string where;
      for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x)
          for (size_t c = 0; c < 4; ++c)
            if (std::abs(at(laidOut, x, y)[c] - at(seen, x, y)[c]) > 2) {
              ++apart;
              where += " " + std::to_string(x) + "," + std::to_string(y);
              break;
            }
      // But for a few at a shadow's edge, where a rounding decides.
      EXPECT_LE(apart, 20) << where;
    }
}

// Its parts may lie the other way round, the camera may stand behind it, and
// the node may be mirrored: it is the outside that is lit.
TEST_F(PhUvCameraRender, ItIsLitFromOutsideWhicheverWayItLies) {
  const auto lit = [](bool turned, bool mirrored) {
    Stage stage;
    auto material = std::make_shared<PhLitMaterial3dResource>();
    material->setBaseColor(PhColor(0.8f, 0.8f, 0.8f, 1.0f));
    Stage::shape(*stage.subject, patch(0.0f, 1.0f, turned), material);
    if (mirrored)
      stage.subject->transform().setScale({-1.0f, 1.0f, 1.0f});
    stage.light(PhLightComponent3d::LightType::Point, {0.3f, 0.1f, 0.5f},
                PhColor(1.0f, 1.0f, 1.0f, 1.0f), 0.4f);
    return stage.draw(*stage.flat);
  };
  const PhImage straight = lit(false, false);
  ASSERT_TRUE(straight.isValid());
  EXPECT_GT(at(straight, kSize / 5, kSize / 3)[0], 100);
  const auto across = [&](int x, int y) {
    return at(straight, kSize - 1 - x, y);
  };
  EXPECT_LE(furthest(lit(true, false), kSize, across), 1);
  EXPECT_LE(furthest(lit(false, true), kSize, across), 1);
  EXPECT_LE(difference(lit(true, true), straight), 1);
}

// Each pixel no further from the part than the border is wide has the colour
// nearest to it, and no other has any.
TEST_F(PhUvCameraRender, TheBorderGoesOnWithTheNearestColour) {
  Stage stage;
  stage.scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  const auto texture = textureOf(kSize, chequered);
  for (const auto &[from, to] : {std::pair(0.1f, 0.42f), {0.55f, 0.8f}}) {
    auto material = plain(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    material->setBaseColorMap(PhRef<PhTextureResource>(texture));
    Stage::shape(*stage.add("Part", stage.subject), patch(from, to), material);
  }
  const PhImage bare = stage.draw(*stage.flat);
  ASSERT_TRUE(bare.isValid());
  for (const int border : {1, 5, 24}) {
    SCOPED_TRACE(border);
    stage.flat->setBorder(border);
    const PhImage image = stage.draw(*stage.flat);
    ASSERT_TRUE(image.isValid());
    int wrong = 0, filled = 0;
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x) {
        int nearest = std::numeric_limits<int>::max();
        for (int v = std::max(0, y - 25); v < std::min(kSize, y + 26); ++v)
          for (int u = std::max(0, x - 25); u < std::min(kSize, x + 26); ++u)
            if (at(bare, u, v)[3] > 0)
              nearest =
                  std::min(nearest, (u - x) * (u - x) + (v - y) * (v - y));
        const Pixel is = at(image, x, y);
        if (nearest > border * border) {
          wrong += is != Pixel{0, 0, 0, 0};
          continue;
        }
        filled += nearest > 0;
        bool known = false;
        const int reach = static_cast<int>(std::sqrt(float(nearest))) + 1;
        for (int v = std::max(0, y - reach);
             v <= std::min(kSize - 1, y + reach) && !known; ++v)
          for (int u = std::max(0, x - reach);
               u <= std::min(kSize - 1, x + reach) && !known; ++u)
            known = (u - x) * (u - x) + (v - y) * (v - y) == nearest &&
                    at(bare, u, v)[3] > 0 && at(bare, u, v) == is;
        wrong += !known;
      }
    EXPECT_GT(filled, 100);
    EXPECT_EQ(wrong, 0);
  }
}

// Only the subject and what is under it, as far as it is shown.
TEST_F(PhUvCameraRender, ItHoldsItsSubjectAlone) {
  Stage stage;
  stage.scene.setClearColor(PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  auto *part = stage.add("Part", stage.subject);
  Stage::shape(*part, patch(0.0f, 0.5f),
               plain(PhColor(1.0f, 0.0f, 0.0f, 1.0f)));
  Stage::shape(*stage.add("Other"), patch(0.0f, 1.0f),
               plain(PhColor(0.0f, 1.0f, 0.0f, 1.0f)));
  stage.add("Glow")->addComponent(std::make_shared<PhBloomComponent3d>());
  const Pixel red{255, 0, 0, 255}, blue{0, 0, 255, 255};
  const auto expectPart = [&](bool there) {
    EXPECT_LE(furthest(stage.draw(*stage.flat), kSize,
                       [&](int x, int y) {
                         return there && x < kSize / 2 && y < kSize / 2 ? red
                                                                        : blue;
                       }),
              1);
  };
  expectPart(true);
  part->setActive(false);
  expectPart(false);
  part->setActive(true);
  stage.subject->setActive(false);
  expectPart(false);
  stage.subject->setActive(true);
  stage.flat->setSubject({});
  expectPart(false);
}

// As a render texture, and as an agent looks through it.
TEST_F(PhUvCameraRender, ATextureAndACaptureHoldTheSame) {
  Stage stage;
  const auto texture = textureOf(kSize, chequered);
  auto material = plain(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  material->setBaseColorMap(PhRef<PhTextureResource>(texture));
  Stage::shape(*stage.subject, patch(0.2f, 0.8f), material);
  stage.flat->setBorder(4);
  const PhImage shown = stage.draw(*stage.flat);
  auto target = std::make_shared<PhRenderTextureResource>();
  target->setSize(kSize, kSize);
  target->setClearColor(stage.scene.clearColor());
  target->enable();
  target->postProcessChain().setToneMapping(PhToneMapping::None);
  stage.flat->setTargetTexture(PhRef<PhRenderTextureResource>(target));
  EXPECT_TRUE(stage.scene.hasOffscreenCameras());
  EXPECT_TRUE(stage.scene.offscreenTargetsStale());
  ASSERT_TRUE(stage.draw(*stage.ahead).isValid());
  EXPECT_FALSE(stage.scene.offscreenTargetsStale());
  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  auto commands = gpu->device()->acquireCommandBuffer();
  PhImage image(kSize, kSize, PhPixelFormat::RGBA8);
  ASSERT_NE(target->colorTarget(), nullptr);
  ASSERT_TRUE(target->colorTarget()->download(*commands, image.data()));
  EXPECT_EQ(difference(image, shown), 0);
  target->disable();

  PhSceneCaptureRequest request;
  request.viewId = stage.flat->node()->id();
  request.size = kSize;
  const auto taken = PhSceneCapture::capture(stage.scene, request, {});
  ASSERT_NE(taken.image, nullptr) << taken.error;
  EXPECT_EQ(taken.projection, "uv");
  EXPECT_EQ(taken.image->width(), kSize);
  EXPECT_EQ(taken.image->height(), kSize);
  EXPECT_GT(at(*taken.image, kSize / 2, kSize / 2)[1], 60);
}
