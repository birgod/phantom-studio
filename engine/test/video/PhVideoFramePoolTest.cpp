#include "video/PhVideoFramePool.hpp"

#include <thread>
#include <vector>

#include <gtest/gtest.h>

// A live source produces a frame every 16ms forever, so the question is not
// whether the pool works once but whether it stops allocating. These check the
// three things that decide that: a released frame comes back, a frame that
// outlives its pool is still safe, and the pool does not grow without bound.
namespace {

// Buffers are identified by where their pixels are: the same address back means
// the same allocation was reused.
const uint8_t *bufferOf(const std::shared_ptr<PhImage> &frame) {
  return frame ? frame->data() : nullptr;
}

} // namespace

TEST(PhVideoFramePoolTest, ReleasedFrameIsHandedOutAgain) {
  PhVideoFramePool pool;

  auto first = pool.acquireImage(64, 32, PhPixelFormat::RGBA8);
  ASSERT_NE(first, nullptr);
  const uint8_t *buffer = bufferOf(first);
  EXPECT_EQ(pool.available(), 0u) << "a frame in flight is not spare";

  first.reset();
  EXPECT_EQ(pool.available(), 1u) << "releasing returns it";

  auto second = pool.acquireImage(64, 32, PhPixelFormat::RGBA8);
  EXPECT_EQ(bufferOf(second), buffer) << "the same allocation, reused";
}

// Frames held at the same time cannot share a buffer -- a producer writing the
// next frame must not scribble on the one a texture is uploading.
TEST(PhVideoFramePoolTest, FramesHeldTogetherAreDistinct) {
  PhVideoFramePool pool;
  auto a = pool.acquireImage(16, 16, PhPixelFormat::RGBA8);
  auto b = pool.acquireImage(16, 16, PhPixelFormat::RGBA8);
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  EXPECT_NE(bufferOf(a), bufferOf(b));
}

// A source that changes resolution must not be handed the old shape back.
TEST(PhVideoFramePoolTest, ShapeIsMatchedNotResized) {
  PhVideoFramePool pool;
  auto small = pool.acquireImage(16, 16, PhPixelFormat::RGBA8);
  const uint8_t *smallBuffer = bufferOf(small);
  small.reset();

  auto large = pool.acquireImage(64, 64, PhPixelFormat::RGBA8);
  ASSERT_NE(large, nullptr);
  EXPECT_EQ(large->width(), 64);
  EXPECT_EQ(large->height(), 64);
  EXPECT_NE(bufferOf(large), smallBuffer);

  // Same size, different format: also not the same buffer.
  auto bgra = pool.acquireImage(16, 16, PhPixelFormat::BGRA8);
  ASSERT_NE(bgra, nullptr);
  EXPECT_EQ(bgra->format(), PhPixelFormat::BGRA8);
}

// A consumer that hoards frames costs memory rather than starving the producer:
// beyond the capacity, frames are simply allocated and freed.
TEST(PhVideoFramePoolTest, CapacityBoundsWhatIsKept) {
  PhVideoFramePool pool(2);
  std::vector<std::shared_ptr<PhImage>> held;
  for (int i = 0; i < 5; ++i)
    held.push_back(pool.acquireImage(8, 8, PhPixelFormat::RGBA8));
  EXPECT_EQ(pool.available(), 0u);

  held.clear();
  EXPECT_EQ(pool.available(), 2u) << "only the capacity is kept for reuse";
}

// The frame is a plain shared_ptr, so it may outlive the pool that made it --
// a dangling deleter here would be a crash nobody could reproduce on demand.
TEST(PhVideoFramePoolTest, FrameOutlivingItsPoolIsSafe) {
  std::shared_ptr<PhImage> frame;
  {
    PhVideoFramePool pool;
    frame = pool.acquireImage(32, 32, PhPixelFormat::RGBA8);
    ASSERT_NE(frame, nullptr);
  }
  ASSERT_NE(frame, nullptr);
  frame->data()[0] = 42; // still usable
  EXPECT_EQ(frame->data()[0], 42);
  frame.reset(); // and releasing it must not reach the dead pool
}

// Producing on one thread and releasing on another is the normal case: the
// capture writes, the render thread lets go of the previous frame.
TEST(PhVideoFramePoolTest, AcquireAndReleaseFromDifferentThreads) {
  PhVideoFramePool pool;
  std::vector<std::shared_ptr<PhImage>> produced;
  for (int i = 0; i < 64; ++i)
    produced.push_back(pool.acquireImage(16, 16, PhPixelFormat::RGBA8));

  std::thread consumer([&produced] { produced.clear(); });
  consumer.join();

  auto reused = pool.acquireImage(16, 16, PhPixelFormat::RGBA8);
  EXPECT_NE(reused, nullptr);
  EXPECT_GT(pool.available(), 0u) << "released elsewhere, still pooled here";
}

// The frame form is the one producers use: it arrives ready to fill and to
// publish, pointing at the same recycled buffer the image form hands out.
TEST(PhVideoFramePoolTest, FrameIsWiredToItsPooledBuffer) {
  PhVideoFramePool pool;

  PhVideoFrame frame = pool.acquire(64, 32, PhPixelFormat::RGBA8);
  ASSERT_TRUE(frame.isValid());
  EXPECT_TRUE(frame.isCpu());
  EXPECT_EQ(frame.width, 64);
  EXPECT_EQ(frame.height, 32);
  EXPECT_EQ(frame.planeCount, 1);
  ASSERT_NE(frame.image, nullptr) << "a pooled frame carries its typed view";
  EXPECT_EQ(frame.planeData[0], frame.image->data())
      << "the plane and the image are the same memory";
  EXPECT_EQ(frame.planeStride[0], 64 * 4);

  const uint8_t *buffer = frame.planeData[0];
  frame = {};
  EXPECT_EQ(pool.available(), 1u) << "dropping the frame returns the buffer";

  PhVideoFrame again = pool.acquire(64, 32, PhPixelFormat::RGBA8);
  EXPECT_EQ(again.planeData[0], buffer) << "and the next frame reuses it";
}

// A published frame must survive its producer moving on: the consumer holds it,
// so the buffer cannot be handed to anyone else meanwhile.
TEST(PhVideoFramePoolTest, HeldFrameIsNotRecycledUnderneath) {
  PhVideoFramePool pool;
  PhVideoFrame held = pool.acquire(16, 16, PhPixelFormat::RGBA8);
  ASSERT_TRUE(held.isValid());

  PhVideoFrame next = pool.acquire(16, 16, PhPixelFormat::RGBA8);
  EXPECT_NE(next.planeData[0], held.planeData[0]);
}
