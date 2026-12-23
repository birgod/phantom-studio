// Pictures that are heard and sounds that are seen: what a pixel is worth, what
// is drawn where, and the one read back from the other.

#include <audio/dsp/PhAudioChain.hpp>
#include <audio/dsp/PhAudioLending.hpp>
#include <core/PhImage.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/nodes/signal/PhSignalChannelNodes.hpp>
#include <graph/nodes/signal/PhSignalImageNodes.hpp>
#include <graph/nodes/signal/PhSignalOperatorNodes.hpp>
#include <graph/nodes/signal/PhSignalOscillatorNode.hpp>
#include <graph/nodes/signal/PhSignalOutputNode.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <numbers>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kRate = 48000;

// Plays the numbers it is given, one a sample, and then the last.
class Source : public PhSignalGraphNode {
public:
  std::shared_ptr<std::vector<float>> numbers =
      std::make_shared<std::vector<float>>(1, 0.0f);

  Source() { addSignalOutput("out"); }
  // As many channels as asked for, each half as loud as the one before.
  int channels = 1;
  int outputChannels(int, int) const override { return channels; }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    struct Processor : PhAudioProcessor {
      std::shared_ptr<std::vector<float>> numbers;
      size_t at = 0;
      void process(const PhAudioProcessBlock &block) override {
        for (int f = 0; f < block.frames; ++f, ++at)
          for (int c = 0; c < block.outputChannels; ++c)
            block.output[c][f] =
                std::ldexp((*numbers)[std::min(at, numbers->size() - 1)], -c);
      }
      void takeOver(PhAudioProcessor &previous) override {
        if (auto *from = dynamic_cast<Processor *>(&previous))
          at = from->at;
      }
    };
    auto processor = std::make_unique<Processor>();
    processor->numbers = numbers;
    return processor;
  }
};

struct Patch {
  PhGraphContainer container;
  std::unique_ptr<PhAudioChain> chain;

  template <typename T> T *add() {
    auto node = std::make_shared<T>();
    T *raw = node.get();
    container.addNode(std::move(node));
    return raw;
  }
  Source *source(std::vector<float> numbers) {
    auto *source = add<Source>();
    *source->numbers = std::move(numbers);
    return source;
  }
  void wire(PhGraphNode *from, const char *output, PhGraphNode *to,
            const char *input) {
    ASSERT_NE(container.connect(from->findOutput(output), to->findInput(input)),
              nullptr)
        << output << " to " << input;
  }
  void compile() {
    PhAudioProcessSetup setup;
    setup.sampleRate = kRate;
    PhSignalChainBuild build = phBuildSignalChain(container, setup);
    ASSERT_TRUE(build.error.empty()) << build.error;
    if (chain)
      build.chain->takeOver(*chain);
    chain = std::move(build.chain);
  }
  // The left channel of it.
  std::vector<float> play(int frames) {
    if (!chain)
      compile();
    std::vector<float> io(static_cast<size_t>(frames) * 2);
    chain->processInterleaved(io.data(), 2, frames);
    std::vector<float> heard;
    for (size_t i = 0; i < io.size(); i += 2)
      heard.push_back(io[i]);
    return heard;
  }
};

std::shared_ptr<PhImage> picture(int width, int height, PhPixelFormat format,
                                 std::vector<uint8_t> bytes) {
  auto image = std::make_shared<PhImage>(width, height, format);
  EXPECT_EQ(image->totalBytes(), bytes.size());
  std::memcpy(image->data(), bytes.data(), bytes.size());
  return image;
}

std::shared_ptr<PhImage> imageOf(PhSignalToImageNode *node) {
  node->process();
  return node->findOutput("image")->value().getAs<PhImage>();
}
// The red of a row, or what is there of a picture of floats.
std::vector<int> rowOf(const PhImage &image, int y) {
  std::vector<int> row;
  for (int x = 0; x < image.width(); ++x)
    row.push_back(image.data()[(y * image.width() + x) * 4]);
  return row;
}

} // namespace

TEST(PhAudioLendingTest, WhatIsLentStaysWhileItIsRead) {
  PhAudioLending<int> shelf;
  EXPECT_EQ(shelf.borrow().get(), nullptr);
  auto first = std::make_shared<const int>(1);
  const std::weak_ptr<const int> old = first;
  ASSERT_TRUE(shelf.put(std::move(first)));
  {
    const auto loan = shelf.borrow();
    ASSERT_NE(loan.get(), nullptr);
    for (int i = 2; i < 20; ++i)
      ASSERT_TRUE(shelf.put(std::make_shared<const int>(i)));
    EXPECT_EQ(*loan.get(), 1);
    EXPECT_EQ(*shelf.borrow().get(), 19);
    EXPECT_FALSE(old.expired());
  }
  shelf.put(std::make_shared<const int>(20));
  EXPECT_TRUE(old.expired()) << "nobody has it, and it is gone";
}

TEST(PhAudioLendingTest, ManyReadWhileOneWrites) {
  PhAudioLending<std::vector<int>> shelf;
  std::atomic<bool> stops{false};
  std::atomic<int> torn{0};
  std::vector<std::thread> readers;
  for (int i = 0; i < 3; ++i)
    readers.emplace_back([&] {
      while (!stops) {
        const auto loan = shelf.borrow();
        if (const auto *held = loan.get())
          for (const int one : *held)
            if (one != held->front())
              ++torn;
      }
    });
  for (int i = 0; i < 20000; ++i)
    shelf.put(std::make_shared<const std::vector<int>>(64, i));
  stops = true;
  for (std::thread &reader : readers)
    reader.join();
  EXPECT_EQ(torn, 0);
}

TEST(PhSignalImageTest, APictureIsReadWhereItIsAsked) {
  Patch patch;
  auto *read = patch.add<PhSignalImageNode>();
  read->setSmooth(false);
  read->setBipolar(false);
  // Red, green; blue, white.
  read->findInput("image")->setValue(
      PhVariant(picture(2, 2, PhPixelFormat::RGB8,
                        {255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255})));
  const std::vector<float> xs(4096, 0.75f);
  patch.wire(patch.source(xs), "out", read, "x");
  patch.wire(patch.source({0.0f}), "out", read, "y");
  auto *out = patch.add<PhSignalOutputNode>();
  patch.wire(read, "green", out, "in");
  read->process();
  EXPECT_EQ(read->status().severity, PhSeverity::Ok);
  EXPECT_NEAR(patch.play(4000).back(), 1.0f, 1e-4f);
  // The property is added to what is wired.
  read->setX(-0.5f);
  EXPECT_NEAR(patch.play(4000).back(), 0.0f, 1e-3f);
  read->setX(0.0f);
  read->setY(1.0f);
  EXPECT_NEAR(patch.play(4000).back(), 1.0f, 1e-3f) << "white has all of them";
}

TEST(PhSignalImageTest, ARowIsAWaveform) {
  Patch patch;
  auto *read = patch.add<PhSignalImageNode>();
  std::vector<uint8_t> bytes;
  for (int y = 0; y < 2; ++y)
    for (int x = 0; x < 64; ++x)
      bytes.push_back(static_cast<uint8_t>(std::lround(
          127.5 + (y == 0 ? 127.5 : 0.0) *
                      std::sin(2.0 * std::numbers::pi * x / 64.0))));
  read->findInput("image")->setValue(
      PhVariant(picture(64, 2, PhPixelFormat::R8, bytes)));
  auto *phasor = patch.add<PhSignalPhasorNode>();
  phasor->setFrequency(480.0f);
  patch.wire(phasor, "out", read, "x");
  patch.wire(read, "brightness", patch.add<PhSignalOutputNode>(), "in");
  read->process();
  patch.play(4800);
  auto heard = patch.play(1000);
  for (int f = 0; f < 1000; ++f)
    ASSERT_NEAR(heard[static_cast<size_t>(f)],
                std::sin(2.0 * std::numbers::pi * f / 100.0), 0.02)
        << f;
  // Halfway to the next row it is half as loud.
  read->setY(0.5f);
  patch.play(9600);
  heard = patch.play(1000);
  EXPECT_NEAR(*std::ranges::max_element(heard), 0.5f, 0.02f);
}

TEST(PhSignalImageTest, TheNextPictureComesWithoutAClick) {
  Patch patch;
  auto *read = patch.add<PhSignalImageNode>();
  patch.wire(read, "red", patch.add<PhSignalOutputNode>(), "in");
  const auto show = [&](uint8_t level) {
    read->findInput("image")->setValue(
        PhVariant(picture(1, 1, PhPixelFormat::R8, {level})));
    read->process();
  };
  EXPECT_EQ(patch.play(100).back(), 0.0f) << "there is none yet";
  EXPECT_EQ(read->status().severity, PhSeverity::Info);
  float last = 0.0f;
  for (const uint8_t level : {255, 0, 255, 0}) {
    show(level);
    for (const float now : patch.play(2400)) {
      ASSERT_LT(std::abs(now - last), 0.02f);
      last = now;
    }
    EXPECT_NEAR(last, level == 0 ? -1.0f : 1.0f, 1e-3f);
  }
  // Taken away it is silent, and says why.
  read->findInput("image")->setValue(PhVariant());
  read->process();
  EXPECT_EQ(read->status().severity, PhSeverity::Info);
  EXPECT_NEAR(patch.play(4800).back(), 0.0f, 1e-4f);
}

TEST(PhSignalImageTest, ASoundFillsThePictureRowByRow) {
  Patch patch;
  auto *draw = patch.add<PhSignalToImageNode>();
  draw->setImageWidth(4);
  draw->setImageHeight(3);
  patch.wire(patch.source({-1.0f, 0.0f, 1.0f, 1.0f, 1.0f, -1.0f}), "out", draw,
             "in");
  draw->startNode();
  patch.play(6);
  const auto image = imageOf(draw);
  ASSERT_TRUE(image);
  EXPECT_EQ(image->format(), PhPixelFormat::RGBA8);
  EXPECT_EQ(rowOf(*image, 0), (std::vector<int>{0, 128, 255, 255}));
  EXPECT_EQ(rowOf(*image, 1), (std::vector<int>{255, 0, 0, 0}));
  EXPECT_EQ(imageOf(draw), image) << "nothing new, so the same";

  // The newest row is the lowest.
  draw->setScroll(true);
  patch.play(3); // black, black, and the next row begins
  const auto rolled = imageOf(draw);
  EXPECT_EQ(rowOf(*rolled, 0), (std::vector<int>{0, 128, 255, 255}));
  EXPECT_EQ(rowOf(*rolled, 1), (std::vector<int>{255, 0, 0, 0}));
  patch.play(4);
  EXPECT_EQ(rowOf(*imageOf(draw), 0), (std::vector<int>{255, 0, 0, 0}));

  draw->findInput("clear")->setValue(PhVariant(1));
  EXPECT_EQ(rowOf(*imageOf(draw), 0), (std::vector<int>{0, 0, 0, 0}));
}

TEST(PhSignalImageTest, TwoSoundsDrawAFigure) {
  Patch patch;
  auto *draw = patch.add<PhSignalToImageNode>();
  draw->setImageWidth(5);
  draw->setImageHeight(5);
  // From one corner to the other, in two points.
  patch.wire(patch.source({0.0f, 1.0f}), "out", draw, "x");
  patch.wire(patch.source({0.0f, 1.0f}), "out", draw, "y");
  draw->startNode();
  patch.play(2);
  auto image = imageOf(draw);
  for (int y = 0; y < 5; ++y)
    for (int x = 0; x < 5; ++x)
      EXPECT_EQ(rowOf(*image, y)[static_cast<size_t>(x)], x == y ? 255 : 0)
          << x << ", " << y;
  // The pen rests in the corner, and the rest fades.
  draw->setFade(0.01f);
  patch.play(480);
  image = imageOf(draw);
  EXPECT_NEAR(rowOf(*image, 0)[0], 255.0 / std::numbers::e, 2.0);
  patch.play(48000);
  image = imageOf(draw);
  EXPECT_EQ(rowOf(*image, 0)[0], 0);
}

TEST(PhSignalImageTest, WhatIsDrawnIsReadBack) {
  // Its rows are one turn each of a tone that gets louder.
  Patch patch;
  auto *phasor = patch.add<PhSignalPhasorNode>();
  phasor->setFrequency(375.0f); // 128 samples
  auto *tone = patch.add<PhSignalOscillatorNode>();
  tone->setFrequency(375.0f);
  tone->setAmplitude(0.5f);
  auto *draw = patch.add<PhSignalToImageNode>();
  draw->setImageWidth(128);
  draw->setImageHeight(8);
  draw->setPrecise(true);
  patch.wire(phasor, "out", draw, "x");
  patch.wire(tone, "out", draw, "in");
  draw->startNode();
  patch.play(128 * 12);
  const auto image = imageOf(draw);
  ASSERT_TRUE(image);
  EXPECT_EQ(image->format(), PhPixelFormat::R32F);

  Patch other;
  auto *read = other.add<PhSignalImageNode>();
  read->findInput("image")->setValue(PhVariant(image));
  read->setY(0.5f);
  auto *again = other.add<PhSignalPhasorNode>();
  again->setFrequency(375.0f);
  other.wire(again, "out", read, "x");
  other.wire(read, "brightness", other.add<PhSignalOutputNode>(), "in");
  read->process();
  other.play(128 * 40);
  const auto heard = other.play(128);
  for (int f = 0; f < 128; ++f)
    ASSERT_NEAR(heard[static_cast<size_t>(f)],
                0.5 * std::sin(2.0 * std::numbers::pi * f / 128.0), 0.03)
        << f;
}

TEST(PhSignalImageTest, AnEditLeavesTheDrawingAsItIs) {
  Patch patch;
  auto *draw = patch.add<PhSignalToImageNode>();
  draw->setImageWidth(4);
  draw->setImageHeight(2);
  patch.wire(patch.source({1, 1, 1, 1, 1, 1, -1, -1}), "out", draw, "in");
  draw->startNode();
  patch.play(6);
  patch.compile();
  patch.play(2);
  const auto image = imageOf(draw);
  EXPECT_EQ(rowOf(*image, 0), (std::vector<int>{255, 255, 255, 255}));
  EXPECT_EQ(rowOf(*image, 1), (std::vector<int>{255, 255, 0, 0}));
  // Another size is another picture.
  draw->setImageWidth(3);
  patch.compile();
  patch.play(3);
  EXPECT_EQ(imageOf(draw)->width(), 3);
}

TEST(PhSignalImageTest, ThreeChannelsAreColours) {
  Patch patch;
  auto *draw = patch.add<PhSignalToImageNode>();
  draw->setImageWidth(2);
  draw->setImageHeight(2);
  draw->setBipolar(false);
  auto *source = patch.source({1.0f});
  source->channels = 3;
  patch.wire(source, "out", draw, "in");
  draw->startNode();
  patch.play(1);
  auto image = imageOf(draw);
  const uint8_t *pixel = image->data();
  EXPECT_EQ(pixel[0], 255);
  EXPECT_EQ(pixel[1], 128);
  EXPECT_EQ(pixel[2], 64);
  EXPECT_EQ(pixel[3], 255);
  EXPECT_EQ(pixel[4], 0) << "not drawn yet";
  draw->setPrecise(true);
  patch.compile();
  patch.play(1);
  image = imageOf(draw);
  ASSERT_EQ(image->format(), PhPixelFormat::RGBA32F);
  float green = 0.0f;
  std::memcpy(&green, image->data() + sizeof(float), sizeof(float));
  EXPECT_EQ(green, 0.5f);
}

TEST(PhSignalImageTest, ARowTakesAsLongAsItIsTold) {
  Patch patch;
  auto *draw = patch.add<PhSignalToImageNode>();
  draw->setImageWidth(8);
  draw->setImageHeight(4);
  draw->setDuration(0.01f); // 480 samples
  patch.wire(patch.source({1.0f}), "out", draw, "in");
  draw->startNode();
  patch.play(480 + 240);
  const auto image = imageOf(draw);
  EXPECT_EQ(rowOf(*image, 0), std::vector<int>(8, 255));
  EXPECT_EQ(rowOf(*image, 1),
            (std::vector<int>{255, 255, 255, 255, 0, 0, 0, 0}));
  EXPECT_EQ(rowOf(*image, 2), std::vector<int>(8, 0));
}

TEST(PhSignalImageTest, APhasorPutsATurnIntoEachRow) {
  Patch patch;
  auto *phasor = patch.add<PhSignalPhasorNode>();
  phasor->setFrequency(480.0f); // 100 samples
  auto *draw = patch.add<PhSignalToImageNode>();
  draw->setImageWidth(100);
  draw->setImageHeight(8);
  patch.wire(phasor, "out", draw, "x");
  patch.wire(patch.source({1.0f}), "out", draw, "in");
  draw->startNode();
  patch.play(250);
  const auto image = imageOf(draw);
  EXPECT_EQ(rowOf(*image, 0)[50], 255);
  EXPECT_EQ(rowOf(*image, 1)[90], 255);
  EXPECT_EQ(rowOf(*image, 2)[20], 255);
  EXPECT_EQ(rowOf(*image, 2)[80], 0);
  EXPECT_EQ(rowOf(*image, 3)[20], 0);
}

TEST(PhSignalImageTest, NumbersThatAreNoneAreNotDrawn) {
  Patch patch;
  auto *draw = patch.add<PhSignalToImageNode>();
  draw->setImageWidth(4);
  draw->setImageHeight(4);
  auto *bad = patch.source({NAN, INFINITY, -INFINITY, 0.0f});
  patch.wire(bad, "out", draw, "x");
  patch.wire(bad, "out", draw, "y");
  draw->startNode();
  patch.play(8);
  EXPECT_EQ(rowOf(*imageOf(draw), 0), (std::vector<int>{255, 0, 0, 0}));

  Patch other;
  auto *read = other.add<PhSignalImageNode>();
  read->findInput("image")->setValue(
      PhVariant(picture(1, 1, PhPixelFormat::R8, {255})));
  read->process();
  other.wire(other.source({NAN, INFINITY, 0.0f}), "out", read, "x");
  other.wire(read, "red", other.add<PhSignalOutputNode>(), "in");
  for (const float one : other.play(4800))
    ASSERT_TRUE(std::isfinite(one));
}
