#include <PhEngine.hpp>
#include <core/PhByteArray.hpp>
#include <gpu/PhGpuBuffer.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <render/PhGpuSort.hpp>

#include <algorithm>
#include <cstring>
#include <random>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Pair = std::pair<uint32_t, uint32_t>;
static_assert(sizeof(Pair) == PhGpuSort::PairSize);

class PhGpuSortTest : public ::testing::Test {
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

bool PhGpuSortTest::_engineReady = false;

} // namespace

// Around the block that fits in shared memory and the powers of two, where
// what is missing past the end matters.
TEST_F(PhGpuSortTest, AnyCountComesOutInOrder) {
  PhGpuDevice &device =
      *PhEngine::instance().getSubsystem<PhGpuServer>().device();
  std::mt19937 random(7);
  for (const uint32_t count : {1u, 2u, 3u, 255u, 511u, 512u, 513u, 1023u, 1024u,
                               1025u, 1536u, 1537u, 4097u, 100000u, 131073u}) {
    // Few keys, so that many are equal; and past the end what must stay.
    std::vector<Pair> pairs(count + 5);
    for (uint32_t i = 0; i < pairs.size(); ++i)
      pairs[i] = {count % 2 ? random() % 97 : random(), i};
    pairs[0].first = 0xffffffff;
    auto buffer = device.newBuffer();
    buffer->setType(PhGpuBufferType::Storage);
    const auto bytes = static_cast<uint32_t>(pairs.size() * sizeof(Pair));
    buffer->setSize(bytes);
    ASSERT_TRUE(buffer->create());
    ASSERT_TRUE(buffer->update(
        PhByteArray(reinterpret_cast<const uint8_t *>(pairs.data()), bytes)));
    auto commands = device.acquireCommandBuffer();
    ASSERT_TRUE(PhGpuSort::sort(*commands, *buffer, count));
    ASSERT_TRUE(commands->submit(true));
    std::vector<uint8_t> read;
    ASSERT_TRUE(buffer->read(read));
    std::vector<Pair> sorted(pairs.size());
    std::memcpy(sorted.data(), read.data(), bytes);
    std::sort(pairs.begin(), pairs.begin() + count);
    EXPECT_TRUE(sorted == pairs) << count;
  }
}
