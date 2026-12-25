#include <PhEngine.hpp>
#include <core/PhByteArray.hpp>
#include <core/PhColor.hpp>
#include <gpu/PhGpuBuffer.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuComputePipeline.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuPipeline.hpp>
#include <gpu/PhGpuSampler.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuShader.hpp>
#include <gpu/PhGpuTexture.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include <Eigen/Core>
#include <gtest/gtest.h>

// Textures a compute pass writes: what a simulation on a grid is made of.
namespace {

// No multiple of the shaders' groups of 4, and no more cells than a half float
// counts one by one.
constexpr uint32_t kWidth = 16, kHeight = 10, kDepth = 6;
constexpr uint32_t kCells = kWidth * kHeight * kDepth;
const PhGpuTextureUsage kUsage =
    PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ComputeStorageWrite;

using Half4 = std::array<Eigen::half, 4>;
struct Step {
  float shift[3] = {0.0f, 0.0f, 0.0f};
  float level = 0.0f;
  float add[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

class PhGpuStorageTexture : public ::testing::Test {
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
    device = PhEngine::instance().getSubsystem<PhGpuServer>().device();
    if (!device)
      GTEST_SKIP() << "no GPU device";
    for (const auto format :
         {PhGpuTextureFormat::RGBA16F, PhGpuTextureFormat::R16F})
      if (!device->supportsTextureFormat(format, PhGpuTextureType::Texture3D,
                                         kUsage))
        GTEST_SKIP() << "this GPU does not write such 3D textures";
    sampler = device->newSampler();
    sampler->setMinFilter(PhGpuSamplerFilter::Linear);
    sampler->setMagFilter(PhGpuSamplerFilter::Linear);
    sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    ASSERT_TRUE(sampler->create());
    PhGpuComputePipeline::Desc desc;
    desc.path = "exe://test_shader/storage_fill.comp.spv";
    desc.readWriteStorageTextures = 2;
    desc.readWriteStorageBuffers = 1;
    desc.threadsX = desc.threadsY = desc.threadsZ = 4;
    fill = device->newComputePipeline();
    ASSERT_TRUE(fill->create(desc));
    desc.path = "exe://test_shader/storage_step.comp.spv";
    desc.samplers = 1;
    desc.readWriteStorageTextures = 1;
    desc.readWriteStorageBuffers = 0;
    desc.uniformBuffers = 1;
    step = device->newComputePipeline();
    ASSERT_TRUE(step->create(desc));
  }

  PhGpuDevice *device = nullptr;
  std::unique_ptr<PhGpuSampler> sampler;
  std::unique_ptr<PhGpuComputePipeline> fill, step;

  std::unique_ptr<PhGpuTexture>
  makeGrid(PhGpuTextureFormat format = PhGpuTextureFormat::RGBA16F,
           uint32_t scale = 1, uint32_t levels = 1) {
    auto texture = device->newTexture();
    texture->setType(PhGpuTextureType::Texture3D);
    texture->setFormat(format);
    texture->setSize(kWidth * scale, kHeight * scale, kDepth * scale);
    texture->setUsage(kUsage);
    texture->setMipLevels(levels);
    EXPECT_TRUE(texture->create());
    return texture;
  }
  std::unique_ptr<PhGpuBuffer> makeCount() {
    auto buffer = device->newBuffer();
    buffer->setType(PhGpuBufferType::Storage);
    buffer->setSize(4);
    EXPECT_TRUE(buffer->create());
    const std::array<uint8_t, 4> none{};
    EXPECT_TRUE(buffer->update(PhByteArray(none.data(), none.size())));
    return buffer;
  }

  static void dispatchOver(PhGpuCommandBuffer &commands) {
    commands.dispatch((kWidth + 3) / 4, (kHeight + 3) / 4, (kDepth + 3) / 4);
  }
  bool runFill(PhGpuCommandBuffer &commands, PhGpuTexture &places,
               PhGpuTexture &numbers, PhGpuBuffer &count) {
    const PhGpuStorageTextureTarget textures[] = {{&places}, {&numbers}};
    PhGpuBuffer *const buffers[] = {&count};
    if (!commands.beginComputePass(textures, buffers, true))
      return false;
    commands.bindComputePipeline(*fill);
    dispatchOver(commands);
    commands.endComputePass();
    return true;
  }
  bool runStep(PhGpuCommandBuffer &commands, PhGpuTexture &from,
               const PhGpuStorageTextureTarget &to, const Step &how) {
    if (!commands.beginComputePass({&to, 1}, {}, true))
      return false;
    commands.bindComputePipeline(*step);
    commands.bindComputeSampler(0, from, *sampler);
    commands.pushComputeUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&how), sizeof(how)));
    dispatchOver(commands);
    commands.endComputePass();
    return true;
  }

  template <typename Texel> std::vector<Texel> read(PhGpuTexture &texture) {
    std::vector<Texel> cells(size_t{texture.width()} * texture.height() *
                             texture.depthOrLayers());
    auto commands = device->acquireCommandBuffer();
    EXPECT_TRUE(texture.download(*commands, cells.data()));
    return cells;
  }
};

bool PhGpuStorageTexture::_engineReady = false;

} // namespace

// Two textures and, after them, a buffer: each is bound where the shader has
// it, and every slice is written and read back.
TEST_F(PhGpuStorageTexture, EveryCellIsWritten) {
  auto places = makeGrid();
  auto numbers = makeGrid(PhGpuTextureFormat::R16F);
  auto count = makeCount();
  auto commands = device->acquireCommandBuffer();
  ASSERT_TRUE(runFill(*commands, *places, *numbers, *count));
  ASSERT_TRUE(commands->submit());

  const auto placed = read<Half4>(*places);
  const auto numbered = read<Eigen::half>(*numbers);
  int wrong = 0;
  for (uint32_t i = 0; i < kCells; ++i) {
    const Half4 &at = placed[i];
    wrong += float(at[0]) != float(i % kWidth) ||
             float(at[1]) != float(i / kWidth % kHeight) ||
             float(at[2]) != float(i / kWidth / kHeight) ||
             float(at[3]) != -0.5f || float(numbered[i]) != float(i);
  }
  EXPECT_EQ(wrong, 0);
  std::vector<uint8_t> counted;
  ASSERT_TRUE(count->read(counted));
  uint32_t cells = 0;
  std::memcpy(&cells, counted.data(), sizeof(cells));
  EXPECT_EQ(cells, kCells);
}

// As a solver does it: two textures by turns, all in one command buffer, each
// step from what the last one wrote.
TEST_F(PhGpuStorageTexture, StepsGoOnFromOneAnother) {
  auto one = makeGrid(), other = makeGrid();
  auto numbers = makeGrid(PhGpuTextureFormat::R16F);
  auto count = makeCount();
  auto commands = device->acquireCommandBuffer();
  ASSERT_TRUE(runFill(*commands, *one, *numbers, *count));
  Step more;
  more.add[0] = 1.0f;
  more.add[3] = 0.25f;
  constexpr int kSteps = 40;
  for (int i = 0; i < kSteps; ++i) {
    ASSERT_TRUE(runStep(*commands, *one, {other.get()}, more));
    std::swap(one, other);
  }
  ASSERT_TRUE(commands->submit());
  const auto cells = read<Half4>(*one);
  int wrong = 0;
  for (uint32_t i = 0; i < kCells; ++i)
    wrong +=
        std::abs(float(cells[i][0]) - float(i % kWidth + kSteps)) > 0.05f ||
        float(cells[i][3]) != -0.5f + 0.25f * kSteps;
  EXPECT_EQ(wrong, 0);
}

// More of them than a descriptor heap has samplers. None of them is lost, nor
// what they are to write.
TEST_F(PhGpuStorageTexture, ACommandBufferHasRoomForManySteps) {
  auto one = makeGrid(), other = makeGrid();
  auto numbers = makeGrid(PhGpuTextureFormat::R16F);
  auto count = makeCount();
  auto commands = device->acquireCommandBuffer();
  ASSERT_TRUE(runFill(*commands, *one, *numbers, *count));
  constexpr int kSteps = 4500, kRound = 1000; // a half float counts to 2048
  for (int i = 1; i <= kSteps; ++i) {
    Step next;
    next.add[0] = i % kRound == 0 ? 1.0f - kRound : 1.0f;
    ASSERT_TRUE(runStep(*commands, *one, {other.get()}, next));
    std::swap(one, other);
  }
  ASSERT_TRUE(commands->submit());
  const auto cells = read<Half4>(*one);
  int wrong = 0;
  for (uint32_t i = 0; i < kCells; ++i)
    wrong += std::abs(float(cells[i][0]) -
                      float(i % kWidth + kSteps % kRound)) > 0.6f;
  EXPECT_EQ(wrong, 0);
}

// The same with draws, of which one has three samplers: what is left of a heap
// may be too little for it. What the vertices sample is bound once for all.
TEST_F(PhGpuStorageTexture, ACommandBufferHasRoomForManyDraws) {
  const auto makeTarget = [&](PhGpuTextureFormat format) {
    auto texture = device->newTexture();
    texture->setFormat(format);
    texture->setSize(4, 4);
    texture->setUsage(PhGpuTextureUsage::Sampler |
                      PhGpuTextureUsage::ColorTarget);
    EXPECT_TRUE(texture->create());
    return texture;
  };
  auto shader = device->newShader();
  ASSERT_TRUE(shader->loadVertexBytecodeFromFile(
      "exe://test_shader/add_three.vert.spv"));
  ASSERT_TRUE(shader->loadFragmentBytecodeFromFile(
      "exe://test_shader/add_three.frag.spv"));
  shader->setVertexSamplerCount(1);
  shader->setFragmentSamplerCount(3);
  ASSERT_TRUE(shader->create());
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.colorAttachmentFormats = {PhGpuTextureFormat::RGBA16F};
  desc.blendEnable = true;
  desc.dstColorBlendFactor = desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  ASSERT_TRUE(pipeline->create());

  auto sum = makeTarget(PhGpuTextureFormat::RGBA16F);
  auto full = makeTarget(PhGpuTextureFormat::RGBA8),
       none = makeTarget(PhGpuTextureFormat::RGBA8);
  auto commands = device->acquireCommandBuffer();
  const auto begin = [&](PhGpuTexture &texture, float red) {
    PhGpuColorTargetInfo target{};
    target.texture = &texture;
    target.clearColor = PhColor(red, 0.0f, 0.0f, 0.0f);
    return commands->beginRenderPass(&target, 1);
  };
  ASSERT_TRUE(begin(*full, 1.0f));
  commands->endRenderPass();
  ASSERT_TRUE(begin(*none, 0.0f));
  commands->endRenderPass();
  ASSERT_TRUE(begin(*sum, 0.0f));
  commands->bindGraphicsPipeline(*pipeline);
  commands->bindVertexSampler(0, *full, *sampler);
  constexpr int kDraws = 1800; // a half float counts to 2048
  for (int i = 0; i < kDraws; ++i) {
    commands->bindFragmentSampler(0, *full, *sampler);
    commands->bindFragmentSampler(1, i % 2 ? *full : *none, *sampler);
    commands->bindFragmentSampler(2, i % 3 ? *full : *none, *sampler);
    commands->draw(3);
  }
  commands->endRenderPass();
  ASSERT_TRUE(commands->submit());
  for (const Half4 &pixel : read<Half4>(*sum)) {
    EXPECT_EQ(float(pixel[0]), float(kDraws));
    EXPECT_EQ(float(pixel[1]), float(kDraws / 2));
    EXPECT_EQ(float(pixel[2]), float(kDraws / 3 * 2));
    EXPECT_EQ(float(pixel[3]), float(kDraws));
  }
}

// Between cells there is what lies between them, along each way: advection
// rests on it.
TEST_F(PhGpuStorageTexture, IsSampledBetweenItsCells) {
  auto places = makeGrid(), moved = makeGrid();
  auto numbers = makeGrid(PhGpuTextureFormat::R16F);
  auto count = makeCount();
  auto commands = device->acquireCommandBuffer();
  ASSERT_TRUE(runFill(*commands, *places, *numbers, *count));
  Step half;
  half.shift[0] = 0.5f;
  half.shift[1] = -0.25f;
  half.shift[2] = 1.5f;
  ASSERT_TRUE(runStep(*commands, *places, {moved.get()}, half));
  ASSERT_TRUE(commands->submit());
  const auto cells = read<Half4>(*moved);
  const auto at = [&](uint32_t x, uint32_t y, uint32_t z) {
    return cells[x + kWidth * (y + kHeight * z)];
  };
  EXPECT_NEAR(float(at(4, 5, 2)[0]), 4.5f, 0.02f);
  EXPECT_NEAR(float(at(4, 5, 2)[1]), 4.75f, 0.02f);
  EXPECT_NEAR(float(at(4, 5, 2)[2]), 3.5f, 0.02f);
  // Past the end there is no more than at it.
  EXPECT_NEAR(float(at(kWidth - 1, 0, kDepth - 1)[0]), kWidth - 1.0f, 0.02f);
  EXPECT_NEAR(float(at(kWidth - 1, 0, kDepth - 1)[1]), 0.0f, 0.02f);
  EXPECT_NEAR(float(at(kWidth - 1, 0, kDepth - 1)[2]), kDepth - 1.0f, 0.02f);
}

TEST_F(PhGpuStorageTexture, WritesTheLevelItIsTold) {
  auto places = makeGrid(), result = makeGrid();
  auto levels = makeGrid(PhGpuTextureFormat::RGBA16F, 2, 2);
  auto numbers = makeGrid(PhGpuTextureFormat::R16F);
  auto count = makeCount();
  auto commands = device->acquireCommandBuffer();
  ASSERT_TRUE(runFill(*commands, *places, *numbers, *count));
  // Level 1 is as large as the others are.
  ASSERT_TRUE(runStep(*commands, *places, {levels.get(), 1}, {}));
  Step second;
  second.level = 1.0f;
  ASSERT_TRUE(runStep(*commands, *levels, {result.get()}, second));
  ASSERT_TRUE(commands->submit());
  const auto expected = read<Half4>(*places), cells = read<Half4>(*result);
  int wrong = 0;
  for (uint32_t i = 0; i < kCells; ++i)
    for (int c = 0; c < 4; ++c)
      wrong += std::abs(float(cells[i][c]) - float(expected[i][c])) > 0.02f;
  EXPECT_EQ(wrong, 0);
}

// A texture still to be read by work under way keeps what it holds.
TEST_F(PhGpuStorageTexture, ACycledOneLeavesWhatIsReadAlone) {
  auto source = makeGrid(), kept = makeGrid();
  auto numbers = makeGrid(PhGpuTextureFormat::R16F);
  auto count = makeCount();
  auto first = device->acquireCommandBuffer();
  ASSERT_TRUE(runFill(*first, *source, *numbers, *count));
  ASSERT_TRUE(runStep(*first, *source, {kept.get()}, {}));
  ASSERT_TRUE(first->submit(false));
  auto second = device->acquireCommandBuffer();
  const PhGpuStorageTextureTarget again[] = {{source.get()}};
  ASSERT_TRUE(second->beginComputePass(again, {}));
  second->bindComputePipeline(*step);
  second->bindComputeSampler(0, *kept, *sampler);
  Step more;
  more.add[0] = 100.0f;
  second->pushComputeUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&more), sizeof(more)));
  dispatchOver(*second);
  second->endComputePass();
  ASSERT_TRUE(second->submit());
  EXPECT_NEAR(float(read<Half4>(*kept)[3][0]), 3.0f, 0.02f);
  EXPECT_NEAR(float(read<Half4>(*source)[3][0]), 103.0f, 0.1f);
}

TEST_F(PhGpuStorageTexture, APictureIsWrittenToo) {
  constexpr auto format = PhGpuTextureFormat::RGBA8;
  if (!device->supportsTextureFormat(format, PhGpuTextureType::Texture2D,
                                     kUsage))
    GTEST_SKIP() << "this GPU does not write such pictures";
  auto picture = device->newTexture();
  picture->setFormat(format);
  picture->setSize(20, 12);
  picture->setUsage(kUsage);
  ASSERT_TRUE(picture->create());
  PhGpuComputePipeline::Desc desc;
  desc.path = "exe://test_shader/storage_fill2d.comp.spv";
  desc.readWriteStorageTextures = 1;
  desc.threadsX = desc.threadsY = 8;
  auto pipeline = device->newComputePipeline();
  ASSERT_TRUE(pipeline->create(desc));
  auto commands = device->acquireCommandBuffer();
  const PhGpuStorageTextureTarget target[] = {{picture.get()}};
  ASSERT_TRUE(commands->beginComputePass(target, {}));
  commands->bindComputePipeline(*pipeline);
  commands->dispatch(3, 2);
  commands->endComputePass();
  ASSERT_TRUE(commands->submit());
  const auto pixels = read<std::array<uint8_t, 4>>(*picture);
  int wrong = 0;
  for (size_t i = 0; i < pixels.size(); ++i)
    wrong += pixels[i] !=
             std::array<uint8_t, 4>{uint8_t(i % 20), uint8_t(i / 20), 255, 255};
  EXPECT_EQ(wrong, 0);
}

// What cannot be written is refused before the GPU hears of it, and the
// command buffer goes on.
TEST_F(PhGpuStorageTexture, RefusesWhatItCannotWrite) {
  auto good = makeGrid();
  auto unwritable = device->newTexture();
  unwritable->setType(PhGpuTextureType::Texture3D);
  unwritable->setSize(4, 4, 4);
  ASSERT_TRUE(unwritable->create());
  auto layered = device->newTexture();
  layered->setType(PhGpuTextureType::Texture2DArray);
  layered->setSize(4, 4, 2);
  layered->setUsage(kUsage);
  ASSERT_TRUE(layered->create());
  const auto uncreated = device->newTexture();

  auto commands = device->acquireCommandBuffer();
  for (const PhGpuStorageTextureTarget target :
       {PhGpuStorageTextureTarget{}, PhGpuStorageTextureTarget{uncreated.get()},
        PhGpuStorageTextureTarget{unwritable.get()},
        PhGpuStorageTextureTarget{layered.get()},
        PhGpuStorageTextureTarget{good.get(), 1}})
    EXPECT_FALSE(commands->beginComputePass({&target, 1}, {}));
  const PhGpuStorageTextureTarget target{good.get()};
  EXPECT_TRUE(commands->beginComputePass({&target, 1}, {}));
  commands->endComputePass();
  EXPECT_TRUE(commands->submit());
}
