#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuSampler.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhColorAdjustMaterial2d.hpp>
#include <render/PhEdgeBlendMaterial2d.hpp>
#include <render/PhShape2d.hpp>
#include <render/PhShapeRenderer2d.hpp>
#include <render/PhSpriteMaterial2d.hpp>
#include <resource/texture/PhImageTextureResource.hpp>

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// The 2D shape renderer is told everything it draws: no layer, no sibling
// components. These draw with it alone, the way a scene other than the
// compositor will, and read the pixels back.
namespace {

constexpr int kSize = 32;

class PhShapeRenderer2dRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhGpuDevice *_device = nullptr;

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
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    ASSERT_NE(gs, nullptr);
    _device = gs->device();
    ASSERT_NE(_device, nullptr);
  }

  // Left half red, right half green.
  std::unique_ptr<PhGpuTexture> makeSplit() {
    PhImage image(kSize, kSize, PhImage::Format::RGBA8);
    auto *p = image.data();
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x) {
        const size_t i = (static_cast<size_t>(y) * kSize + x) * 4;
        p[i + 0] = x < kSize / 2 ? 255 : 0;
        p[i + 1] = x < kSize / 2 ? 0 : 255;
        p[i + 2] = 0;
        p[i + 3] = 255;
      }
    auto texture = _device->newTexture();
    texture->setFormat(PhGpuTextureFormat::RGBA8);
    texture->setSize(kSize, kSize);
    texture->setUsage(PhGpuTextureUsage::Sampler);
    if (!texture->create())
      return nullptr;
    auto cb = _device->acquireCommandBuffer();
    if (!cb || !texture->uploadFromImage(*cb, image))
      return nullptr;
    cb->submit();
    return texture;
  }

  std::unique_ptr<PhGpuSampler> makeSampler() {
    auto sampler = _device->newSampler();
    sampler->setMinFilter(PhGpuSamplerFilter::Nearest);
    sampler->setMagFilter(PhGpuSamplerFilter::Nearest);
    sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!sampler->create())
      return nullptr;
    return sampler;
  }

  // Draws `draw` over `behind` and reads it back (row 0 = top).
  std::vector<uint8_t> render(PhShapeDraw2d draw, bool *drew = nullptr,
                              const PhColor &behind = PhColor(0.0f, 0.0f, 0.0f,
                                                              1.0f)) {
    auto target = _device->newTexture();
    target->setFormat(PhGpuTextureFormat::RGBA8);
    target->setSize(kSize, kSize);
    target->setUsage(PhGpuTextureUsage::ColorTarget |
                     PhGpuTextureUsage::Sampler);
    EXPECT_TRUE(target->create());

    draw.sampleCount = PhGpuSampleCount::Count1;
    PhShapeRenderer2d renderer;
    auto cb = _device->acquireCommandBuffer();
    EXPECT_TRUE(cb && cb->isValid());
    PhGpuColorTargetInfo color;
    color.texture = target.get();
    color.clearColor = behind;
    EXPECT_TRUE(cb->beginRenderPass(&color, 1));
    const bool ok = renderer.draw(*cb, draw);
    if (drew)
      *drew = ok;
    cb->endRenderPass();

    std::vector<uint8_t> pixels(static_cast<size_t>(kSize) * kSize * 4, 0);
    EXPECT_TRUE(target->download(*cb, pixels.data()));
    renderer.release();
    return pixels;
  }

  static const uint8_t *at(const std::vector<uint8_t> &pixels, int x, int y) {
    return &pixels[(static_cast<size_t>(y) * kSize + x) * 4];
  }
};

bool PhShapeRenderer2dRender::_engineReady = false;

// The sprite shader under a name of its own: one made while the program runs,
// whose file can change.
class MadeMaterial2d : public PhSpriteMaterial2d {
public:
  std::string key;
  std::string path = "exe://shader/sprite.frag.spv";
  explicit MadeMaterial2d(std::string name) : key(std::move(name)) {}
  const char *shaderKey() const override { return key.c_str(); }
  const char *fragShaderPath() const override { return path.c_str(); }
};

// The unit rect over the whole target.
PhMatrix4f fullTarget() {
  PhMatrix4f m = PhMatrix4f::Identity();
  m(0, 0) = 2.0f;
  m(1, 1) = 2.0f;
  m(0, 3) = -1.0f;
  m(1, 3) = -1.0f;
  return m;
}

} // namespace

// With no picture a textured material draws its tint alone, and only where
// the shape is.
TEST_F(PhShapeRenderer2dRender, ATintAloneFillsTheShape) {
  const PhShape2d shape = PhShape2d::rect();
  const PhSpriteMaterial2d material;
  PhShapeDraw2d draw;
  draw.shape = &shape;
  draw.material = &material;
  draw.mvp = fullTarget();
  draw.mvp(0, 0) = 1.0f; // the left half
  draw.tint = PhColor(1.0f, 0.0f, 0.0f, 1.0f);

  bool drew = false;
  const auto pixels = render(draw, &drew);
  ASSERT_TRUE(drew);
  EXPECT_EQ(at(pixels, 4, 16)[0], 255) << "the left half is the tint";
  EXPECT_EQ(at(pixels, 4, 16)[1], 0);
  EXPECT_EQ(at(pixels, 27, 16)[0], 0) << "the right half is left alone";
}

TEST_F(PhShapeRenderer2dRender, AFlipMirrorsThePicture) {
  auto texture = makeSplit();
  auto sampler = makeSampler();
  ASSERT_TRUE(texture && sampler);
  const PhShape2d shape = PhShape2d::rect();
  const PhSpriteMaterial2d material;
  PhShapeDraw2d draw;
  draw.shape = &shape;
  draw.material = &material;
  draw.mvp = fullTarget();
  draw.texture = texture.get();
  draw.sampler = sampler.get();

  const auto straight = render(draw);
  EXPECT_EQ(at(straight, 4, 16)[0], 255) << "red on the left as uploaded";
  EXPECT_EQ(at(straight, 27, 16)[1], 255) << "green on the right";

  draw.flipHorizontal = true;
  const auto flipped = render(draw);
  EXPECT_EQ(at(flipped, 4, 16)[1], 255) << "green comes to the left";
  EXPECT_EQ(at(flipped, 27, 16)[0], 255) << "red goes to the right";
}

// A crop names part of the picture and that part fills the shape.
TEST_F(PhShapeRenderer2dRender, ACropFillsTheShapeWithItsPart) {
  auto texture = makeSplit();
  auto sampler = makeSampler();
  ASSERT_TRUE(texture && sampler);
  const PhShape2d shape = PhShape2d::rect();
  const PhSpriteMaterial2d material;
  PhShapeDraw2d draw;
  draw.shape = &shape;
  draw.material = &material;
  draw.mvp = fullTarget();
  draw.texture = texture.get();
  draw.sampler = sampler.get();
  draw.source = PhRectf(0.5f, 0.0f, 0.5f, 1.0f);

  const auto pixels = render(draw);
  EXPECT_EQ(at(pixels, 4, 16)[1], 255) << "only the green half is left";
  EXPECT_EQ(at(pixels, 27, 16)[1], 255);
  EXPECT_EQ(at(pixels, 4, 16)[0], 0);
}

TEST_F(PhShapeRenderer2dRender, AnEmptyShapeDrawsNothing) {
  const PhShape2d shape;
  const PhSpriteMaterial2d material;
  PhShapeDraw2d draw;
  draw.shape = &shape;
  draw.material = &material;
  draw.mvp = fullTarget();

  bool drew = true;
  const auto pixels = render(draw, &drew);
  EXPECT_FALSE(drew);
  EXPECT_EQ(at(pixels, 16, 16)[0], 0);
}

// A white picture at half opacity is halfway to white over black, and leaves
// white alone. An opacity in the colour as well as the alpha gives a quarter,
// and greys the white.
TEST_F(PhShapeRenderer2dRender, OpacityIsAppliedOnce) {
  const PhShape2d shape = PhShape2d::rect();
  const PhSpriteMaterial2d sprite;
  const PhColorAdjustMaterial2d adjust;
  for (const PhMaterial2d *material :
       {static_cast<const PhMaterial2d *>(&sprite),
        static_cast<const PhMaterial2d *>(&adjust)}) {
    PhShapeDraw2d draw;
    draw.shape = &shape;
    draw.material = material;
    draw.mvp = fullTarget();
    draw.opacity = 0.5f;

    const auto overBlack = render(draw);
    EXPECT_NEAR(at(overBlack, 16, 16)[0], 128, 1) << material->shaderKey();
    const auto overWhite =
        render(draw, nullptr, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    EXPECT_NEAR(at(overWhite, 16, 16)[0], 255, 1) << material->shaderKey();
  }
}

// Fading a multiplying layer out leaves what is under it as it was, rather
// than taking it to black.
TEST_F(PhShapeRenderer2dRender, OpacityFadesAMultiplyToNoChange) {
  const PhShape2d shape = PhShape2d::rect();
  const PhSpriteMaterial2d sprite;
  PhShapeDraw2d draw;
  draw.shape = &shape;
  draw.material = &sprite;
  draw.mvp = fullTarget();
  draw.blend = PhBlendMode2d::Multiply;
  draw.tint = PhColor(0.0f, 1.0f, 1.0f, 1.0f); // takes the red away
  const PhColor white(1.0f, 1.0f, 1.0f, 1.0f);

  EXPECT_EQ(at(render(draw, nullptr, white), 16, 16)[0], 0);
  draw.opacity = 0.5f;
  const auto half = render(draw, nullptr, white);
  EXPECT_NEAR(at(half, 16, 16)[0], 128, 1);
  EXPECT_EQ(at(half, 16, 16)[1], 255) << "what it does not dim is left alone";
  draw.opacity = 0.0f;
  EXPECT_EQ(at(render(draw, nullptr, white), 16, 16)[0], 255);

  // An edge blend only ever multiplies: at its very edge the ramp is black.
  PhEdgeBlendMaterial2d edge;
  edge.blend.widthL = 1.0f;
  draw.material = &edge;
  draw.tint = white;
  draw.opacity = 1.0f;
  EXPECT_LT(at(render(draw, nullptr, white), 0, 16)[0], 32);
  draw.opacity = 0.0f;
  EXPECT_EQ(at(render(draw, nullptr, white), 0, 16)[0], 255);
}

// Several textures beside the picture, each at the slot after the one before.
// The lookup-table shader is the one that reads a second: a table that is not
// there yet stops the draw when it is required, and is white when it is not.
TEST_F(PhShapeRenderer2dRender, AnExtraTextureIsRequiredOrWhiteMeanwhile) {
  struct Material : PhColorAdjustMaterial2d {
    ExtraTexture extra;
    const char *shaderKey() const override { return "testExtraTexture"; }
    const char *fragShaderPath() const override {
      return "exe://shader/sprite_grade_lut.frag.spv";
    }
    std::vector<ExtraTexture> extraTextures() const override { return {extra}; }
    PhByteArray fragmentUniform(float opacity, bool hasTexture,
                                const PhColor &tint) const override {
      PhByteArray block =
          PhColorAdjustMaterial2d::fragmentUniform(opacity, hasTexture, tint);
      auto *numbers = reinterpret_cast<float *>(block.data());
      numbers[21] = 1.0f; // gradeParams.y: only what the table says
      numbers[24] = 2.0f; // lutGrid: 2 a side, one tile
      numbers[25] = 1.0f;
      numbers[26] = 2.0f;
      return block;
    }
  } material;
  const PhShape2d shape = PhShape2d::rect();
  PhShapeDraw2d draw;
  draw.shape = &shape;
  draw.material = &material;
  draw.mvp = fullTarget();

  material.extra = {.texture = nullptr, .required = true};
  bool drew = true;
  render(draw, &drew);
  EXPECT_FALSE(drew);

  material.extra.required = false;
  auto pixels = render(draw, &drew);
  EXPECT_TRUE(drew);
  EXPECT_EQ(at(pixels, 16, 16)[2], 255);

  auto blue = std::make_shared<PhImage>(4, 4, PhImage::Format::RGBA8);
  blue->fill(0, 0, 255, 255);
  PhImageTextureResource table;
  table.setImage(blue);
  table.prepareGpuResources();
  ASSERT_TRUE(table.isGpuReady());
  material.extra.texture = &table;
  pixels = render(draw, &drew);
  EXPECT_TRUE(drew);
  EXPECT_EQ(at(pixels, 16, 16)[0], 0);
  EXPECT_EQ(at(pixels, 16, 16)[2], 255);
}

// A pipeline prepared is the one drawn with, and a shader dropped is read
// again from its file.
TEST_F(PhShapeRenderer2dRender, AShaderIsPreparedAheadAndDroppedForAnother) {
  const PhShape2d shape = PhShape2d::rect();
  MadeMaterial2d material("testPrepared");
  PhShapeDraw2d draw;
  draw.shape = &shape;
  draw.material = &material;
  draw.mvp = fullTarget();
  ASSERT_TRUE(PhShapeRenderer2d::prepare(
      material, PhVertexLayout2d::PosUV, PhBlendMode2d::Normal,
      PhGpuTextureFormat::RGBA8, PhGpuSampleCount::Count1));

  material.path = "exe://shader/not_there.frag.spv";
  bool drew = false;
  EXPECT_EQ(at(render(draw, &drew), 16, 16)[0], 255);
  EXPECT_TRUE(drew) << "nothing is read for one that is ready";

  PhShapeRenderer2d::dropShader("testPrepared");
  render(draw, &drew);
  EXPECT_FALSE(drew);
  EXPECT_FALSE(PhShapeRenderer2d::prepare(material, PhVertexLayout2d::PosUV,
                                          PhBlendMode2d::Normal,
                                          PhGpuTextureFormat::RGBA8));
  material.path = "exe://shader/sprite.frag.spv";
  render(draw, &drew);
  EXPECT_TRUE(drew);
}

// Shaders come and go on another thread while frames are drawn with them.
TEST_F(PhShapeRenderer2dRender, DrawsWhileShadersArePreparedAndDropped) {
  const PhShape2d shape = PhShape2d::rect();
  MadeMaterial2d material("testBusy");
  PhShapeDraw2d draw;
  draw.shape = &shape;
  draw.material = &material;
  draw.mvp = fullTarget();

  std::atomic<bool> done = false;
  std::thread other([&] {
    const MadeMaterial2d same("testBusy");
    while (!done) {
      PhShapeRenderer2d::prepare(
          same, PhVertexLayout2d::PosUV, PhBlendMode2d::Normal,
          PhGpuTextureFormat::RGBA8, PhGpuSampleCount::Count1);
      PhShapeRenderer2d::dropShader("testBusy");
    }
  });
  int wrong = 0;
  for (int i = 0; i < 100; ++i) {
    bool drew = false;
    const auto pixels = render(draw, &drew);
    wrong += !drew || at(pixels, 16, 16)[0] != 255;
  }
  done = true;
  other.join();
  EXPECT_EQ(wrong, 0);
}
