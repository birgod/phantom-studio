#include "media/PhMediaDecoder.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"

#include <cstdlib>

#include <gtest/gtest.h>

// Decoding a real file needs one, and which decoder the platform picks for it
// (the GPU's, where there is one) depends on the machine. So these run against
// PH_MEDIA_TEST_FILE and check what must hold whichever decoder it was: the
// frame a texture takes and the frame a CPU reader takes are the same picture.
namespace {

const char *testFile() {
  const char *path = std::getenv("PH_MEDIA_TEST_FILE");
  return path && *path ? path : nullptr;
}

double meanDifference(const PhImage &a, const PhImage &b) {
  if (a.totalBytes() != b.totalBytes() || a.totalBytes() == 0)
    return 255.0;
  double sum = 0.0;
  for (size_t i = 0; i < a.totalBytes(); ++i)
    sum += std::abs(static_cast<int>(a.data()[i]) - b.data()[i]);
  return sum / static_cast<double>(a.totalBytes());
}

} // namespace

TEST(PhMediaDecoderTest, ReadsPixelsUnlessAskedForTheGpuForm) {
  const char *path = testFile();
  if (!path)
    GTEST_SKIP() << "PH_MEDIA_TEST_FILE is not set";

  PhMediaDecoder decoder;
  ASSERT_TRUE(decoder.open(path, true, false)) << decoder.lastError();
  ASSERT_TRUE(decoder.info().hasVideo);

  double previous = -1.0;
  for (int i = 0; i < 8; ++i) {
    double pts = 0.0;
    const std::shared_ptr<PhImage> frame = decoder.readVideoFrame(&pts);
    ASSERT_NE(frame, nullptr) << "frame " << i;
    EXPECT_EQ(frame->format(), PhPixelFormat::RGBA8);
    EXPECT_EQ(frame->width(), decoder.info().width);
    EXPECT_EQ(frame->height(), decoder.info().height);
    EXPECT_GE(pts, previous);
    previous = pts;
  }
}

TEST(PhMediaDecoderTest, TheGpuFormIsTheSamePicture) {
  const char *path = testFile();
  if (!path)
    GTEST_SKIP() << "PH_MEDIA_TEST_FILE is not set";

  PhMediaDecoder pixels;
  ASSERT_TRUE(pixels.open(path, true, false)) << pixels.lastError();
  const std::shared_ptr<PhImage> rgba = pixels.readVideoFrame();
  ASSERT_NE(rgba, nullptr);

  PhMediaDecoder forGpu;
  forGpu.setAcceptCompressedVideo(true);
  ASSERT_TRUE(forGpu.open(path, true, false)) << forGpu.lastError();
  const std::shared_ptr<PhImage> frame = forGpu.readVideoFrame();
  ASSERT_NE(frame, nullptr);
  ASSERT_TRUE(PhImageOps::needsExpansion(frame->format()))
      << "a decoder hands a texture NV12 or blocks, not pixels";

  const std::shared_ptr<PhImage> expanded =
      PhImageOps::convert(*frame, PhPixelFormat::RGBA8);
  ASSERT_NE(expanded, nullptr);
  EXPECT_LT(meanDifference(*expanded, *rgba), 1.0);
}
