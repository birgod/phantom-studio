// Lists, dictionaries, texts, tables, and counting and chance: what each node
// makes of what it is given.

#include <asset/PhAssetServer.hpp>
#include <audio/PhAudioBuffer.hpp>
#include <core/PhCharset.hpp>
#include <core/PhCodePoints.hpp>
#include <core/PhColor.hpp>
#include <core/PhDateTime.hpp>
#include <core/PhPointCloud.hpp>
#include <graph/PhChannels.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/PhListValue.hpp>
#include <graph/nodes/audio/PhAudioListNodes.hpp>
#include <graph/nodes/data/PhDictionaryNodes.hpp>
#include <graph/nodes/data/PhListNodes.hpp>
#include <graph/nodes/data/PhReadFeedNode.hpp>
#include <graph/nodes/data/PhTableNodes.hpp>
#include <graph/nodes/flow/PhChangedNode.hpp>
#include <graph/nodes/flow/PhCounterNode.hpp>
#include <graph/nodes/flow/PhRepeatNode.hpp>
#include <graph/nodes/math/PhChanceNodes.hpp>
#include <graph/nodes/points/PhPointsSourceNodes.hpp>
#include <graph/nodes/text/PhScrambleTextNode.hpp>
#include <graph/nodes/text/PhTextNodes.hpp>
#include <resource/control/PhTableResource.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhGraphAssetsTest.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

constexpr double kStep = 1.0 / 60.0;

PhVariant json(const std::string &text) {
  const auto value = phValueFromJson(text);
  EXPECT_TRUE(value) << text;
  return value.value_or(PhVariant());
}
PhVariant text(const std::string &value) { return PhVariant(value); }

// As JSON, 2.0 as 2: which of the two a number is held as is no matter here.
PhVariant whole(const PhVariant &value) {
  if (value.isNumeric() && value.toReal() == std::floor(value.toReal()))
    return PhVariant(static_cast<int64_t>(value.toReal()));
  if (const auto list = value.getAs<PhValueList>()) {
    PhValueList items;
    for (const PhVariant &item : *list)
      items.push_back(whole(item));
    return phListValue(std::move(items));
  }
  if (const auto object = value.getAs<PhValueObject>()) {
    PhValueObject members;
    for (const auto &[name, member] : *object)
      members[name] = whole(member);
    return phObjectValue(std::move(members));
  }
  return value;
}
std::string shown(const PhVariant &value) { return phValueJson(whole(value)); }

// Gives what it is wired to a pulse, as a button does.
struct Pulser : PhGraphNode {
  Pulser() { addExecOutput("out"); }
};
struct Button {
  PhGraphScene &scene;
  PhGraphNode *node = add<Pulser>(scene);
  Button(PhGraphScene &in, PhGraphNode *to, const char *pin) : scene(in) {
    wire(in, node, "out", to, pin);
  }
  void press() {
    node->trigger("out");
    scene.update(kStep);
  }
};

// One node on its own, worked out when asked.
template <typename T> struct Of {
  T node;
  Of &set(const char *pin, const PhVariant &value) {
    EXPECT_NE(node.findInput(pin), nullptr) << pin;
    if (auto *input = node.findInput(pin))
      input->setValue(value);
    return *this;
  }
  PhVariant value(const char *pin) {
    node.process();
    const auto *output = node.findOutput(pin);
    EXPECT_NE(output, nullptr) << pin;
    return output ? output->value() : PhVariant();
  }
  std::string operator[](const char *pin) { return shown(value(pin)); }
};

class PhDataNodesTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    table = std::make_shared<PhTableResource>();
    table->setTable("name, x, y\ndoor, 0, 2\nwindow, 2, 4\n\"a, b\", 4, \n");
  }
  static int countOf(const PhGraphNode *counter) {
    const PhVariant &count = counter->findOutput("count")->value();
    return count.isValid() ? static_cast<int>(count.toReal()) : 0;
  }
  std::shared_ptr<PhTableResource> table;
};

} // namespace

// --- Values ------------------------------------------------------------------

TEST_F(PhDataNodesTest, ValuesAreComparedWhateverHoldsThem) {
  EXPECT_TRUE(phSameValue(PhVariant(int64_t{1}), 1.0));
  EXPECT_FALSE(phSameValue(1.0, text("1")));
  EXPECT_FALSE(phSameValue(1.0, json("[1]")));
  EXPECT_TRUE(phSameValue(json(R"({"a":[1,2]})"), json(R"({"a":[1.0,2]})")));
  EXPECT_FALSE(phSameValue(json(R"({"a":1})"), json(R"({"a":1,"b":2})")));
  EXPECT_TRUE(phSameValue(json("[1,2]"), json("[1.05,2]"), 0.1));
  EXPECT_TRUE(phSameValue({}, {}));
  EXPECT_FALSE(phSameValue({}, 0.0));
  EXPECT_TRUE(phSameValue(json("[1,2,3,4,5]"), json("[1,2.0,3,4,5]")));
  EXPECT_FALSE(phSameValue(json("[1,2,3,4,5]"), json("[1,2,3,4,5,6]")));
  EXPECT_TRUE(phCompareValues(json("[2,1]"), json("[10]")) < 0);
  EXPECT_TRUE(phCompareValues(json("[2]"), json("[2,0]")) < 0);
}

TEST_F(PhDataNodesTest, APathPutsAValueInANewValue) {
  const PhVariant before = json(R"({"a":{"b":[1,2]}})");
  EXPECT_EQ(shown(*phValueWith(before, "a.b[1]", 5.0)),
            shown(json(R"({"a":{"b":[1,5]}})")));
  EXPECT_EQ(shown(*phValueWith(before, "a.b[2]", 5.0)),
            shown(json(R"({"a":{"b":[1,2,5]}})")));
  EXPECT_EQ(shown(*phValueWith({}, "x.y", 1.0)),
            shown(json(R"({"x":{"y":1}})")));
  EXPECT_FALSE(phValueWith(before, "a.b[9]", 5.0));
  EXPECT_FALSE(phValueWith(before, "a.b[0].c", 5.0)) << "a number has none";
  EXPECT_EQ(shown(*phValueWithout(before, "a.b[0]")),
            shown(json(R"({"a":{"b":[2]}})")));
  EXPECT_FALSE(phValueWithout(before, "a.c"));
  EXPECT_EQ(shown(before), shown(json(R"({"a":{"b":[1,2]}})")))
      << "what others hold is as it was";
}

TEST_F(PhDataNodesTest, ChannelsAreAListAndADictionary) {
  const PhVariant channels(std::make_shared<PhChannels>(
      std::make_shared<PhChannels::Names>(PhChannels::Names{"b", "a"}),
      std::vector<double>{2.0, 1.0}));
  EXPECT_EQ(shown(phListValue(phItemsOf(channels))), "[2,1]");
  EXPECT_EQ(shown(phObjectValue(phMembersOf(channels))), R"({"a":1,"b":2})");
  EXPECT_TRUE(phSameValue(channels, channels));
  EXPECT_FALSE(phSameValue(json(R"({"a":1,"b":2})"), json("[1,2]")));
  EXPECT_FALSE(phSameValue(json(R"({"a":1})"), json(R"({"b":1})")));

  Of<PhListNode> list;
  list.node.setOperation(PhListOperation::Sort);
  EXPECT_EQ(list.set("list", channels)["list"], "[1,2]");
  Of<PhDictionaryMembersNode> read;
  read.node.setMembers({"a (number)"});
  EXPECT_EQ(read.set("dictionary", channels)["a"], "1");
  table->setValue(0, "x", channels);
  EXPECT_EQ(shown(*phValueAt(table->value(0, "x"), "b")), "2");
}

// --- Lists -------------------------------------------------------------------

TEST_F(PhDataNodesTest, AListIsMadeOfItsInputs) {
  Of<PhMakeListNode> make;
  EXPECT_EQ(make.set("1", 1.0).set("2", text("two"))["list"], R"([1,"two"])");
  make.node.setItems(3);
  make.set("3", json("[3]"));
  EXPECT_EQ(make["list"], R"([1,"two",[3]])");
  make.node.setItems(1);
  EXPECT_EQ(make["list"], "[1]");

  Of<PhNumberRangeNode> range;
  EXPECT_EQ(range.set("start", 2.0).set("step", -0.5).set("count", 4.0)["list"],
            "[2,1.5,1,0.5]");
  EXPECT_EQ(range.set("count", -3.0)["list"], "[]");
}

TEST_F(PhDataNodesTest, AListIsChangedAsAWhole) {
  Of<PhListNode> list;
  list.set("list", json("[3,1,2,1]"));
  const auto as = [&](PhListOperation operation, double count = 1.0) {
    list.node.setOperation(operation);
    return list.set("count", count)["list"];
  };
  using enum PhListOperation;
  EXPECT_EQ(as(First, 2), "[3,1]");
  EXPECT_EQ(list["rest"], "[2,1]");
  EXPECT_EQ(as(Last, 3), "[1,2,1]");
  EXPECT_EQ(list["rest"], "[3]");
  EXPECT_EQ(as(First, 9), "[3,1,2,1]");
  EXPECT_EQ(as(Skip, 1), "[1,2,1]");
  EXPECT_EQ(as(EveryNth, 2), "[3,2]");
  EXPECT_EQ(as(Rotate, 1), "[1,3,1,2]");
  EXPECT_EQ(as(Rotate, -1), "[1,2,1,3]");
  EXPECT_EQ(as(Rotate, 5), "[1,3,1,2]");
  EXPECT_EQ(as(Repeat, 2), "[3,1,2,1,3,1,2,1]");
  EXPECT_EQ(as(Group, 3), "[[3,1,2],[1]]");
  EXPECT_EQ(as(Reverse), "[1,2,1,3]");
  EXPECT_EQ(as(Sort), "[1,1,2,3]");
  EXPECT_EQ(as(SortDescending), "[3,2,1,1]");
  EXPECT_EQ(as(Unique), "[3,1,2]");
  as(Shuffle);
  PhValueList mixed = phItemsOf(list.value("list"));
  std::ranges::sort(mixed, {}, [](const auto &v) { return v.toReal(); });
  EXPECT_EQ(shown(phListValue(mixed)), "[1,1,2,3]");
  list.set("list", json("[1,[2,[3]],null]"));
  EXPECT_EQ(as(Compact), "[1,[2,[3]]]");
  EXPECT_EQ(as(Flatten), "[1,2,[3],null]");
  // A vector's numbers, and one value.
  EXPECT_EQ(list.set("list", PhVariant(std::make_shared<PhColor>(
                                 1.0f, 0.5f, 0.0f, 1.0f)))["list"],
            "[1,0.5,0,1]");
  EXPECT_EQ(list.set("list", 4.0)["list"], "[4]");
  EXPECT_EQ(list.set("list", {})["list"], "[]");
}

TEST_F(PhDataNodesTest, AListOfObjectsIsSortedByWhatIsInThem) {
  Of<PhListNode> list;
  list.set("list", json(R"([{"n":"b","at":2},{"n":"c"},{"n":"a","at":1}])"));
  list.node.setOperation(PhListOperation::Sort);
  list.node.setKey("at");
  EXPECT_EQ(phValueText(*phValueAt(list.value("list"), "[0].n")), "a");
  EXPECT_EQ(phValueText(*phValueAt(list.value("list"), "[2].n")), "c")
      << "one without it is last";
}

TEST_F(PhDataNodesTest, TwoListsBecomeOne) {
  Of<PhCombineListsNode> both;
  both.set("a", json("[1,2,3]")).set("b", json("[2.0,4]"));
  const auto as = [&](PhListCombination operation) {
    both.node.setOperation(operation);
    return both["list"];
  };
  using enum PhListCombination;
  EXPECT_EQ(as(Join), "[1,2,3,2,4]");
  EXPECT_EQ(as(Interleave), "[1,2,2,4,3]");
  EXPECT_EQ(as(Pair), "[[1,2],[2,4]]");
  EXPECT_EQ(as(Union), "[1,2,3,4]");
  EXPECT_EQ(as(Intersection), "[2]");
  EXPECT_EQ(as(Difference), "[1,3]");
}

TEST_F(PhDataNodesTest, AnItemIsSetFoundAndTakenOut) {
  Of<PhEditListNode> edit;
  edit.set("list", json("[1,2,3]")).set("value", 9.0);
  const auto as = [&](PhListEdit operation, double index) {
    edit.node.setOperation(operation);
    return edit.set("index", index)["list"];
  };
  EXPECT_EQ(as(PhListEdit::Set, 1), "[1,9,3]");
  EXPECT_EQ(as(PhListEdit::Set, -1), "[1,2,9]");
  EXPECT_EQ(as(PhListEdit::Set, 7), "[1,2,3]");
  EXPECT_EQ(as(PhListEdit::Insert, 0), "[9,1,2,3]");
  EXPECT_EQ(as(PhListEdit::Append, 0), "[1,2,3,9]");
  EXPECT_EQ(as(PhListEdit::Remove, 1), "[1,3]");

  Of<PhListItemNode> item;
  item.set("list", json(R"(["a","b","c"])")).set("index", 1.0);
  EXPECT_EQ(item["item"], R"("b")");
  EXPECT_EQ(item.set("index", 4.0)["found"], "false");
  item.node.setOutside(PhListOutside::Wrap);
  EXPECT_EQ(item["item"], R"("b")");
  EXPECT_EQ(item.set("index", -4.0)["item"], R"("c")");
  item.node.setOutside(PhListOutside::Clamp);
  EXPECT_EQ(item["item"], R"("a")");
  EXPECT_EQ(item.set("list", json("[]"))["found"], "false");

  Of<PhFindInListNode> find;
  find.set("list", json(R"([{"id":1},{"id":2},{"id":2}])")).set("value", 2.0);
  find.node.setKey("id");
  EXPECT_EQ(find["index"], "1");
  EXPECT_EQ(find["count"], "2");
  EXPECT_EQ(find.set("value", 5.0)["index"], "-1");
  EXPECT_EQ(find["found"], "false");
}

TEST_F(PhDataNodesTest, AListIsCountedAndWorkedOutByAFormula) {
  Of<PhListStatisticsNode> of;
  of.set("list", json(R"([4,1,"x",7])"));
  EXPECT_EQ(of["count"], "4");
  EXPECT_EQ(of["sum"], "12");
  EXPECT_EQ(of["mean"], "4");
  EXPECT_EQ(of["min"], "1");
  EXPECT_EQ(of["max"], "7");

  Of<PhListFormulaNode> formula;
  formula.node.setExpression("x * gain + i / n");
  formula.set("list", json("[1,2]")).set("gain", 10.0);
  EXPECT_EQ(formula["list"], "[10,20.5]");
  formula.node.setExpression("x > gain");
  formula.node.setResult(PhListFormulaResult::Keep);
  EXPECT_EQ(formula.set("gain", 1.0)["list"], "[2]") << "its pin has stayed";
  formula.node.setExpression("x +");
  EXPECT_EQ(formula.node.status().severity, PhSeverity::Error);
  formula.node.setExpression("@Lamp.intensity");
  EXPECT_EQ(formula.node.status().severity, PhSeverity::Error);
}

// --- Dictionaries ------------------------------------------------------------

TEST_F(PhDataNodesTest, ADictionaryIsMadeReadAndMerged) {
  Of<PhMakeDictionaryNode> make;
  make.node.setMembers({"speed (number) = 2", "name (text)", "extra (json)"});
  EXPECT_EQ(make.set("name", text("car"))["dictionary"],
            shown(json(R"({"speed":2,"name":"car"})")));
  Of<PhDictionaryMembersNode> read;
  read.node.setMembers({"speed (number)", "gone (number) = 7"});
  read.set("dictionary", make.value("dictionary"));
  EXPECT_EQ(read["speed"], "2");
  EXPECT_EQ(read["gone"], "7");

  Of<PhMergeDictionariesNode> merge;
  merge.set("a", json(R"({"a":{"x":1,"y":2},"b":1})"));
  merge.set("b", json(R"({"a":{"x":5}})"));
  merge.node.setDeep(false);
  EXPECT_EQ(merge["dictionary"], shown(json(R"({"a":{"x":5},"b":1})")));
  merge.node.setDeep(true);
  EXPECT_EQ(merge["dictionary"], shown(json(R"({"a":{"x":5,"y":2},"b":1})")));

  Of<PhDictionaryToListsNode> apart;
  apart.set("dictionary", json(R"({"b":2,"a":1})"));
  EXPECT_EQ(apart["names"], R"(["a","b"])");
  EXPECT_EQ(apart["values"], "[1,2]");
  Of<PhListsToDictionaryNode> again;
  again.set("names", apart.value("names")).set("values", apart.value("values"));
  EXPECT_EQ(again["dictionary"], R"({"a":1,"b":2})");
}

TEST_F(PhDataNodesTest, JsonSetChangesOnePlace) {
  Of<PhJsonSetNode> set;
  set.node.setPath("rows[0].zone");
  set.set("json", json(R"({"rows":[{"zone":"A"}]})")).set("value", text("B"));
  EXPECT_EQ(set["json"], R"({"rows":[{"zone":"B"}]})");
  EXPECT_EQ(set["done"], "true");
  set.node.setPath("rows");
  set.node.setOperation(PhJsonEdit::Append);
  EXPECT_EQ(set["json"], R"({"rows":[{"zone":"A"},"B"]})");
  set.node.setOperation(PhJsonEdit::Remove);
  EXPECT_EQ(set["json"], "{}");
  EXPECT_EQ(set["done"], "true");
  set.node.setPath("gone");
  EXPECT_EQ(set["done"], "false");
  EXPECT_EQ(set["json"], R"({"rows":[{"zone":"A"}]})");
}

// --- Texts -------------------------------------------------------------------

TEST_F(PhDataNodesTest, CharactersAreCountedAndNotBytes) {
  EXPECT_EQ(phCodePoints("a音🎹").size(), 3u);
  EXPECT_EQ(phFromCodePoints(phCodePoints("a音🎹")), "a音🎹");
  EXPECT_EQ(phCodePoints("a\xE9z")[1], U'\uFFFD');
  EXPECT_EQ(phCodePoints("\xC0\x80").front(), U'\uFFFD') << "an overlong zero";
  EXPECT_TRUE(phIsSpace(U'\u3000'));

  Of<PhTextPartNode> part;
  part.set("text", text("幽霊スタジオ")).set("start", 2.0).set("count", 3.0);
  EXPECT_EQ(part.value("text").toString(), "スタジ");
  EXPECT_EQ(part["length"], "6");
  EXPECT_EQ(part.set("start", -2.0).value("text").toString(), "ジオ");
  EXPECT_EQ(part.set("start", 99.0).value("text").toString(), "");

  Of<PhChangeTextNode> change;
  change.set("text", text(" été Über スタ "));
  const auto as = [&](PhTextChange operation) {
    change.node.setOperation(operation);
    return change.value("text").toString();
  };
  EXPECT_EQ(as(PhTextChange::Uppercase), " ÉTÉ ÜBER スタ ");
  EXPECT_EQ(as(PhTextChange::Lowercase), " été über スタ ");
  EXPECT_EQ(as(PhTextChange::Capitalize), " Été Über スタ ");
  EXPECT_EQ(as(PhTextChange::Trim), "été Über スタ");
  EXPECT_EQ(as(PhTextChange::Reverse), " タス rebÜ été ");
}

TEST_F(PhDataNodesTest, ATextIsCutAndPutTogether) {
  Of<PhSplitTextNode> split;
  split.node.setSeparator(",");
  split.node.setTrim(true);
  split.node.setKeepEmpty(true);
  EXPECT_EQ(split.set("text", text("a, b,,c"))["list"], R"(["a","b","","c"])");
  split.node.setKeepEmpty(false);
  EXPECT_EQ(split["list"], R"(["a","b","c"])");
  split.node.setSeparator("\\n");
  EXPECT_EQ(split.set("text", text("one\ntwo"))["list"], R"(["one","two"])");
  split.node.setSeparator("");
  EXPECT_EQ(split.set("text", text("音色"))["list"], R"(["音","色"])");

  Of<PhJoinTextNode> join;
  join.node.setSeparator("-");
  EXPECT_EQ(join.set("list", json(R"([1,"b",2.5])")).value("text").toString(),
            "1-b-2.5");
}

TEST_F(PhDataNodesTest, ATextIsSearchedAndReplaced) {
  Of<PhFindTextNode> find;
  find.node.setFind("色");
  find.set("text", text("音色の色"));
  EXPECT_EQ(find["found"], "true");
  EXPECT_EQ(find["index"], "1") << "in characters";
  EXPECT_EQ(phItemsOf(find.value("all")).size(), 2u);
  find.node.setFind("(\\w+)=(\\d+)");
  EXPECT_EQ(find.set("text", text("a=1, bc=23"))["found"], "false");
  find.node.setRegularExpression(true);
  EXPECT_EQ(find["groups"], R"(["a","1"])");
  EXPECT_EQ(find["all"], R"(["a=1","bc=23"])");
  find.node.setFind("([");
  EXPECT_EQ(find["found"], "false");
  EXPECT_EQ(find.node.status().severity, PhSeverity::Error);

  Of<PhReplaceTextNode> replace;
  replace.node.setFind("CAT");
  replace.node.setReplacement("$1dog");
  replace.set("text", text("cat Cat"));
  EXPECT_EQ(replace["count"], "0");
  replace.node.setIgnoreCase(true);
  EXPECT_EQ(replace.value("text").toString(), "$1dog $1dog")
      << "a $ is a $ in what is no expression";
  EXPECT_EQ(replace["count"], "2");
  replace.node.setRegularExpression(true);
  replace.node.setFind("(c)at");
  replace.node.setReplacement("$1ow");
  EXPECT_EQ(replace.value("text").toString(), "cow Cow");
  // One that matches nothing at all does not go on for ever.
  replace.node.setFind("x*");
  replace.node.setReplacement("-");
  EXPECT_EQ(replace.set("text", text("ab")).value("text").toString(), "-a-b-");
}

// --- Counting and chance -----------------------------------------------------

TEST_F(PhDataNodesTest, ACounterGoesOnRoundOrBack) {
  const auto counted = [](PhCounterEnd what, double step, int pulses) {
    PhGraphScene scene;
    auto *counter = add<PhCounterNode>(scene);
    auto *ends = add<PhPulseCountNode>(scene);
    wire(scene, counter, "end", ends, "in");
    counter->setLimited(true);
    counter->setFrom(0.0);
    counter->setTo(3.0);
    counter->setAtEnd(what);
    counter->findInput("step")->setValue(step);
    Button in(scene, counter, "in");
    Button reset(scene, counter, "reset");
    scene.start();
    scene.update(kStep);
    std::string seen;
    for (int i = 0; i < pulses; ++i) {
      in.press();
      seen += phValueText(counter->findOutput("value")->value()) + " ";
    }
    seen += "/" + std::to_string(countOf(ends));
    reset.press();
    EXPECT_EQ(phValueText(counter->findOutput("value")->value()), "0");
    scene.stop();
    return seen;
  };
  EXPECT_EQ(counted(PhCounterEnd::Wrap, 1.0, 6), "0 1 2 3 0 1 /1");
  EXPECT_EQ(counted(PhCounterEnd::Wrap, -1.0, 3), "0 3 2 /1");
  EXPECT_EQ(counted(PhCounterEnd::Stop, 2.0, 4), "0 2 3 3 /2");
  EXPECT_EQ(counted(PhCounterEnd::Bounce, 1.0, 8), "0 1 2 3 2 1 0 1 /2");
}

TEST_F(PhDataNodesTest, RepeatGivesSoManyPulsesForOne) {
  PhGraphScene scene;
  auto *repeat = add<PhRepeatNode>(scene);
  auto *each = add<PhPulseCountNode>(scene);
  auto *done = add<PhPulseCountNode>(scene);
  wire(scene, repeat, "each", each, "in");
  wire(scene, repeat, "done", done, "in");
  repeat->findInput("count")->setValue(3.0);
  repeat->setInterval(2.0 * kStep);
  scene.start();
  scene.update(kStep);
  EXPECT_EQ(countOf(each), 0);
  repeat->findInput("in")->receivePulse();
  scene.update(kStep);
  EXPECT_EQ(countOf(each), 1) << "the first at once";
  EXPECT_EQ(phValueText(repeat->findOutput("index")->value()), "0");
  for (int i = 0; i < 10; ++i)
    scene.update(kStep);
  EXPECT_EQ(countOf(each), 3);
  EXPECT_EQ(countOf(done), 1);
  EXPECT_EQ(phValueText(repeat->findOutput("index")->value()), "2");
  repeat->findInput("in")->receivePulse();
  scene.update(kStep);
  repeat->findInput("stop")->receivePulse();
  for (int i = 0; i < 10; ++i)
    scene.update(kStep);
  EXPECT_EQ(countOf(each), 4);
  EXPECT_EQ(countOf(done), 1) << "stopped is not done";
  scene.stop();
}

TEST_F(PhDataNodesTest, ChanceIsTheSameWithASeed) {
  const auto walked = [](int seed) {
    PhGraphScene scene;
    auto *walk = add<PhRandomWalkNode>(scene);
    walk->setSeed(seed);
    Button in(scene, walk, "in");
    scene.start();
    scene.update(kStep);
    std::vector<double> values;
    for (int i = 0; i < 200; ++i) {
      in.press();
      values.push_back(walk->findOutput("value")->value().toReal());
      EXPECT_GE(values.back(), 0.0);
      EXPECT_LE(values.back(), 1.0);
      if (i > 0)
        EXPECT_LE(std::abs(values[i] - values[i - 1]), 0.1 + 1e-9);
    }
    scene.stop();
    return values;
  };
  EXPECT_EQ(walked(5), walked(5));
  EXPECT_NE(walked(5), walked(6));
}

TEST_F(PhDataNodesTest, PickTakesOneByChance) {
  PhGraphScene scene;
  auto *pick = add<PhPickNode>(scene);
  auto *round = add<PhPulseCountNode>(scene);
  wire(scene, pick, "end", round, "in");
  pick->setSeed(3);
  Button in(scene, pick, "in");
  pick->findInput("list")->setValue(json("[10,20,30,40]"));
  pick->setOrder(PhPickOrder::Shuffled);
  scene.start();
  scene.update(kStep);
  const auto next = [&] {
    in.press();
    return pick->findOutput("item")->value().toReal();
  };
  for (int turn = 1; turn <= 3; ++turn) {
    std::set<double> seen;
    for (int i = 0; i < 4; ++i)
      seen.insert(next());
    EXPECT_EQ(seen.size(), 4u) << "each once before any comes again";
    EXPECT_EQ(countOf(round), turn);
  }
  pick->setOrder(PhPickOrder::NotTwice);
  for (double last = next(), i = 0; i < 100; ++i) {
    const double now = next();
    EXPECT_NE(now, last);
    last = now;
  }
  pick->setOrder(PhPickOrder::Any);
  pick->findInput("weights")->setValue(json("[0,1,0,3]"));
  std::map<double, int> times;
  for (int i = 0; i < 400; ++i)
    ++times[next()];
  EXPECT_EQ(times.size(), 2u);
  EXPECT_NEAR(times[40.0], 300, 45);
  pick->findInput("list")->setValue(json("[]"));
  next();
  scene.stop();
}

TEST_F(PhDataNodesTest, CollectGathersWhatComes) {
  const auto collected = [](PhCollect how) {
    PhGraphScene scene;
    auto *collect = add<PhCollectNode>(scene);
    auto *full = add<PhPulseCountNode>(scene);
    wire(scene, collect, "full", full, "in");
    collect->setSize(3);
    Button in(scene, collect, "in");
    collect->setCollect(how);
    scene.start();
    scene.update(kStep);
    std::string seen;
    for (int i = 1; i <= 5; ++i) {
      collect->findInput("value")->setValue(static_cast<double>(i));
      in.press();
      seen += shown(collect->findOutput("list")->value());
    }
    scene.stop();
    return seen + "/" + std::to_string(countOf(full));
  };
  EXPECT_EQ(collected(PhCollect::Groups), "[1][1,2][1,2,3][4][4,5]/1");
  EXPECT_EQ(collected(PhCollect::Latest), "[1][1,2][1,2,3][2,3,4][3,4,5]/3");
}

TEST_F(PhDataNodesTest, EachValueIsCounted) {
  PhGraphScene scene;
  auto *counts = add<PhCountValuesNode>(scene);
  Button in(scene, counts, "in"), reset(scene, counts, "reset");
  scene.start();
  scene.update(kStep);
  const auto press = [&](const PhVariant &value) {
    counts->findInput("value")->setValue(value);
    in.press();
  };
  const auto at = [&](const char *output) {
    return shown(counts->findOutput(output)->value());
  };
  for (const double note : {64.0, 60.0, 64.0, 67.0, 60.0, 64.0})
    press(note);
  press(text("door"));
  press(json("[1,2]"));
  press(PhVariant(int64_t{60}));
  EXPECT_EQ(at("times"), "3") << "60 and 60.0 are the same";
  EXPECT_EQ(at("total"), "9");
  EXPECT_EQ(at("values"), R"([60,64,67,"door",[1,2]])");
  EXPECT_EQ(at("counts"), "[3,3,1,1,1]");
  EXPECT_EQ(at("most"), "60") << "the first of two";
  press({});
  EXPECT_EQ(at("total"), "9") << "nothing is no value";
  EXPECT_EQ(at("times"), "0");
  reset.press();
  EXPECT_EQ(at("values"), "[]");
  EXPECT_EQ(at("total"), "0");
  press(64.0);
  EXPECT_EQ(at("counts"), "[1]");
  scene.stop();
}

TEST_F(PhDataNodesTest, ATextIsItsNumbersAndBack) {
  Of<PhTextToCodesNode> to;
  Of<PhCodesToTextNode> from;
  EXPECT_EQ(to.set("text", text("A夜😀"))["codes"], "[65,22812,128512]");
  from.set("codes", to.value("codes"));
  EXPECT_EQ(from.value("text").toString(), "A夜😀");
  EXPECT_EQ(from.set("codes", json("[65,-1,55296,\"x\",1e300]"))
                .value("text")
                .toString(),
            "A\uFFFD\uFFFD\uFFFD\uFFFD");
  EXPECT_EQ(from.set("codes", {}).value("text").toString(), "");

  to.node.setCode(PhTextCode::Bytes);
  from.node.setCode(PhTextCode::Bytes);
  EXPECT_EQ(to["codes"], "[65,229,164,156,240,159,152,128]");
  from.set("codes", to.value("codes"));
  EXPECT_EQ(from.value("text").toString(), "A夜😀");
  const std::string broken =
      from.set("codes", json("[65,229,164,66,300]")).value("text").toString();
  EXPECT_EQ(broken, phValidUtf8(broken)) << "whatever it is given";
  EXPECT_EQ(broken.front(), 'A');
}

TEST_F(PhDataNodesTest, AudioIsAListAndBack) {
  Of<PhListToAudioNode> to;
  Of<PhAudioToListNode> from;
  to.node.setSampleRate(1000);
  const PhVariant stereo =
      to.set("list", json("[[0,0.5,1,0.25],[1,0.5]]")).value("audio");
  const auto audio = stereo.getAs<PhAudioBuffer>();
  ASSERT_TRUE(audio);
  EXPECT_EQ(audio->channels(), 2);
  EXPECT_EQ(audio->frameCount(), 4);
  EXPECT_NEAR(to.value("duration").toReal(), 0.004, 1e-9);

  from.set("audio", stereo);
  EXPECT_EQ(from["list"], "[0.5,0.5,0.5,0.125]") << "the middle of both";
  from.node.setChannel(1);
  EXPECT_EQ(from["list"], "[0,0.5,1,0.25]");
  EXPECT_EQ(from["sampleRate"], "1000");
  from.set("start", 0.001).set("length", 0.002);
  EXPECT_EQ(from["list"], "[0.5,1]");
  EXPECT_EQ(from.set("length", 99.0)["list"], "[0.5,1,0.25]");
  EXPECT_EQ(from.set("start", 99.0)["list"], "[]");
  EXPECT_EQ(from.set("start", -1.0).set("length", {})["list"],
            "[0,0.5,1,0.25]");
  from.node.setChannel(3);
  EXPECT_EQ(from["list"], "[]") << "it has no third";
  EXPECT_EQ(from.set("audio", {})["list"], "[]");

  const auto one = to.set("list", json("[1,\"x\",0.5]"))
                       .value("audio")
                       .getAs<PhAudioBuffer>();
  ASSERT_TRUE(one);
  EXPECT_EQ(one->samples(), (std::vector<float>{1.0f, 0.0f, 0.5f}));
  EXPECT_FALSE(to.set("list", json("[]")).value("audio").isValid());
}

// --- Tables ------------------------------------------------------------------

TEST_F(PhDataNodesTest, ATableIsReadByItsRowsAndColumns) {
  EXPECT_EQ(table->columnOptions(), "name\nx\ny\n");
  EXPECT_EQ(table->rowCount(), 3);
  EXPECT_EQ(table->value(0, "name").toString(), "door");
  EXPECT_DOUBLE_EQ(table->value(1, "y").toReal(), 4.0);
  EXPECT_EQ(table->value(2, "name").toString(), "a, b") << "in quotes";
  EXPECT_FALSE(table->value(2, "y").isValid());
  EXPECT_FALSE(table->value(9, "x").isValid());
  EXPECT_EQ(table->find("x", 2.0), 1);
  EXPECT_EQ(table->find("x", 3.0), -1);

  Of<PhTableRowNode> row;
  row.node.setTable(PhRef<PhTableResource>(table));
  row.node.setColumn("y");
  EXPECT_EQ(row.set("row", 1.0)["value"], "4");
  EXPECT_EQ(row["row"], R"({"name":"window","x":2,"y":4})");
  row.node.setBy("name");
  EXPECT_EQ(row.set("row", text("door"))["index"], "0");
  EXPECT_EQ(row["value"], "2");
  EXPECT_EQ(row.set("row", text("roof"))["found"], "false");

  Of<PhTableCurveNode> curve;
  curve.node.setTable(PhRef<PhTableResource>(table));
  curve.node.setXColumn("x");
  curve.node.setYColumn("y");
  EXPECT_EQ(curve.set("x", 1.0)["y"], "3");
  EXPECT_EQ(curve.set("x", -5.0)["y"], "2");
  curve.node.setBetween(PhTableBetween::Step);
  EXPECT_EQ(curve.set("x", 1.9)["y"], "2");
}

TEST_F(PhDataNodesTest, WhatIsWrittenIsOnlyThisRuns) {
  const std::string saved = table->table();
  PhGraphScene scene;
  auto *write = add<PhWriteTableNode>(scene);
  auto *done = add<PhPulseCountNode>(scene);
  auto *failed = add<PhPulseCountNode>(scene);
  wire(scene, write, "done", done, "in");
  wire(scene, write, "failed", failed, "in");
  write->setTable(PhRef<PhTableResource>(table));
  write->setOperation(PhTableEdit::SetValue);
  write->setBy("name");
  write->setColumn("x");
  Button go(scene, write, "trigger");
  scene.start();
  const auto put = [&](const PhVariant &row, const PhVariant &value) {
    write->findInput("row")->setValue(row);
    write->findInput("value")->setValue(value);
    go.press();
  };
  put(text("door"), 7.0);
  EXPECT_DOUBLE_EQ(table->value(0, "x").toReal(), 7.0);
  put(text("roof"), 8.0);
  EXPECT_EQ(table->rowCount(), 4) << "a new one for a new name";
  EXPECT_EQ(table->find("name", text("roof")), 3);
  EXPECT_EQ(countOf(done), 2);
  write->setBy("");
  put(99.0, 1.0);
  EXPECT_EQ(countOf(failed), 1);
  write->setOperation(PhTableEdit::RemoveRow);
  put(0.0, {});
  EXPECT_EQ(table->value(0, "name").toString(), "window");
  EXPECT_EQ(table->table(), saved);
  scene.stop();
  EXPECT_EQ(table->rowCount(), 3);
  EXPECT_DOUBLE_EQ(table->value(0, "x").toReal(), 0.0);

  table->setValue(0, "x", 5.0);
  table->keep();
  EXPECT_NE(table->table(), saved);
  PhTableResource read;
  PhReflectionArchive::load(
      &read, read.typeInfo(),
      PhReflectionArchive::save(table.get(), table->typeInfo()));
  EXPECT_DOUBLE_EQ(read.value(0, "x").toReal(), 5.0);
  EXPECT_EQ(read.value(2, "name").toString(), "a, b");
}

TEST_F(PhDataNodesTest, AColumnIsAListBothWays) {
  Of<PhTableColumnNode> column;
  column.node.setTable(PhRef<PhTableResource>(table));
  column.node.setColumn("x");
  column.node.process();
  EXPECT_EQ(column["list"], "[0,2,4]");
  EXPECT_EQ(column["count"], "3");
  column.node.setColumn("nowhere");
  column.node.process();
  EXPECT_EQ(column["count"], "0");
  EXPECT_EQ(column.node.status().severity, PhSeverity::Error);

  table->setColumn("x", phListValue({PhVariant(7.0), PhVariant(8.0),
                                     PhVariant(9.0), PhVariant(10.0)}));
  column.node.setColumn("x");
  column.node.process();
  EXPECT_EQ(column["list"], "[7,8,9,10]");
  EXPECT_EQ(table->value(0, "name").toString(), "door") << "others stay";
  EXPECT_EQ(table->rowCount(), 4);
  EXPECT_THROW(table->setColumn("nowhere", phListValue({PhVariant(1.0)})),
               std::invalid_argument);

  PhGraphScene scene;
  auto *write = add<PhWriteTableNode>(scene);
  write->setTable(PhRef<PhTableResource>(table));
  write->setOperation(PhTableEdit::SetColumn);
  write->setColumn("y");
  Button go(scene, write, "trigger");
  scene.start();
  write->findInput("value")->setValue(
      phListValue({PhVariant(5.0), PhVariant(6.0)}));
  go.press();
  EXPECT_DOUBLE_EQ(table->value(1, "y").toReal(), 6.0);
  scene.stop();

  // A table with nothing in it is given the column.
  PhTableResource empty;
  empty.setTable("");
  empty.setColumn("x", phListValue({PhVariant(1.0), PhVariant(2.0)}));
  EXPECT_EQ(empty.rowCount(), 2);
  EXPECT_DOUBLE_EQ(empty.value(1, "x").toReal(), 2.0);
}

TEST_F(PhDataNodesTest, RowsArePoints) {
  table->setTable("x, z, r\n1, 2, 0.5\n3, 4, \n");
  Of<PhPointsFromTableNode> from;
  from.node.setTable(PhRef<PhTableResource>(table));
  from.node.process();
  EXPECT_EQ(from["count"], "2");
  const auto cloud =
      from.node.findOutput("pointCloud")->value().getAs<PhPointCloud>();
  ASSERT_TRUE(cloud);
  ASSERT_EQ(cloud->pointCount(), 2u);
  PhVector3f position;
  PhColor color;
  ASSERT_TRUE(cloud->readPosition(1, position));
  ASSERT_TRUE(cloud->readColor(0, color));
  EXPECT_FLOAT_EQ(position.z(), 4.0f);
  EXPECT_FLOAT_EQ(position.y(), 0.0f);
  EXPECT_NEAR(color.r, 0.5f, 0.01f);
  EXPECT_FLOAT_EQ(color.g, 1.0f);
  table->addRow(phListValue({PhVariant(5.0), PhVariant(6.0), PhVariant(1.0)}));
  from.node.process();
  EXPECT_EQ(from["count"], "3");
}

TEST_F(PhDataNodesTest, ATableIsWrittenFromSeveralThreads) {
  table->setTable("n\n0\n");
  std::vector<std::jthread> threads;
  for (int t = 0; t < 4; ++t)
    threads.emplace_back([&, t] {
      for (int i = 0; i < 500; ++i) {
        table->setValue(0, "n", static_cast<double>(i));
        if (t == 0 && i % 10 == 0)
          table->addRow(json(R"({"n":1})"));
        table->numbers("n");
        table->current();
      }
    });
  threads.clear();
  EXPECT_EQ(table->rowCount(), 51);
}

// --- Read Feed ---------------------------------------------------------------

namespace {

// What an entry says, "-" for what it does not.
std::string says(const PhVariant &items, size_t entry, const char *name) {
  const PhValueList list = phItemsOf(items);
  if (entry >= list.size())
    return "no entry";
  const PhValueObject members = phMembersOf(list[entry]);
  const auto found = members.find(name);
  return found == members.end() ? "-" : phValueText(found->second);
}
double timeOf(const PhVariant &items, size_t entry) {
  const PhValueList list = phItemsOf(items);
  const PhValueObject members =
      entry < list.size() ? phMembersOf(list[entry]) : PhValueObject();
  const auto found = members.find("time");
  return found == members.end() ? -1.0 : found->second.toReal();
}

} // namespace

TEST_F(PhDataNodesTest, ReadFeedReadsRss) {
  Of<PhReadFeedNode> feed;
  feed.set("text", text(R"(<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0" xmlns:media="http://search.yahoo.com/mrss/"
     xmlns:dc="http://purl.org/dc/elements/1.1/"
     xmlns:content="http://purl.org/rss/1.0/modules/content/"
     xmlns:atom="http://www.w3.org/2005/Atom">
 <channel>
  <title>News &amp; more</title>
  <atom:link rel="self" href="http://a.example/feed"/>
  <item>
   <title><![CDATA[Fish &amp; Chips: 1 < 2]]></title>
   <description>&lt;p&gt;One   line.&lt;/p&gt;&lt;p&gt;It&amp;#8217;s
     &lt;b&gt;two&lt;/b&gt;&amp;hellip;&lt;br/&gt;three&lt;/p&gt;
     &lt;script&gt;if (a &lt; b) no();&lt;/script&gt;</description>
   <content:encoded>All of it</content:encoded>
   <link> http://a.example/1?a=1&amp;b=2 </link>
   <guid isPermaLink="false">one</guid>
   <dc:creator>Aki</dc:creator>
   <pubDate>Fri, 19 Jun 2026 12:30:05 +0900</pubDate>
   <media:thumbnail url="http://a.example/small.jpg"/>
   <media:content url="http://a.example/film.mp4" type="video/mp4"/>
   <media:content url="http://a.example/large.jpg" medium="image"/>
  </item>
  <item>
   <title>Second</title>
   <description><![CDATA[Seen <img alt="x" src="http://a.example/p.png?a&amp;b">
     here<!-- not > this -->.]]></description>
   <guid>http://a.example/2</guid>
   <pubDate>19 Jun 26 03:30 GMT</pubDate>
  </item>
  <item>
   <enclosure url="http://a.example/3.mp3" type="audio/mpeg"/>
   <enclosure url="http://a.example/3.png" type="image/png"/>
   <pubDate>some day</pubDate>
  </item>
 </channel>
</rss>)"));
  EXPECT_EQ(feed["count"], "3");
  EXPECT_EQ(feed["title"], "\"News & more\"");
  EXPECT_EQ(feed.node.status().severity, PhSeverity::Ok);
  const PhVariant items = feed.value("items");
  EXPECT_EQ(says(items, 0, "title"), "Fish & Chips: 1 < 2");
  EXPECT_EQ(says(items, 0, "text"), "One line.\nIt\u2019s two\u2026\nthree");
  EXPECT_EQ(says(items, 0, "link"), "http://a.example/1?a=1&b=2");
  EXPECT_EQ(says(items, 0, "id"), "one");
  EXPECT_EQ(says(items, 0, "author"), "Aki");
  EXPECT_EQ(says(items, 0, "picture"), "http://a.example/large.jpg");
  EXPECT_EQ(timeOf(items, 0), 1781839805.0);
  EXPECT_EQ(says(items, 0, "date"),
            PhDateTime::fromUnixSeconds(1781839805).toIso8601());

  EXPECT_EQ(says(items, 1, "text"), "Seen here.");
  EXPECT_EQ(says(items, 1, "picture"), "http://a.example/p.png?a&b");
  EXPECT_EQ(says(items, 1, "link"), "http://a.example/2");
  EXPECT_EQ(timeOf(items, 1), 1781839800.0);
  EXPECT_EQ(says(items, 1, "author"), "-");

  EXPECT_EQ(says(items, 2, "picture"), "http://a.example/3.png");
  EXPECT_EQ(says(items, 2, "title"), "-");
  EXPECT_EQ(says(items, 2, "date"), "-");
}

TEST_F(PhDataNodesTest, ReadFeedReadsAtomAndTheOldRss) {
  Of<PhReadFeedNode> feed;
  feed.set("text", text(R"(<feed xmlns="http://www.w3.org/2005/Atom">
 <title type="text">Atoms</title>
 <entry>
  <title>First</title>
  <link rel="edit" href="http://b.example/edit"/>
  <link rel="alternate" href="http://b.example/1"/>
  <link rel="enclosure" type="image/png" href="http://b.example/1.png"/>
  <id>urn:1</id>
  <author><name>Mio</name><email>m@b.example</email></author>
  <updated>2026-06-20T00:00:00Z</updated>
  <published>2026-06-19T12:30:05.250+09:00</published>
  <content type="xhtml"><div xmlns="http://www.w3.org/1999/xhtml">
   <p>A <b>bold</b> <i>word</i> &amp; 1 &lt; 2</p></div></content>
 </entry>
 <entry><title>Second</title><updated>2026-02-30</updated></entry>
 <entry><title>Third</title><updated>2026-06-19</updated></entry>
</feed>)"));
  EXPECT_EQ(feed["title"], "\"Atoms\"");
  PhVariant items = feed.value("items");
  EXPECT_EQ(says(items, 0, "text"), "A bold word & 1 < 2");
  EXPECT_EQ(says(items, 0, "link"), "http://b.example/1");
  EXPECT_EQ(says(items, 0, "picture"), "http://b.example/1.png");
  EXPECT_EQ(says(items, 0, "author"), "Mio");
  EXPECT_EQ(says(items, 0, "id"), "urn:1");
  EXPECT_EQ(timeOf(items, 0), 1781839805.0);
  EXPECT_EQ(says(items, 1, "date"), "-") << "there is no such day";
  // The day it says, whatever the hour is here then.
  EXPECT_EQ(says(items, 2, "date"), "2026-06-19T00:00:00");

  feed.set("text", text(R"(<rdf:RDF
  xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#"
  xmlns="http://purl.org/rss/1.0/" xmlns:dc="http://purl.org/dc/elements/1.1/">
 <channel><title>Old</title></channel>
 <item><title>One</title><link>http://c.example/1</link>
  <dc:date>2026-06-19T03:30:05Z</dc:date></item>
</rdf:RDF>)"));
  EXPECT_EQ(feed["title"], "\"Old\"");
  EXPECT_EQ(feed["count"], "1");
  items = feed.value("items");
  EXPECT_EQ(says(items, 0, "link"), "http://c.example/1");
  EXPECT_EQ(timeOf(items, 0), 1781839805.0);
}

// A sign keeps its news while the network is away.
TEST_F(PhDataNodesTest, ReadFeedKeepsTheLastOneThereWas) {
  Of<PhReadFeedNode> feed;
  feed.set("text", text("<rss><channel><item><title>\u65e5\u672c</title>"
                        "</item></channel></rss>"));
  EXPECT_EQ(says(feed.value("items"), 0, "title"), "\u65e5\u672c");
  for (const char *broken :
       {"", "Gateway Timeout", "<rss><channel><item><title>Ne",
        "<html><body><p>Log in</p></body></html>"}) {
    SCOPED_TRACE(broken);
    feed.set("text", text(broken));
    EXPECT_EQ(says(feed.value("items"), 0, "title"), "\u65e5\u672c");
    if (*broken)
      EXPECT_EQ(feed.node.status().severity, PhSeverity::Error);
  }
  // One of another character set, as it says.
  feed.set("text", text("<?xml version='1.0' encoding='Shift_JIS'?><rss>"
                        "<channel><item><title>\x93\xfa\x96\x7b!</title>"
                        "</item></channel></rss>"));
  EXPECT_EQ(says(feed.value("items"), 0, "title"), "\u65e5\u672c!");
}

// --- Scramble Text -----------------------------------------------------------

TEST_F(PhDataNodesTest, AScrambledTextComesToBeItself) {
  Of<PhScrambleTextNode> node;
  const std::string whole = "One two\nthree";
  node.set("text", text(whole));
  EXPECT_EQ(node.value("text").toString(), whole);
  const auto at = [&](double progress) {
    return node.set("progress", progress).value("text").toString();
  };
  // As typed.
  node.node.setScrambled(0.0f);
  EXPECT_EQ(at(0.0), "");
  EXPECT_EQ(at(3.0 / 11.0 + 0.01), "One");
  EXPECT_EQ(at(6.0 / 11.0 + 0.01), "One two");
  EXPECT_EQ(at(1.0), whole);
  node.node.setOrder(PhScrambleOrder::Backward);
  EXPECT_EQ(at(1.0 / 11.0 + 0.01), "       \n    e");

  // All there at once, in letters of those it is given.
  node.node.setOrder(PhScrambleOrder::Forward);
  node.node.setScrambled(1.0f);
  node.node.setCharacters("x \u00e9");
  const std::string begun = at(0.0);
  const std::u32string points = phCodePoints(begun);
  ASSERT_EQ(points.size(), whole.size());
  std::set<char32_t> used;
  for (size_t i = 0; i < points.size(); ++i)
    if (whole[i] == ' ' || whole[i] == '\n')
      EXPECT_EQ(points[i], static_cast<char32_t>(whole[i])) << i;
    else
      used.insert(points[i]);
  EXPECT_EQ(used, (std::set<char32_t>{U'x', U'\u00e9'}));
  EXPECT_TRUE(at(0.5).starts_with("One tw")) << at(0.5);

  // The same again, other letters as it goes on, and others with another seed.
  node.node.setCharacters("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
  const std::string first = at(0.001);
  EXPECT_EQ(at(0.002), first);
  EXPECT_NE(at(0.05), first);
  EXPECT_EQ(at(0.001), first);
  node.node.setSeed(1);
  EXPECT_NE(at(0.001), first);

  // Out of order, each once; of its own letters.
  node.node.setOrder(PhScrambleOrder::Random);
  node.node.setScrambled(0.0f);
  node.node.setCharacters("");
  const auto there = [&](double progress) {
    return std::ranges::count_if(phCodePoints(at(progress)),
                                 [](char32_t c) { return !phIsSpace(c); });
  };
  for (int i = 0; i <= 11; ++i)
    EXPECT_EQ(there((i + 0.01) / 11.0), i);
  node.set("text", text("\u65e5\u672c\u8a9e"));
  node.node.setScrambled(1.0f);
  for (const char32_t c : phCodePoints(at(0.0)))
    EXPECT_NE(std::u32string(U"\u65e5\u672c\u8a9e").find(c),
              std::u32string::npos);
}
