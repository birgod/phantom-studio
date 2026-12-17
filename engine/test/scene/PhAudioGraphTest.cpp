#include <audio/PhAudioBuffer.hpp>
#include <core/PhTensor.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/audio/PhAudioGainNode.hpp>
#include <graph/nodes/audio/PhAudioLevelNode.hpp>
#include <graph/nodes/audio/PhMicrophoneNode.hpp>
#include <graph/nodes/ml/PhAudioToTensorNode.hpp>
#include <resource/audio/PhMicrophoneResource.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <cmath>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

namespace {

std::shared_ptr<PhAudioBuffer> constantBlock(float amplitude, int frames,
                                             int channels) {
  std::vector<float> samples(static_cast<size_t>(frames) * channels, amplitude);
  return std::make_shared<PhAudioBuffer>(std::move(samples), channels, 48000);
}

} // namespace

TEST(PhAudioBufferTest, ReportsFramesAndDuration) {
  auto block = constantBlock(0.25f, 480, 2);
  EXPECT_TRUE(block->isValid());
  EXPECT_EQ(block->frameCount(), 480);
  EXPECT_EQ(block->channels(), 2);
  EXPECT_NEAR(block->duration(), 0.01, 1e-9); // 480 / 48000
}

TEST(PhAudioGraphTest, LevelNodeMeasuresRmsAndPeak) {
  PhGraphScene scene;
  auto *level = static_cast<PhAudioLevelNode *>(
      scene.graph().addNode(std::make_shared<PhAudioLevelNode>()));

  level->getInputs()[0]->setValue(PhVariant(constantBlock(0.5f, 256, 2)));
  level->process();

  // Constant 0.5 amplitude => rms == peak == 0.5.
  EXPECT_NEAR(level->getOutputs()[0]->value().toDouble(), 0.5, 1e-4);
  EXPECT_NEAR(level->getOutputs()[1]->value().toDouble(), 0.5, 1e-4);
}

TEST(PhAudioGraphTest, PeakHoldDecaysOnSilence) {
  PhGraphScene scene;
  auto *level = static_cast<PhAudioLevelNode *>(
      scene.graph().addNode(std::make_shared<PhAudioLevelNode>()));
  level->setDecay(0.5f);

  level->getInputs()[0]->setValue(PhVariant(constantBlock(0.8f, 128, 2)));
  level->process();
  const double loudPeak = level->getOutputs()[1]->value().toDouble();
  EXPECT_NEAR(loudPeak, 0.8, 1e-4);

  // Silence: rms drops immediately, peak-hold decays by the decay factor.
  level->getInputs()[0]->setValue(PhVariant(constantBlock(0.0f, 128, 2)));
  level->process();
  EXPECT_NEAR(level->getOutputs()[0]->value().toDouble(), 0.0, 1e-6);
  EXPECT_NEAR(level->getOutputs()[1]->value().toDouble(), 0.4, 1e-4); // 0.8*0.5
}

TEST(PhAudioGraphTest, LevelNodeHandlesMissingInput) {
  PhGraphScene scene;
  auto *level = static_cast<PhAudioLevelNode *>(
      scene.graph().addNode(std::make_shared<PhAudioLevelNode>()));

  level->process(); // no input connected / no value
  EXPECT_NEAR(level->getOutputs()[0]->value().toDouble(), 0.0, 1e-6);
  EXPECT_NEAR(level->getOutputs()[1]->value().toDouble(), 0.0, 1e-6);
}

TEST(PhAudioGraphTest, GainScalesSamples) {
  PhGraphScene scene;
  auto *gain = static_cast<PhAudioGainNode *>(
      scene.graph().addNode(std::make_shared<PhAudioGainNode>()));
  gain->setGain(2.0f);

  gain->getInputs()[0]->setValue(PhVariant(constantBlock(0.3f, 64, 2)));
  gain->process();

  auto out = gain->getOutputs()[0]->value().getAs<PhAudioBuffer>();
  ASSERT_TRUE(out && out->isValid());
  EXPECT_EQ(out->frameCount(), 64);
  EXPECT_NEAR(out->samples()[0], 0.6f, 1e-4);
}

TEST(PhAudioGraphTest, MicrophoneResourceNullModeSafe) {
  // Not enabled: no device open, nothing to drain (headless-safe contract).
  auto mic = std::make_shared<PhMicrophoneResource>();
  EXPECT_FALSE(mic->isCapturing());
  EXPECT_EQ(mic->acquireAudioBuffer(), nullptr);
}

TEST(PhAudioGraphTest, MicrophoneNodeWithoutDeviceEmitsEmpty) {
  PhGraphScene scene;
  auto *mic = static_cast<PhMicrophoneNode *>(
      scene.graph().addNode(std::make_shared<PhMicrophoneNode>()));

  mic->process(); // no microphone referenced
  EXPECT_FALSE(mic->getOutputs()[0]->value().getAs<PhAudioBuffer>());
  EXPECT_FALSE(mic->getOutputs()[1]->value().toBool());
}

TEST(PhAudioGraphTest, ToTensorInterleavedAndPlanar) {
  PhGraphScene scene;
  auto *toTensor = static_cast<PhAudioToTensorNode *>(
      scene.graph().addNode(std::make_shared<PhAudioToTensorNode>()));

  // 2 frames x 2 channels: [f0c0, f0c1, f1c0, f1c1]
  std::vector<float> s{1.0f, 2.0f, 3.0f, 4.0f};
  auto block = std::make_shared<PhAudioBuffer>(s, 2, 48000);

  toTensor->getInputs()[0]->setValue(PhVariant(block));
  toTensor->process();
  auto interleaved = toTensor->getOutputs()[0]->value().getAs<PhTensor>();
  ASSERT_TRUE(interleaved);
  EXPECT_EQ(interleaved->shape(), (std::vector<int64_t>{2, 2})); // [frames, ch]
  EXPECT_FLOAT_EQ(interleaved->floatData()[1], 2.0f);

  toTensor->setPlanar(true);
  toTensor->getInputs()[0]->setValue(PhVariant(block));
  toTensor->process();
  auto planar = toTensor->getOutputs()[0]->value().getAs<PhTensor>();
  ASSERT_TRUE(planar);
  EXPECT_EQ(planar->shape(), (std::vector<int64_t>{2, 2})); // [ch, frames]
  // channel 0 = frames 0,1 = {1,3}; channel 1 = {2,4}
  EXPECT_FLOAT_EQ(planar->floatData()[0], 1.0f);
  EXPECT_FLOAT_EQ(planar->floatData()[1], 3.0f);
  EXPECT_FLOAT_EQ(planar->floatData()[2], 2.0f);
  EXPECT_FLOAT_EQ(planar->floatData()[3], 4.0f);
}
