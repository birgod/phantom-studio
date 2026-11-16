#include "core/PhTensor.hpp"

#include "core/PhImage.hpp"
#include "core/PhTensorOps.hpp"

#include <gtest/gtest.h>

TEST(PhTensorTest, ConstructsDenseBuffer) {
  PhTensor t({1, 3, 4, 4}, PhTensorDType::Float32);
  EXPECT_TRUE(t.isValid());
  EXPECT_EQ(t.rank(), 4u);
  EXPECT_EQ(t.elementCount(), 48);
  EXPECT_EQ(t.totalBytes(), 48u * sizeof(float));
  ASSERT_NE(t.floatData(), nullptr);
  t.fill(2.5f);
  EXPECT_FLOAT_EQ(t.floatData()[0], 2.5f);
  EXPECT_FLOAT_EQ(t.floatData()[47], 2.5f);
}

TEST(PhTensorTest, DTypeSizes) {
  EXPECT_EQ(phDTypeSize(PhTensorDType::Float32), 4u);
  EXPECT_EQ(phDTypeSize(PhTensorDType::Int64), 8u);
  EXPECT_EQ(phDTypeSize(PhTensorDType::UInt8), 1u);
  EXPECT_EQ(PhTensor({2, 2}, PhTensorDType::UInt8).floatData(), nullptr);
}

TEST(PhTensorTest, ImageToTensorNCHW) {
  PhImage img(2, 2, PhPixelFormat::RGBA8);
  img.fill(255, 0, 0, 255); // red

  PhTensorOps::ImageToTensorParams p;
  p.channels = 3;
  p.layout = PhTensorLayout::NCHW;
  auto t = PhTensorOps::imageToTensor(img, p);
  ASSERT_TRUE(t && t->isValid());
  ASSERT_EQ(t->rank(), 4u);
  EXPECT_EQ(t->dim(0), 1);
  EXPECT_EQ(t->dim(1), 3);
  EXPECT_EQ(t->dim(2), 2);
  EXPECT_EQ(t->dim(3), 2);
  const float *d = t->floatData();
  // R plane (channel 0) is 1.0, G/B planes 0.0.
  EXPECT_NEAR(d[0], 1.0f, 0.01f);
  EXPECT_NEAR(d[4], 0.0f, 0.01f); // G plane start
  EXPECT_NEAR(d[8], 0.0f, 0.01f); // B plane start
}

TEST(PhTensorTest, ImageTensorRoundTrip) {
  PhImage img(3, 2, PhPixelFormat::RGBA8);
  img.fill(10, 128, 200, 255);
  auto t = PhTensorOps::imageToTensor(img, {});
  ASSERT_TRUE(t);
  auto back = PhTensorOps::tensorToImage(*t, {});
  ASSERT_TRUE(back && back->isValid());
  EXPECT_EQ(back->width(), 3);
  EXPECT_EQ(back->height(), 2);
  const PhColor px = back->getPixel(1, 1);
  EXPECT_NEAR(px.r, PhColor::byteToFloat(10), 0.02f);
  EXPECT_NEAR(px.g, PhColor::byteToFloat(128), 0.02f);
  EXPECT_NEAR(px.b, PhColor::byteToFloat(200), 0.02f);
}

TEST(PhTensorTest, ReshapePreservesData) {
  float vals[6] = {1, 2, 3, 4, 5, 6};
  auto t = PhTensor::fromFloats({2, 3}, vals);
  auto r = PhTensorOps::reshape(*t, {3, 2});
  ASSERT_TRUE(r);
  EXPECT_EQ(r->dim(0), 3);
  EXPECT_EQ(r->dim(1), 2);
  EXPECT_FLOAT_EQ(r->floatData()[5], 6.0f);
  // Mismatched element count -> null.
  EXPECT_EQ(PhTensorOps::reshape(*t, {2, 2}), nullptr);
}

TEST(PhTensorTest, ArgmaxAndSoftmax) {
  float vals[4] = {0.1f, 2.0f, 0.3f, 1.0f};
  auto t = PhTensor::fromFloats({1, 4}, vals);
  EXPECT_EQ(PhTensorOps::argmax(*t), 1);

  auto sm = PhTensorOps::softmax(*t);
  ASSERT_TRUE(sm);
  float sum = 0.0f;
  for (int i = 0; i < 4; ++i)
    sum += sm->floatData()[i];
  EXPECT_NEAR(sum, 1.0f, 1e-4f);
  EXPECT_EQ(PhTensorOps::argmax(*sm), 1); // argmax preserved
}

TEST(PhTensorTest, TopK) {
  float vals[5] = {5, 1, 4, 2, 3};
  auto t = PhTensor::fromFloats({5}, vals);
  auto top = PhTensorOps::topK(*t, 2);
  ASSERT_EQ(top.size(), 2u);
  EXPECT_EQ(top[0].index, 0);
  EXPECT_FLOAT_EQ(top[0].score, 5.0f);
  EXPECT_EQ(top[1].index, 2);
  EXPECT_FLOAT_EQ(top[1].score, 4.0f);
}
