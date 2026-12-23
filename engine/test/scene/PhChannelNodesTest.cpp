// Channels: numbers with names on one wire, what they arrive as at every pin,
// the nodes that work on each of them, and Merge, Select, Rename and Analyze.

#include <core/PhColor.hpp>
#include <graph/PhChannels.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/PhNumericValue.hpp>
#include <graph/nodes/channels/PhAnalyzeChannelsNode.hpp>
#include <graph/nodes/channels/PhMergeChannelsNode.hpp>
#include <graph/nodes/channels/PhRenameChannelsNode.hpp>
#include <graph/nodes/channels/PhSelectChannelsNode.hpp>
#include <graph/nodes/flow/PhChangedNode.hpp>
#include <graph/nodes/math/PhClampNode.hpp>
#include <graph/nodes/math/PhLerpNode.hpp>
#include <graph/nodes/math/PhMapNode.hpp>
#include <graph/nodes/math/PhMathNode.hpp>
#include <graph/nodes/math/PhOneEuroNode.hpp>
#include <graph/nodes/math/PhRateNode.hpp>
#include <graph/nodes/math/PhSmoothNode.hpp>
#include <graph/nodes/math/PhSpringNode.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>
#include <ml/PhTensor.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include "PhGraphAssetsTest.hpp"

#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace {

using Names = PhChannels::Names;
using Numbers = std::vector<double>;
using List = std::vector<PhVariant>;
using Object = std::map<std::string, PhVariant>;

PhVariant channels(Names names, Numbers values) {
  return PhVariant(std::make_shared<PhChannels>(
      std::make_shared<const Names>(std::move(names)), std::move(values)));
}
PhVariant tensor(const std::vector<float> &values) {
  return PhVariant(PhTensor::fromFloats({static_cast<int64_t>(values.size())},
                                        values.data()));
}
Names namesOf(const PhVariant &value) {
  const auto held = value.getAs<PhChannels>();
  return held ? *held->names() : Names{"not channels"};
}
// Of whatever has numbers.
Numbers numbersOf(const PhVariant &value) {
  const auto numbers = PhNumericValue::from(value);
  return numbers ? numbers->numbers : Numbers{};
}

// Something that puts a value on a wire of a type, and something that takes it.
class PhGivingNode : public PhGraphNode {
public:
  PhGivingNode() {
    setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
    addOutput("any", "any");
    addOutput("channels", "channels");
    addOutput("tensor", "tensor");
  }
  void process() override {
    for (PhGraphPort *port : outputs())
      port->setValue(value);
  }
  PhVariant value;
};
class PhTakingNode : public PhGraphNode {
public:
  PhTakingNode() {
    setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
    for (const char *type :
         {"number", "string", "json", "tensor", "vec2", "vec3", "any"})
      addInput(type, type);
  }
  void process() override { ++runs; }
  int runs = 0;
};

class PhChannelNodesTest : public PhGraphAssetsTest {
protected:
  PhGraphScene scene;

  // What `node` gives for the inputs that are there, by its own process().
  static PhVariant given(PhGraphNode &node,
                         const std::map<std::string, PhVariant> &inputs,
                         const char *output = "out") {
    for (const auto &[name, value] : inputs)
      node.findInput(name)->setValue(value);
    node.process();
    return node.findOutput(output)->value();
  }
};

PH_REGISTRATION {
  PhType<PhGivingNode>("TestGivingNode").constructor<>().base<PhGraphNode>();
  PhType<PhTakingNode>("TestTakingNode").constructor<>().base<PhGraphNode>();
}

} // namespace

// What was there before channels

TEST_F(PhChannelNodesTest, SingleNumbersGiveWhatTheyAlwaysGave) {
  using Operation = PhMathNode::Operation;
  const std::vector<std::pair<Operation, double>> answers = {
      {Operation::Add, 9.5},       {Operation::Subtract, 5.5},
      {Operation::Multiply, 15.0}, {Operation::Divide, 3.75},
      {Operation::Modulo, 1.5},    {Operation::Power, 56.25},
      {Operation::Min, 2.0},       {Operation::Max, 7.5},
      {Operation::BitAnd, 2.0},    {Operation::BitOr, 7.0},
      {Operation::BitXor, 5.0},    {Operation::BitShift, 28.0}};
  PhMathNode math;
  for (const auto &[operation, answer] : answers) {
    math.setOperation(operation);
    const PhVariant out = given(math, {{"a", 7.5}, {"b", 2.0}});
    EXPECT_TRUE(out.isReal());
    EXPECT_DOUBLE_EQ(out.toReal(), answer);
  }
  math.setOperation(Operation::Divide);
  EXPECT_DOUBLE_EQ(given(math, {{"b", 0.0}}).toReal(), 0.0);
  EXPECT_DOUBLE_EQ(
      given(math, {{"a", PhVariant(true)}, {"b", PhVariant("4")}}).toReal(),
      PhVariant(true).toReal() / PhVariant("4").toReal());

  PhMathNode empty;
  EXPECT_DOUBLE_EQ(given(empty, {}).toReal(), 0.0) << "nothing wired is 0";

  PhMapNode map;
  map.setInMax(4.0);
  map.setOutMin(10.0);
  map.setOutMax(20.0);
  EXPECT_DOUBLE_EQ(given(map, {{"x", 1.0}}).toReal(), 12.5);
  PhClampNode clamp;
  EXPECT_DOUBLE_EQ(given(clamp, {{"x", 3.0}}).toReal(), 1.0);
  PhLerpNode lerp;
  EXPECT_DOUBLE_EQ(given(lerp, {{"a", 2.0}, {"b", 4.0}, {"t", 0.25}}).toReal(),
                   2.5);
  PhOneEuroNode euro;
  const PhVariant steady = given(euro, {{"value", 0.3}});
  EXPECT_TRUE(steady.isReal());
  EXPECT_FLOAT_EQ(static_cast<float>(steady.toReal()), 0.3f);
}

// The same to each

TEST_F(PhChannelNodesTest, ANumberGoesWithEveryChannel) {
  PhMathNode math;
  math.setOperation(PhMathNode::Operation::Multiply);
  const PhVariant faders = channels({"low", "high"}, {0.25, 0.5});
  PhVariant out = given(math, {{"a", faders}, {"b", 2.0}});
  EXPECT_EQ(namesOf(out), (Names{"low", "high"}));
  EXPECT_EQ(numbersOf(out), (Numbers{0.5, 1.0}));

  math.setOperation(PhMathNode::Operation::Subtract);
  out = given(math, {{"a", 1.0}, {"b", faders}});
  EXPECT_EQ(namesOf(out), (Names{"low", "high"}));
  EXPECT_EQ(numbersOf(out), (Numbers{0.75, 0.5}));

  // A master fader chosen from the others is a number like any other.
  out = given(math, {{"a", channels({"master"}, {1.0})}, {"b", faders}});
  EXPECT_EQ(numbersOf(out), (Numbers{0.75, 0.5}));
}

TEST_F(PhChannelNodesTest, ChannelsGoTogetherByPositionOrByName) {
  PhMathNode math;
  const PhVariant a = channels({"x", "y", "z"}, {1, 2, 3});
  const PhVariant b = channels({"z", "x"}, {10, 20});
  PhVariant out = given(math, {{"a", a}, {"b", b}});
  EXPECT_EQ(namesOf(out), (Names{"x", "y", "z"}));
  EXPECT_EQ(numbersOf(out), (Numbers{11, 22, 3})) << "z has none to go with";

  math.setMatch(PhChannelMatch::Name);
  out = given(math, {});
  EXPECT_EQ(numbersOf(out), (Numbers{21, 2, 13}));
  // One name is one channel, not all of them.
  out = given(math, {{"b", channels({"y"}, {5})}});
  EXPECT_EQ(numbersOf(out), (Numbers{1, 7, 3}));
  // A vector's are x, y and z.
  out = given(math, {{"b", PhVariant(std::make_shared<PhVector2f>(4, 5))}});
  EXPECT_EQ(numbersOf(out), (Numbers{5, 7, 3}));

  PhLerpNode lerp;
  out =
      given(lerp, {{"a", a}, {"b", 11.0}, {"t", channels({"p", "q"}, {1, 0})}});
  EXPECT_EQ(numbersOf(out), (Numbers{11, 2, 3}));
}

TEST_F(PhChannelNodesTest, WhatGoesInComesOutAsTheSame) {
  PhMapNode map;
  map.setOutMax(10.0);
  PhVariant out =
      given(map, {{"x", PhVariant(std::make_shared<PhVector3f>(1, 2, 3))}});
  ASSERT_TRUE(out.getAs<PhVector3f>());
  EXPECT_FLOAT_EQ(out.getAs<PhVector3f>()->z(), 30.0f);

  PhClampNode clamp;
  out = given(
      clamp,
      {{"x", PhVariant(std::make_shared<PhColor>(2.0f, 0.5f, -1.0f, 1.0f))}});
  ASSERT_TRUE(out.getAs<PhColor>());
  EXPECT_FLOAT_EQ(out.getAs<PhColor>()->r, 1.0f);
  EXPECT_FLOAT_EQ(out.getAs<PhColor>()->b, 0.0f);

  const float landmarks[] = {1, 2, 3, 4, 5, 6};
  out = given(map, {{"x", PhVariant(PhTensor::fromFloats({3, 2}, landmarks))}});
  const auto same = out.getAs<PhTensor>();
  ASSERT_TRUE(same);
  EXPECT_EQ(same->shape(), (std::vector<int64_t>{3, 2}));
  EXPECT_FLOAT_EQ(same->floatData()[5], 60.0f);

  auto levels =
      std::make_shared<PhTensor>(std::vector<int64_t>{2}, PhTensorDType::UInt8);
  levels->data()[0] = 255;
  levels->data()[1] = 3;
  out = given(map, {{"x", PhVariant(levels)}});
  EXPECT_EQ(numbersOf(out), (Numbers{2550, 30}));

  out = given(map,
              {{"x", PhVariant(std::make_shared<List>(List{1, 2, 3, 4, 5}))}});
  ASSERT_TRUE(out.getAs<List>());
  EXPECT_DOUBLE_EQ(out.getAs<List>()->at(4).toReal(), 50.0);
  out = given(map, {{"x", PhVariant(std::make_shared<Object>(
                              Object{{"a", 1}, {"b", 2.5}}))}});
  ASSERT_TRUE(out.getAs<Object>());
  EXPECT_DOUBLE_EQ(out.getAs<Object>()->at("b").toReal(), 25.0);
}

TEST_F(PhChannelNodesTest, SmoothSpringAndRateFollowEachChannel) {
  auto *smooth = add<PhSmoothNode>(scene);
  auto *spring = add<PhSpringNode>(scene);
  auto *rate = add<PhRateNode>(scene);
  auto *alone = add<PhSmoothNode>(scene);
  const auto give = [&](double a, double b) {
    for (PhGraphNode *node :
         {(PhGraphNode *)smooth, (PhGraphNode *)spring, (PhGraphNode *)rate})
      node->findInput("value")->setValue(channels({"a", "b"}, {a, b}));
    alone->findInput("value")->setValue(b);
  };
  give(0, 0);
  scene.start();
  scene.update(0.01);
  give(1, 10);
  for (int i = 0; i < 5; ++i)
    scene.update(0.01);
  const PhVariant &out = smooth->findOutput("out")->value();
  EXPECT_EQ(namesOf(out), (Names{"a", "b"}));
  EXPECT_NEAR(numbersOf(out)[1], alone->findOutput("out")->value().toReal(),
              1e-9)
      << "as it would alone";
  EXPECT_NEAR(numbersOf(out)[0] * 10, numbersOf(out)[1], 1e-9);
  EXPECT_TRUE(smooth->needsGraphTick());
  EXPECT_NEAR(numbersOf(rate->findOutput("rate")->value())[1], 200.0, 1.0)
      << "10 in the 0.05 s there have been";
  for (int i = 0; i < 1000; ++i)
    scene.update(0.01);
  EXPECT_EQ(numbersOf(smooth->findOutput("out")->value()), (Numbers{1, 10}));
  EXPECT_EQ(numbersOf(spring->findOutput("out")->value()), (Numbers{1, 10}));
  EXPECT_FALSE(smooth->needsGraphTick());

  // One more channel: there is nowhere it comes from.
  for (PhGraphNode *node : {(PhGraphNode *)smooth, (PhGraphNode *)spring})
    node->findInput("value")->setValue(channels({"a", "b", "c"}, {5, 6, 7}));
  scene.update(0.01);
  EXPECT_EQ(numbersOf(smooth->findOutput("out")->value()), (Numbers{5, 6, 7}));
  EXPECT_EQ(numbersOf(spring->findOutput("out")->value()), (Numbers{5, 6, 7}));
  scene.stop();
}

TEST_F(PhChannelNodesTest, OneEuroSteadiesEachChannel) {
  PhOneEuroNode euro;
  euro.setMinCutoff(0.001f);
  euro.setBeta(0.0f);
  given(euro,
        {{"value", channels({"a", "b", "c", "d", "e"}, {0, 1, 2, 3, 4})}});
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  const PhVariant out = given(
      euro, {{"value", channels({"a", "b", "c", "d", "e"}, {1, 2, 3, 4, 5})}});
  ASSERT_EQ(numbersOf(out).size(), 5u);
  for (size_t i = 0; i < 5; ++i)
    EXPECT_NEAR(numbersOf(out)[i], static_cast<double>(i), 0.1);
  EXPECT_EQ(numbersOf(given(euro, {{"value", tensor({7, 8})}})),
            (Numbers{7, 8}))
      << "others start over";

  // The two ways of writing one rotation are no move.
  const auto turned = [](float sign) {
    return PhVariant(
        std::make_shared<PhQuaternionf>(sign * 0.6f, 0.0f, 0.0f, sign * 0.8f));
  };
  given(euro, {{"value", turned(1)}});
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  const auto q = given(euro, {{"value", turned(-1)}}).getAs<PhQuaternionf>();
  ASSERT_TRUE(q);
  EXPECT_NEAR(std::abs(q->w()), 0.6f, 1e-4f);
}

// On a wire

TEST_F(PhChannelNodesTest, NumbersConnectAndArriveAsThePinReadsThem) {
  auto *giving = add<PhGivingNode>(scene);
  auto *taking = add<PhTakingNode>(scene);
  auto *math = add<PhMathNode>(scene);
  for (const char *type : {"number", "json", "tensor", "vec2", "vec3", "any"})
    wire(scene, giving, "channels", taking, type);
  wire(scene, giving, "any", taking, "string");
  wire(scene, giving, "tensor", math, "a");
  EXPECT_FALSE(PhGraphContainer::canConnect(giving->findOutput("channels"),
                                            taking->findInput("string")));

  giving->value = channels({"b", "a", "c", "d"}, {0.5, 2, 3, 4});
  scene.start();
  scene.update(0.01);
  const auto at = [&](const char *pin) {
    return taking->findInput(pin)->value();
  };
  EXPECT_DOUBLE_EQ(at("number").toReal(), 0.5);
  ASSERT_TRUE(at("json").getAs<Object>());
  EXPECT_DOUBLE_EQ(at("json").getAs<Object>()->at("a").toReal(), 2.0);
  ASSERT_TRUE(at("tensor").getAs<PhTensor>());
  EXPECT_EQ(at("tensor").getAs<PhTensor>()->elementCount(), 4);
  ASSERT_TRUE(at("vec3").getAs<PhVector3f>());
  EXPECT_FLOAT_EQ(at("vec3").getAs<PhVector3f>()->z(), 3.0f);
  EXPECT_TRUE(at("vec2").getAs<PhVector2f>());
  EXPECT_TRUE(at("any").getAs<PhChannels>());
  EXPECT_EQ(at("string").toString(), phValueText(giving->value));
  EXPECT_LT(at("string").toString().find("\"b\""),
            at("string").toString().find("\"a\""))
      << "in their order: " << at("string").toString();
  EXPECT_EQ(numbersOf(math->findOutput("out")->value()),
            (Numbers{0.5, 2, 3, 4}));

  // The same numbers made anew are no news.
  const int runs = taking->runs;
  scene.update(0.01);
  giving->value = channels({"b", "a", "c", "d"}, {0.5, 2, 3, 4});
  scene.update(0.01);
  EXPECT_EQ(taking->runs, runs);
  giving->value = channels({"b", "a", "c", "d"}, {0.5, 2, 3, 5});
  scene.update(0.01);
  EXPECT_EQ(taking->runs, runs + 1);

  giving->value = PhVariant(1.5);
  scene.update(0.01);
  EXPECT_DOUBLE_EQ(at("number").toReal(), 1.5);
  EXPECT_DOUBLE_EQ(at("json").toReal(), 1.5);
  scene.stop();
}

TEST_F(PhChannelNodesTest, AGraphOfNumbersFromBeforeOpensWithItsWires) {
  {
    auto *math = add<PhMathNode>(scene);
    auto *map = add<PhMapNode>(scene);
    // As they were written to files.
    for (PhGraphNode *node : {(PhGraphNode *)math, (PhGraphNode *)map})
      for (PhGraphPort *port : node->allPorts())
        port->setDataType("number");
    wire(scene, math, "out", map, "x");
  }
  const std::string file = (root / "old.scene").string();
  ASSERT_TRUE(scene.saveToFile(file));
  PhGraphScene opened;
  ASSERT_TRUE(opened.loadFromFile(file));
  ASSERT_EQ(opened.graph().connections().size(), 1u);
  const auto *wire = opened.graph().connections().front();
  ASSERT_TRUE(wire->fromPort() && wire->toPort());
  EXPECT_EQ(wire->toPort()->dataType(), "channels");
  EXPECT_TRUE(PhGraphContainer::canConnect(wire->fromPort(), wire->toPort()));
}

TEST_F(PhChannelNodesTest, ChangedKnowsChannelsByTheirNumbersAndNames) {
  PhChangedNode changed;
  const auto pulses = [&] { return changed.findOutput("changed")->revision(); };
  given(changed, {{"value", channels({"a", "b"}, {1, 2})}}, "value");
  given(changed, {{"value", channels({"a", "b"}, {1, 2})}}, "value");
  EXPECT_EQ(pulses(), 0u);
  given(changed, {{"value", channels({"a", "b"}, {1, 3})}}, "value");
  EXPECT_EQ(pulses(), 1u);
  given(changed, {{"value", channels({"a", "c"}, {1, 3})}}, "value");
  EXPECT_EQ(pulses(), 2u);
}

// Merge

TEST_F(PhChannelNodesTest, MergeNamesWhatHasNoNames) {
  PhMergeChannelsNode merge;
  merge.setInputNames("speed, position dmx, mixer mixer");
  ASSERT_EQ(merge.inputs().size(), 4u) << "one pin for a name";
  const PhVariant out =
      given(merge, {{"speed", 3.0},
                    {"position", PhVariant(std::make_shared<PhVector2f>(1, 2))},
                    {"dmx", tensor({0.5f, 0.25f})},
                    {"mixer", channels({"low", "speed"}, {7, 8})}});
  EXPECT_EQ(namesOf(out), (Names{"speed", "position.x", "position.y", "dmx1",
                                 "dmx2", "low", "speed_2"}));
  EXPECT_EQ(numbersOf(out), (Numbers{3, 1, 2, 0.5, 0.25, 7, 8}));
  EXPECT_FALSE(merge.status().severity == PhSeverity::Error);

  given(merge, {{"speed", PhVariant("fast")}});
  EXPECT_EQ(merge.status().message, "speed is not numbers");
}

TEST_F(PhChannelNodesTest, MergeKeepsTheWiresOfTheInputsThatStay) {
  auto *math = add<PhMathNode>(scene);
  auto *merge = add<PhMergeChannelsNode>(scene);
  wire(scene, math, "out", merge, "in2");
  merge->setInputNames("first, in2, last");
  ASSERT_EQ(scene.graph().connections().size(), 1u);
  EXPECT_EQ(merge->inputs()[1]->name(), "in2");
  EXPECT_EQ(scene.graph().connections().front()->toPort(), merge->inputs()[1]);

  const std::string file = (root / "merge.scene").string();
  ASSERT_TRUE(scene.saveToFile(file));
  PhGraphScene opened;
  ASSERT_TRUE(opened.loadFromFile(file));
  auto *again = opened.graph().findNode(merge->id());
  ASSERT_TRUE(again);
  ASSERT_EQ(again->inputs().size(), 3u);
  EXPECT_EQ(again->inputs()[0]->name(), "first");
  ASSERT_EQ(opened.graph().connections().size(), 1u);
  EXPECT_EQ(opened.graph().connections().front()->toPort(),
            again->findInput("in2"));
}

// Select

TEST_F(PhChannelNodesTest, SelectChoosesByNameInTheOrderAskedFor) {
  PhSelectChannelsNode select;
  const PhVariant all = channels(
      {"fader1", "fader2", "fader12", "master", "mute"}, {1, 2, 12, 9, 0});
  const auto chosen = [&](const char *words) {
    select.setChannels(words);
    return namesOf(given(select, {{"in", all}}));
  };
  EXPECT_EQ(chosen("*").size(), 5u);
  EXPECT_EQ(chosen("master fader*"),
            (Names{"master", "fader1", "fader2", "fader12"}));
  EXPECT_EQ(chosen("fader[1-2]"), (Names{"fader1", "fader2"}));
  EXPECT_EQ(chosen("fader?, m*, !mute"), (Names{"fader1", "fader2", "master"}));
  EXPECT_EQ(chosen("!fader*"), (Names{"master", "mute"}));
  EXPECT_EQ(numbersOf(select.findOutput("out")->value()), (Numbers{9, 0}));
  EXPECT_NE(select.status().severity, PhSeverity::Warning);

  EXPECT_EQ(chosen("master solo"), (Names{"master"}));
  EXPECT_EQ(select.status().message, "No channel is named solo");

  // Its numbers follow without another look at the names.
  select.setChannels("fader2");
  given(select, {{"in", all}});
  EXPECT_EQ(numbersOf(given(select,
                            {{"in", channels({"fader1", "fader2"}, {5, 6})}})),
            (Numbers{6}));

  select.setChannels("ch[2-3]");
  EXPECT_EQ(numbersOf(given(select, {{"in", tensor({4, 5, 6, 7})}})),
            (Numbers{5, 6}))
      << "what has no names is ch1, ch2 ...";
  EXPECT_FALSE(given(select, {{"in", PhVariant("text")}}).isValid());
  EXPECT_EQ(select.status().severity, PhSeverity::Error);
}

TEST(PhChannelPattern, AnyCharacterIsOneOfAnyLength) {
  EXPECT_TRUE(PhChannelPattern("音量?").match("音量左"));
  EXPECT_FALSE(PhChannelPattern("音量?").match("音量左右"));
  EXPECT_FALSE(PhChannelPattern("a[1-3]").match("a13"));
  EXPECT_FALSE(PhChannelPattern("a[1-3]").match("a"));
  EXPECT_TRUE(PhChannelPattern("a[3-1]b").match("a02b"));
  EXPECT_TRUE(PhChannelPattern("a[x]").match("a[x]")) << "as it is written";
  EXPECT_FALSE(PhChannelPattern("").match("a"));
  EXPECT_EQ(PhChannelPattern("*/*_?").match("left/arm_x"),
            (std::vector<std::string>{"left", "arm", "x"}));
}

// Rename

TEST_F(PhChannelNodesTest, RenameCarriesOverWhatTheStarsStoodFor) {
  PhRenameChannelsNode rename;
  rename.setFrom("ch[1-2] ch*");
  rename.setTo("fader* knob/*");
  PhVariant out = given(rename, {{"in", tensor({1, 2, 3})}});
  EXPECT_EQ(namesOf(out), (Names{"fader1", "fader2", "knob/3"}));
  EXPECT_EQ(numbersOf(out), (Numbers{1, 2, 3}));

  rename.setFrom("ch1, ch2");
  rename.setTo("level");
  EXPECT_EQ(namesOf(given(rename, {})), (Names{"level", "level_2", "ch3"}));
  rename.setFrom("ch9");
  EXPECT_EQ(namesOf(given(rename, {})), (Names{"ch1", "ch2", "ch3"}));
  EXPECT_EQ(rename.status().message, "No channel is named ch9");
}

// Analyze

TEST_F(PhChannelNodesTest, AnalyzeSaysWhatTheyAreTogether) {
  PhAnalyzeChannelsNode analyze;
  given(analyze,
        {{"in", channels({"a", "b", "c", "d"}, {-1, 5, std::nan(""), 2})}},
        "count");
  const auto out = [&](const char *name) {
    return analyze.findOutput(name)->value();
  };
  EXPECT_DOUBLE_EQ(out("average").toReal(), 2.0);
  EXPECT_DOUBLE_EQ(out("minimum").toReal(), -1.0);
  EXPECT_DOUBLE_EQ(out("maximum").toReal(), 5.0);
  EXPECT_DOUBLE_EQ(out("sum").toReal(), 6.0);
  EXPECT_EQ(out("count").toInteger(), 3);
  EXPECT_EQ(out("highest").toString(), "b");
  given(analyze, {{"in", PhVariant()}}, "count");
  EXPECT_EQ(out("count").toInteger(), 0);
  EXPECT_EQ(out("highest").toString(), "");
}
