#include "PhCvCannyNode.hpp"
#include "PhCvGaussianBlurNode.hpp"
#include "PhCvImage.hpp"
#include "PhCvThresholdNode.hpp"
#include <PhGraphPort.hpp>
#include <PhImage.hpp>
#include <gtest/gtest.h>
#include <memory>

namespace {

// Run a single-input/single-output image node and return its output image.
std::shared_ptr<PhImage> runNode(PhGraphNode &node,
                                 std::shared_ptr<PhImage> input) {
  node.getInputs()[0]->setValue(PhVariant(std::move(input)));
  node.process();
  return node.getOutputs()[0]->value().getAs<PhImage>();
}

} // namespace

TEST(PhCvAdapterTest, RoundTripRgba) {
  auto img = std::make_shared<PhImage>(5, 3, PhPixelFormat::RGBA8);
  img->fill(10, 20, 30, 40);
  img->setPixel(2, 1, PhColor(1.0f, 0.0f, 0.0f, 1.0f));

  cv::Mat mat = PhCv::toMat(*img);
  ASSERT_FALSE(mat.empty());
  EXPECT_EQ(mat.cols, 5);
  EXPECT_EQ(mat.rows, 3);
  EXPECT_EQ(mat.channels(), 4);

  auto back = PhCv::toImage(mat);
  ASSERT_TRUE(back && back->isValid());
  EXPECT_EQ(back->width(), 5);
  EXPECT_EQ(back->height(), 3);
  EXPECT_EQ(back->format(), PhPixelFormat::RGBA8);
  const PhColor px = back->getPixel(2, 1);
  EXPECT_NEAR(px.r, 1.0f, 0.01f);
}

TEST(PhCvAdapterTest, FloatFormatRejected) {
  PhImage img(4, 4, PhPixelFormat::RGBA32F);
  EXPECT_TRUE(PhCv::toMat(img).empty());
}

TEST(PhCvNodeTest, GaussianBlurPreservesShape) {
  auto img = std::make_shared<PhImage>(16, 12, PhPixelFormat::RGBA8);
  img->fill(0, 0, 0, 255);
  img->setPixel(8, 6, PhColor(1.0f, 1.0f, 1.0f, 1.0f));

  PhCvGaussianBlurNode node;
  node.setKernelSize(5);
  auto out = runNode(node, img);

  ASSERT_TRUE(out && out->isValid());
  EXPECT_EQ(out->width(), 16);
  EXPECT_EQ(out->height(), 12);
  EXPECT_EQ(out->format(), PhPixelFormat::RGBA8);
  // The white dot's energy spreads to neighbours.
  EXPECT_GT(out->getPixel(7, 6).r, 0.0f);
}

TEST(PhCvNodeTest, GaussianBlurForcesOddKernel) {
  auto img = std::make_shared<PhImage>(8, 8, PhPixelFormat::RGBA8);
  img->fill(50, 50, 50, 255);

  PhCvGaussianBlurNode node;
  node.setKernelSize(4); // even -> node bumps to 5, must not throw
  auto out = runNode(node, img);
  ASSERT_TRUE(out && out->isValid());
}

TEST(PhCvNodeTest, CannyOutputsSingleChannelEdges) {
  // Left half black, right half white -> a vertical edge.
  auto img = std::make_shared<PhImage>(20, 10, PhPixelFormat::RGBA8);
  for (int y = 0; y < 10; ++y)
    for (int x = 0; x < 20; ++x)
      img->setPixel(x, y,
                    x < 10 ? PhColor(0.0f, 0.0f, 0.0f, 1.0f)
                           : PhColor(1.0f, 1.0f, 1.0f, 1.0f));

  PhCvCannyNode node;
  auto out = runNode(node, img);

  ASSERT_TRUE(out && out->isValid());
  EXPECT_EQ(out->format(), PhPixelFormat::R8);
  EXPECT_EQ(out->width(), 20);

  // Some edge pixel should be lit.
  bool anyEdge = false;
  for (int y = 0; y < 10 && !anyEdge; ++y)
    for (int x = 0; x < 20; ++x)
      if (out->getPixel(x, y).r > 0.5f) {
        anyEdge = true;
        break;
      }
  EXPECT_TRUE(anyEdge);
}

TEST(PhCvNodeTest, ThresholdBinarizes) {
  auto img = std::make_shared<PhImage>(4, 1, PhPixelFormat::RGBA8);
  img->setPixel(0, 0, PhColor(0.1f, 0.1f, 0.1f, 1.0f));
  img->setPixel(1, 0, PhColor(0.2f, 0.2f, 0.2f, 1.0f));
  img->setPixel(2, 0, PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  img->setPixel(3, 0, PhColor(0.9f, 0.9f, 0.9f, 1.0f));

  PhCvThresholdNode node;
  node.setThreshold(128.0);
  node.setMaxValue(255.0);
  auto out = runNode(node, img);

  ASSERT_TRUE(out && out->isValid());
  EXPECT_EQ(out->format(), PhPixelFormat::R8);
  EXPECT_LT(out->getPixel(0, 0).r, 0.5f); // below threshold -> 0
  EXPECT_GT(out->getPixel(3, 0).r, 0.5f); // above threshold -> max
}

TEST(PhCvNodeTest, NullInputYieldsNoOutput) {
  PhCvGaussianBlurNode node;
  node.process();
  EXPECT_EQ(node.getOutputs()[0]->value().getAs<PhImage>(), nullptr);
}
