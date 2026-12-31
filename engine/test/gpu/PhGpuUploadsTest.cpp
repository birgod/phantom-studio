#include <PhEngine.hpp>
#include <gpu/PhGpuBuffer.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuUploads.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// Many buffers filled by one submission: each has to end up with its own.
namespace {

class PhGpuUploadsTest : public ::testing::Test {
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
    auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
    device = server ? server->device() : nullptr;
    if (!device)
      GTEST_SKIP() << "no GPU device";
    uploads = device->newUploads();
    ASSERT_NE(uploads, nullptr);
  }

  std::unique_ptr<PhGpuBuffer>
  buffer(uint32_t size, PhGpuBufferUsage usage = PhGpuBufferUsage::Static) {
    auto made = device->newBuffer();
    made->setType(PhGpuBufferType::Vertex);
    made->setUsage(usage);
    made->setSize(size);
    EXPECT_TRUE(made->create());
    return made;
  }
  // Whether it begins with so many of one value.
  static bool holds(const PhGpuBuffer &buffer, size_t count, uint8_t value) {
    std::vector<uint8_t> bytes;
    return buffer.read(bytes) && bytes.size() >= count &&
           std::all_of(bytes.begin(),
                       bytes.begin() + static_cast<std::ptrdiff_t>(count),
                       [&](uint8_t each) { return each == value; });
  }

  PhGpuDevice *device = nullptr;
  std::unique_ptr<PhGpuUploads> uploads;
};

bool PhGpuUploadsTest::_engineReady = false;

} // namespace

TEST_F(PhGpuUploadsTest, FillsEachWithItsOwn) {
  std::vector<std::unique_ptr<PhGpuBuffer>> all;
  const auto sizeOf = [](size_t i) { return 4 + 12 * i; };
  for (size_t i = 0; i < 50; ++i)
    all.push_back(buffer(1024, i % 2 ? PhGpuBufferUsage::Stream
                                     : PhGpuBufferUsage::Static));
  for (int round = 0; round < 3; ++round) {
    const auto valueOf = [&](size_t i) {
      return static_cast<uint8_t>(1 + i + 60 * round);
    };
    for (size_t i = 0; i < all.size(); ++i)
      ASSERT_TRUE(
          uploads->add(*all[i], std::vector<uint8_t>(sizeOf(i), valueOf(i))));
    ASSERT_TRUE(uploads->send());
    for (size_t i = 0; i < all.size(); ++i)
      EXPECT_TRUE(holds(*all[i], sizeOf(i), valueOf(i))) << round << ", " << i;
  }
}

// More than there was room for, and then little again for a long time.
TEST_F(PhGpuUploadsTest, GrowsAndShrinks) {
  constexpr uint32_t kLarge = 3 << 20;
  const auto large = buffer(kLarge), small = buffer(16);
  EXPECT_TRUE(uploads->send()) << "nothing to send";
  ASSERT_TRUE(uploads->add(*large, std::vector<uint8_t>(kLarge, 7)));
  ASSERT_TRUE(uploads->send());
  for (int i = 0; i < 300; ++i) {
    ASSERT_TRUE(uploads->add(
        *small, std::vector<uint8_t>(16, static_cast<uint8_t>(i))));
    ASSERT_TRUE(uploads->send());
  }
  EXPECT_TRUE(holds(*small, 16, static_cast<uint8_t>(299)));
  std::this_thread::sleep_for(std::chrono::milliseconds(2100));
  ASSERT_TRUE(uploads->add(*small, std::vector<uint8_t>(16, 5)));
  ASSERT_TRUE(uploads->send());
  EXPECT_TRUE(holds(*small, 16, 5));
  EXPECT_TRUE(holds(*large, kLarge, 7));
}

// Next to one another in one buffer, and what is between them stays.
TEST_F(PhGpuUploadsTest, FillsPartsOfOne) {
  const auto one = buffer(64);
  ASSERT_TRUE(uploads->add(*one, std::vector<uint8_t>(64, 1)));
  ASSERT_TRUE(uploads->send());
  ASSERT_TRUE(uploads->add(*one, std::vector<uint8_t>(16, 2), 16));
  ASSERT_TRUE(uploads->add(*one, std::vector<uint8_t>(12, 3), 52));
  EXPECT_FALSE(uploads->add(*one, std::vector<uint8_t>(16, 9), 52));
  EXPECT_FALSE(uploads->add(*one, std::vector<uint8_t>(4, 9), 68));
  ASSERT_TRUE(uploads->send());
  std::vector<uint8_t> bytes;
  ASSERT_TRUE(one->read(bytes));
  for (size_t i = 0; i < 64; ++i)
    EXPECT_EQ(bytes[i], i >= 52 ? 3 : i >= 16 && i < 32 ? 2 : 1) << i;
}

// With the commands of somebody else: there once those are submitted.
TEST_F(PhGpuUploadsTest, GoesWithOtherCommands) {
  const auto one = buffer(16);
  ASSERT_TRUE(uploads->add(*one, std::vector<uint8_t>(16, 1)));
  ASSERT_TRUE(uploads->send());
  auto commands = device->acquireCommandBuffer();
  ASSERT_TRUE(commands && commands->isValid());
  EXPECT_TRUE(uploads->send(*commands)) << "nothing to send";
  ASSERT_TRUE(uploads->add(*one, std::vector<uint8_t>(16, 2)));
  ASSERT_TRUE(uploads->send(*commands));
  EXPECT_TRUE(holds(*one, 16, 1)) << "not before";
  commands->submit();
  EXPECT_TRUE(holds(*one, 16, 2));
}

TEST_F(PhGpuUploadsTest, RefusesWhatDoesNotFit) {
  const auto one = buffer(16);
  EXPECT_FALSE(uploads->add(*one, std::vector<uint8_t>(17, 1)));
  EXPECT_FALSE(uploads->add(*one, {}));
  const auto none = device->newBuffer();
  EXPECT_FALSE(uploads->add(*none, std::vector<uint8_t>(4, 1)));
  ASSERT_TRUE(uploads->add(*one, std::vector<uint8_t>(16, 9)));
  EXPECT_TRUE(uploads->send());
  EXPECT_TRUE(holds(*one, 16, 9));
}
