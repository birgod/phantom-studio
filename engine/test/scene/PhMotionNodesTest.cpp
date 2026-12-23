// The nodes that make numbers over time, and that keep or add up what came:
// LFO, Noise, Envelope, Integrate, Hold and Trail.

#include <core/PhColor.hpp>
#include <graph/PhChannels.hpp>
#include <graph/PhNumericValue.hpp>
#include <graph/nodes/channels/PhAnalyzeChannelsNode.hpp>
#include <graph/nodes/flow/PhManualTriggerNode.hpp>
#include <graph/nodes/math/PhIntegrateNode.hpp>
#include <graph/nodes/math/PhLfoNode.hpp>
#include <graph/nodes/math/PhNoiseNode.hpp>
#include <graph/nodes/math/PhValueNode.hpp>
#include <graph/nodes/time/PhEnvelopeNode.hpp>
#include <graph/nodes/time/PhHoldNode.hpp>
#include <graph/nodes/time/PhTrailNode.hpp>
#include <math/PhExpression.hpp>
#include <math/PhNoise.hpp>
#include <math/PhVector.hpp>
#include <ml/PhTensor.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include "PhGraphAssetsTest.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <string>
#include <vector>

namespace {

using Numbers = std::vector<double>;

PhVariant channels(PhChannels::Names names, Numbers values) {
  return PhVariant(std::make_shared<PhChannels>(
      std::make_shared<const PhChannels::Names>(std::move(names)),
      std::move(values)));
}

template <typename T> class PhMotionNodeTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    node = add<T>(scene);
  }

  void give(const char *input, PhVariant value) {
    node->findInput(input)->setValue(std::move(value));
  }
  void pulse(const char *input) { node->findInput(input)->receivePulse(); }
  void run(double seconds, double step = 0.01) {
    const int steps = static_cast<int>(std::lround(seconds / step));
    for (int i = 0; i < steps; ++i)
      scene.update(step);
  }
  const PhVariant &out(const char *output = "out") const {
    return node->findOutput(output)->value();
  }
  double number() const { return out().toReal(); }
  Numbers numbers(const char *output = "out") const {
    const auto read = PhNumericValue::from(out(output));
    return read ? read->numbers : Numbers{};
  }

  PhGraphScene scene;
  T *node = nullptr;
};

using PhLfoNodeTest = PhMotionNodeTest<PhLfoNode>;
using PhNoiseNodeTest = PhMotionNodeTest<PhNoiseNode>;
using PhEnvelopeNodeTest = PhMotionNodeTest<PhEnvelopeNode>;
using PhIntegrateNodeTest = PhMotionNodeTest<PhIntegrateNode>;
using PhHoldNodeTest = PhMotionNodeTest<PhHoldNode>;
using PhTrailNodeTest = PhMotionNodeTest<PhTrailNode>;

} // namespace

// LFO

TEST_F(PhLfoNodeTest, GoesRoundBetweenItsLowestAndItsHighest) {
  struct Case {
    PhSignalWaveform waveform;
    Numbers at; // after 0.1, 0.35, 0.6 and 0.85 of a turn
  };
  const double s = 0.5 * std::sin(0.2 * std::numbers::pi);
  const double c = 0.5 * std::cos(0.2 * std::numbers::pi);
  const std::vector<Case> cases = {
      {PhSignalWaveform::Sine, {0.5 + s, 0.5 + c, 0.5 - s, 0.5 - c}},
      {PhSignalWaveform::Triangle, {0.7, 0.8, 0.3, 0.2}},
      {PhSignalWaveform::Sawtooth, {0.1, 0.35, 0.6, 0.85}},
      {PhSignalWaveform::Square, {1.0, 0.0, 0.0, 0.0}}};
  node->setFrequency(0.5);
  node->setMinValue(10.0);
  node->setMaxValue(30.0);
  node->setPulseWidth(0.3);
  for (const Case &each : cases) {
    node->setWaveform(each.waveform);
    scene.start();
    run(0.2);
    for (size_t i = 0; i < each.at.size(); ++i) {
      EXPECT_NEAR(number(), 10.0 + 20.0 * each.at[i], 1e-9)
          << static_cast<int>(each.waveform) << " at " << i;
      run(0.5);
    }
    scene.stop();
  }
}

TEST_F(PhLfoNodeTest, IsTheSameWaveAtAnyFrameRate) {
  node->setFrequency(1.3);
  scene.start();
  run(3.0, 0.001);
  const double fine = number();
  scene.stop();
  scene.start();
  run(3.0, 0.1);
  EXPECT_NEAR(number(), fine, 1e-9);
  scene.stop();
}

TEST_F(PhLfoNodeTest, GoesOnFromWhereItIsAtAnotherFrequency) {
  node->setWaveform(PhSignalWaveform::Sawtooth);
  scene.start();
  run(0.4);
  node->setFrequency(0.1);
  run(0.01);
  EXPECT_NEAR(number(), 0.401, 1e-9);
  node->setFrequency(0.0);
  run(1.0);
  EXPECT_NEAR(number(), 0.401, 1e-9) << "and stands still at 0";
  scene.stop();
}

TEST_F(PhLfoNodeTest, IsResetByAPulseAndByStarting) {
  node->setWaveform(PhSignalWaveform::Sawtooth);
  node->setStartPhase(0.25);
  scene.start();
  run(0.3);
  EXPECT_NEAR(number(), 0.55, 1e-9);
  pulse("reset");
  run(0.01);
  EXPECT_NEAR(number(), 0.25, 1e-9) << "from the frame the pulse is in";
  run(0.1);
  EXPECT_NEAR(number(), 0.35, 1e-9);
  scene.stop();
  scene.start();
  run(0.01);
  EXPECT_NEAR(number(), 0.26, 1e-9);
  scene.stop();
}

TEST_F(PhLfoNodeTest, RunsAlongARowOfChannels) {
  node->setWaveform(PhSignalWaveform::Sawtooth);
  node->setCount(4);
  scene.start();
  run(0.8);
  const auto row = out().getAs<PhChannels>();
  ASSERT_NE(row, nullptr);
  EXPECT_EQ(*row->names(), (PhChannels::Names{"ch1", "ch2", "ch3", "ch4"}));
  const Numbers behind = {0.8, 0.55, 0.3, 0.05};
  for (size_t i = 0; i < behind.size(); ++i)
    EXPECT_NEAR(row->values()[i], behind[i], 1e-9);

  node->setSpread(0.0);
  run(0.01);
  for (const double each : numbers())
    EXPECT_NEAR(each, 0.81, 1e-9) << "all together";
  scene.stop();
}

TEST_F(PhLfoNodeTest, KeepsToWhatComesInAtPhase) {
  node->setWaveform(PhSignalWaveform::Sawtooth);
  node->setFrequency(0.0);
  give("phase", 3.25);
  scene.start();
  run(0.5);
  EXPECT_NEAR(number(), 0.25, 1e-9);
  give("phase", -0.25);
  run(0.01);
  EXPECT_NEAR(number(), 0.75, 1e-9) << "also backwards";

  node->setCount(5);
  give("phase", channels({"left", "right"}, {0.1, 1.6}));
  run(0.01);
  const auto each = out().getAs<PhChannels>();
  ASSERT_NE(each, nullptr);
  EXPECT_EQ(*each->names(), (PhChannels::Names{"left", "right"}));
  EXPECT_NEAR(each->values()[0], 0.1, 1e-9);
  EXPECT_NEAR(each->values()[1], 0.6, 1e-9);

  node->setCount(1);
  give("phase", std::numeric_limits<double>::quiet_NaN());
  run(0.01);
  EXPECT_NEAR(number(), 0.0, 1e-9) << "no place is none to add";
  scene.stop();
}

TEST_F(PhLfoNodeTest, ReachesAPinThatTakesANumber) {
  auto *value = add<PhValueNode>(scene);
  node->setCount(3);
  node->setSpread(0.0);
  PhGraphPort *pin = value->exposeProperty("value");
  ASSERT_NE(pin, nullptr);
  ASSERT_NE(scene.graph().connect(node->findOutput("out"), pin), nullptr);
  scene.start();
  run(0.1);
  EXPECT_NEAR(pin->value().toReal(), numbers().front(), 1e-9);
  scene.stop();
}

// Noise

TEST_F(PhNoiseNodeTest, WandersWithinItsRangeWithoutJumping) {
  node->setFrequency(2.0);
  node->setOctaves(4);
  node->setMinValue(-5.0);
  node->setMaxValue(5.0);
  scene.start();
  run(0.01);
  double last = number();
  double least = last;
  double most = last;
  for (int i = 0; i < 20000; ++i) {
    run(0.01);
    EXPECT_LE(std::abs(number() - last), 1.6);
    last = number();
    least = std::min(least, last);
    most = std::max(most, last);
  }
  EXPECT_GE(least, -5.0);
  EXPECT_LE(most, 5.0);
  EXPECT_LT(least, -2.5) << "and uses most of it";
  EXPECT_GT(most, 2.5);
  scene.stop();
}

TEST_F(PhNoiseNodeTest, GoesTheSameWayEveryTimeAndAtAnyFrameRate) {
  node->setOctaves(3);
  scene.start();
  run(4.7, 0.01);
  const double once = number();
  scene.stop();
  scene.start();
  run(4.7, 0.1);
  EXPECT_NEAR(number(), once, 1e-9);
  scene.stop();

  node->setSeed(1);
  scene.start();
  run(4.7, 0.1);
  EXPECT_GT(std::abs(number() - once), 1e-3) << "another seed, another way";
  scene.stop();
}

TEST_F(PhNoiseNodeTest, JumpsAndStaysWhenItIsNotSmooth) {
  node->setSmooth(false);
  node->setFrequency(4.0);
  scene.start();
  Numbers seen;
  for (int i = 0; i < 100; ++i) {
    // In the middle between two frames of the change.
    run(i == 0 ? 0.005 : 0.01, i == 0 ? 0.005 : 0.01);
    if (seen.empty() || seen.back() != number())
      seen.push_back(number());
  }
  EXPECT_EQ(seen.size(), 4u) << "four places in a second";
  scene.stop();
}

TEST_F(PhNoiseNodeTest, GivesChannelsThatHaveNothingToDoWithEachOther) {
  node->setCount(3);
  scene.start();
  Numbers sums(3);
  Numbers squares(3);
  Numbers products(3);
  constexpr int kSteps = 20000;
  for (int i = 0; i < kSteps; ++i) {
    run(0.1, 0.1);
    const Numbers at = numbers();
    ASSERT_EQ(at.size(), 3u);
    for (size_t c = 0; c < 3; ++c) {
      sums[c] += at[c];
      squares[c] += at[c] * at[c];
      products[c] += at[c] * at[(c + 1) % 3];
    }
  }
  for (size_t c = 0; c < 3; ++c) {
    const size_t next = (c + 1) % 3;
    const double mean = sums[c] / kSteps;
    const double nextMean = sums[next] / kSteps;
    EXPECT_NEAR(mean, 0.5, 0.03);
    const double spread = std::sqrt(squares[c] / kSteps - mean * mean);
    const double nextSpread =
        std::sqrt(squares[next] / kSteps - nextMean * nextMean);
    EXPECT_GT(spread, 0.15);
    EXPECT_NEAR((products[c] / kSteps - mean * nextMean) / spread / nextSpread,
                0.0, 0.1);
  }
  scene.stop();
}

TEST_F(PhNoiseNodeTest, IsNoiseOverWhatComesInWhenItStandsStill) {
  node->setFrequency(0.0);
  give("offset", 7.3);
  scene.start();
  run(1.0);
  const double there = number();
  give("offset", 8.0);
  run(0.01);
  EXPECT_NE(number(), there);
  give("offset", 7.3);
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), there);
  scene.stop();
}

TEST(PhNoiseTest, IsWhatAnExpressionGives) {
  // Files count on these staying what they were.
  EXPECT_NEAR(PhNoise::random(1.0), 0.5345422839126993, 1e-15);
  EXPECT_DOUBLE_EQ(PhNoise::random(-0.0), PhNoise::random(0.0));
  EXPECT_DOUBLE_EQ(PhNoise::smooth(3.0), PhNoise::random(3.0) * 2.0 - 1.0);
  EXPECT_NE(PhNoise::random(1.0, 1), PhNoise::random(1.0));
  const PhExpression noise("noise(x)");
  const PhExpression random("random(x)");
  for (const double x : {-2.5, 0.0, 0.4, 17.25}) {
    const std::vector<PhExpressionValue> given{
        PhExpressionValue::from(PhVariant(x)).value()};
    EXPECT_DOUBLE_EQ(noise.evaluate(given)->v[0], PhNoise::smooth(x));
    EXPECT_DOUBLE_EQ(random.evaluate(given)->v[0], PhNoise::random(x));
  }
}

// Envelope

TEST_F(PhEnvelopeNodeTest, RisesFallsToWhereItIsHeldAndGoesAway) {
  node->setAttack(0.2);
  node->setDecay(0.5);
  node->setSustain(0.6);
  node->setRelease(1.0);
  scene.start();
  run(0.5);
  EXPECT_DOUBLE_EQ(number(), 0.0);
  EXPECT_FALSE(node->needsGraphTick());

  give("gate", 1.0);
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), 0.0) << "from the frame the gate opens";
  EXPECT_TRUE(node->needsGraphTick());
  run(0.1);
  EXPECT_NEAR(number(), 0.5, 1e-9);
  run(0.1);
  EXPECT_NEAR(number(), 1.0, 1e-9);
  run(0.1);
  EXPECT_NEAR(number(), 0.6 + 0.4 * std::exp(-1.0), 1e-6);
  run(3.0);
  EXPECT_DOUBLE_EQ(number(), 0.6);
  EXPECT_FALSE(node->needsGraphTick());

  give("gate", 0.0);
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), 0.6);
  run(0.2);
  EXPECT_NEAR(number(), 0.6 * std::exp(-1.0), 1e-6);
  run(3.0);
  EXPECT_DOUBLE_EQ(number(), 0.0);
  EXPECT_FALSE(node->needsGraphTick());
  scene.stop();
}

TEST_F(PhEnvelopeNodeTest, HasTheSameShapeAtAnyFrameRate) {
  node->setAttack(0.13);
  node->setDecay(0.3);
  node->setSustain(0.4);
  Numbers ends;
  for (const double step : {0.001, 0.05, 0.25}) {
    give("gate", 0.0);
    scene.start();
    run(step, step);
    give("gate", 1.0);
    run(step, step);
    run(0.25, step);
    ends.push_back(number());
    scene.stop();
  }
  EXPECT_NEAR(ends[1], ends[0], 1e-9);
  EXPECT_NEAR(ends[2], ends[0], 1e-9) << "over two stages in one frame";
}

TEST_F(PhEnvelopeNodeTest, FlashesAtAPulse) {
  node->setAttack(0.0);
  node->setRelease(0.5);
  scene.start();
  run(0.1);
  pulse("trigger");
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), 1.0) << "all of it, for a frame at least";
  run(0.1);
  EXPECT_NEAR(number(), std::exp(-1.0), 1e-6);
  pulse("trigger");
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), 1.0);

  node->setAttack(0.1);
  run(2.0);
  pulse("trigger");
  run(0.06);
  EXPECT_NEAR(number(), 0.5, 1e-9) << "up though nothing holds it";
  scene.stop();
}

TEST_F(PhEnvelopeNodeTest, IsHeldByItsProperty) {
  node->setAttack(0.0);
  node->setDecay(0.0);
  node->setSustain(0.3);
  node->setHeld(true);
  scene.start();
  run(0.1);
  EXPECT_DOUBLE_EQ(number(), 0.3);
  node->setHeld(false);
  node->setRelease(0.0);
  run(0.02);
  EXPECT_DOUBLE_EQ(number(), 0.0);
  scene.stop();
}

TEST_F(PhEnvelopeNodeTest, IsOneForEachChannelOfTheGate) {
  node->setAttack(0.1);
  give("gate", channels({"c", "e"}, {0.0, 0.0}));
  scene.start();
  run(0.01);
  give("gate", channels({"c", "e"}, {0.0, 0.8}));
  run(0.06);
  const auto keys = out().getAs<PhChannels>();
  ASSERT_NE(keys, nullptr);
  EXPECT_DOUBLE_EQ(*keys->value("c"), 0.0);
  EXPECT_NEAR(*keys->value("e"), 0.5, 1e-9);
  give("gate", PhVariant(true));
  run(0.2);
  EXPECT_TRUE(out().isReal()) << "a truth value is one gate";
  EXPECT_GT(number(), 0.6);
  scene.stop();
}

// Integrate

TEST_F(PhIntegrateNodeTest, TurnsASpeedIntoAWay) {
  node->setStart(5.0);
  scene.start();
  run(0.1);
  EXPECT_DOUBLE_EQ(number(), 5.0) << "with nothing coming in";
  give("value", 0.0);
  run(0.1);
  give("value", 2.0);
  run(0.01);
  EXPECT_NEAR(number(), 5.01, 1e-9);
  run(1.0);
  EXPECT_NEAR(number(), 7.01, 1e-9);
  give("value", 0.0);
  run(0.01);
  EXPECT_NEAR(number(), 7.02, 1e-9) << "as long as it was held, in all";
  run(1.0);
  EXPECT_NEAR(number(), 7.02, 1e-9);
  scene.stop();
}

TEST_F(PhIntegrateNodeTest, AddsUpTheSameAtAnyFrameRate) {
  Numbers ends;
  for (const double step : {0.001, 0.1}) {
    give("value", 0.0);
    scene.start();
    const int steps = static_cast<int>(std::lround(2.0 / step));
    for (int i = 0; i <= steps; ++i) {
      give("value", i * step); // ever faster
      scene.update(i == 0 ? 0.0 : step);
    }
    ends.push_back(number());
    scene.stop();
  }
  EXPECT_NEAR(ends[0], 2.0, 1e-9);
  EXPECT_NEAR(ends[1], 2.0, 1e-9);
}

TEST_F(PhIntegrateNodeTest, StopsGoesRoundOrTurnsBackAtItsEnds) {
  struct Case {
    PhIntegrateLimit limit;
    double speed;
    double after; // of 2.5 s from 0.5, between 0 and 1
  };
  for (const Case &each :
       std::vector<Case>{{PhIntegrateLimit::None, 1.0, 3.0},
                         {PhIntegrateLimit::Clamp, 1.0, 1.0},
                         {PhIntegrateLimit::Clamp, -1.0, 0.0},
                         {PhIntegrateLimit::Loop, 1.1, 0.25},
                         {PhIntegrateLimit::Loop, -1.1, 0.75},
                         {PhIntegrateLimit::PingPong, 1.1, 0.75},
                         {PhIntegrateLimit::PingPong, -1.1, 0.25}}) {
    node->setLimit(each.limit);
    node->setStart(0.5);
    give("value", each.speed);
    scene.start();
    run(2.5);
    EXPECT_NEAR(number(), each.after, 1e-9)
        << static_cast<int>(each.limit) << " at " << each.speed;
    scene.stop();
  }

  node->setLimit(PhIntegrateLimit::Clamp);
  give("value", 1.0);
  scene.start();
  run(5.0);
  give("value", -1.0);
  run(0.21);
  EXPECT_NEAR(number(), 0.8, 0.011) << "back at once, however long it pushed";
  node->setMaxValue(0.0);
  node->setLimit(PhIntegrateLimit::Loop);
  run(0.1);
  EXPECT_DOUBLE_EQ(number(), 0.0) << "nowhere to go";
  scene.stop();
}

TEST_F(PhIntegrateNodeTest, AddsUpEachNumberAndIsReset) {
  give("value", PhVariant(std::make_shared<PhVector3f>(1.0f, -2.0f, 0.0f)));
  scene.start();
  run(0.5);
  const auto place = out().getAs<PhVector3f>();
  ASSERT_NE(place, nullptr);
  EXPECT_NEAR(place->x(), 0.5f, 1e-6);
  EXPECT_NEAR(place->y(), -1.0f, 1e-6);

  give("value", channels({"a", "b"}, {1.0, 2.0}));
  run(0.5);
  EXPECT_NEAR(numbers()[1], 1.0, 1e-9) << "something else starts anew";
  give("value",
       channels({"a", "b"}, {1.0, std::numeric_limits<double>::infinity()}));
  run(0.5);
  EXPECT_NEAR(numbers()[1], 2.0, 1e-9) << "goes on as it was";
  pulse("reset");
  run(0.01);
  EXPECT_DOUBLE_EQ(numbers()[0], 0.0);
  EXPECT_DOUBLE_EQ(numbers()[1], 0.0);
  scene.stop();
}

// Hold

TEST_F(PhHoldNodeTest, KeepsWhatThereWasAtTheLastSample) {
  auto *count = add<PhPulseCountNode>(scene);
  wire(scene, node, "sampled", count, "in");
  scene.start();
  run(0.01);
  EXPECT_FALSE(out().isValid());
  give("value", PhVariant("first"));
  run(0.01);
  EXPECT_EQ(out().toString(), "first") << "there is one from the start";
  give("value", PhVariant("second"));
  run(0.05);
  EXPECT_EQ(out().toString(), "first");
  pulse("sample");
  run(0.01);
  EXPECT_EQ(out().toString(), "second");
  run(0.05);
  EXPECT_DOUBLE_EQ(count->findOutput("count")->value().toReal(), 1.0);
  scene.stop();
}

TEST_F(PhHoldNodeTest, TakesItsPulseInTheFrameItIsSent) {
  auto *trigger = add<PhManualTriggerNode>(scene);
  wire(scene, trigger, "fired", node, "sample");
  give("value", 1.0);
  scene.start();
  run(0.05);
  give("value", 2.0);
  trigger->trigger("fired");
  EXPECT_DOUBLE_EQ(number(), 2.0);
  scene.stop();
}

TEST_F(PhHoldNodeTest, FollowsForAsLongAsItIsTold) {
  give("value", 1.0);
  scene.start();
  run(0.01);
  give("follow", PhVariant(true));
  for (const double value : {2.0, 3.0}) {
    give("value", value);
    run(0.01);
    EXPECT_DOUBLE_EQ(number(), value);
  }
  give("follow", PhVariant(false));
  give("value", 4.0);
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), 3.0);
  scene.stop();
}

// Trail

TEST_F(PhTrailNodeTest, IsTheLastWhileAsEvenlySpacedNumbers) {
  node->setSeconds(1.0);
  node->setSamples(5);
  for (const double step : {0.001, 0.1}) {
    scene.start();
    const int steps = static_cast<int>(std::lround(3.0 / step));
    for (int i = 1; i <= steps; ++i) {
      give("value", i * step);
      scene.update(step);
    }
    const auto line = out("samples").getAs<PhTensor>();
    ASSERT_NE(line, nullptr);
    EXPECT_EQ(line->shape(), (std::vector<int64_t>{5}));
    const Numbers at = numbers("samples");
    for (size_t i = 0; i < at.size(); ++i)
      EXPECT_NEAR(at[i], 2.0 + 0.25 * static_cast<double>(i), 1e-5) << step;
    scene.stop();
  }
}

TEST_F(PhTrailNodeTest, BeginsWithTheFirstValueAndRestsWhenAllIsTheSame) {
  node->setSamples(3);
  give("value", 4.0);
  scene.start();
  run(0.01);
  EXPECT_EQ(numbers("samples"), (Numbers{4.0, 4.0, 4.0}));
  const PhGraphPort *port = node->findOutput("samples");
  const uint64_t before = port->revision();
  run(2.0);
  EXPECT_EQ(port->revision(), before);

  give("value", 6.0);
  run(0.51);
  EXPECT_EQ(numbers("samples"), (Numbers{4.0, 6.0, 6.0}));
  run(1.0);
  EXPECT_EQ(numbers("samples"), (Numbers{6.0, 6.0, 6.0}));
  const uint64_t after = port->revision();
  run(1.0);
  EXPECT_EQ(port->revision(), after);

  node->setSeconds(0.0);
  give("value", 7.0);
  run(0.01);
  EXPECT_EQ(numbers("samples"), (Numbers{7.0, 7.0, 7.0})) << "also at once";
  node->setSamples(2);
  run(0.01);
  EXPECT_EQ(numbers("samples"), (Numbers{7.0, 7.0}));
  scene.stop();
}

TEST_F(PhTrailNodeTest, HasARowForEachSampleOfManyNumbers) {
  node->setSamples(4);
  give("value", channels({"a", "b"}, {1.0, 2.0}));
  scene.start();
  run(0.1);
  auto line = out("samples").getAs<PhTensor>();
  ASSERT_NE(line, nullptr);
  EXPECT_EQ(line->shape(), (std::vector<int64_t>{4, 2}));
  EXPECT_EQ(numbers("samples"), (Numbers{1, 2, 1, 2, 1, 2, 1, 2}));

  give("value", channels({"a", "b"}, {3.0, 4.0}));
  run(0.1);
  pulse("reset");
  run(0.01);
  EXPECT_EQ(numbers("samples"), (Numbers{3, 4, 3, 4, 3, 4, 3, 4}));
  give("value", PhVariant("a text"));
  run(0.01);
  EXPECT_FALSE(out("samples").isValid());
  scene.stop();
}

TEST_F(PhTrailNodeTest, GivesTheHighestOfTheLastWhile) {
  auto *analyze = add<PhAnalyzeChannelsNode>(scene);
  wire(scene, node, "samples", analyze,
       analyze->inputs().front()->name().c_str());
  node->setSamples(101);
  give("value", 0.0);
  scene.start();
  run(0.1);
  give("value", 9.0);
  run(0.05);
  give("value", 0.0);
  run(0.5);
  EXPECT_NEAR(analyze->findOutput("maximum")->value().toReal(), 9.0, 1e-5);
  run(1.0);
  EXPECT_NEAR(analyze->findOutput("maximum")->value().toReal(), 0.0, 1e-5);
  scene.stop();
}
