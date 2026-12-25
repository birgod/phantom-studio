#include "animation/PhLottieMachineRun.hpp"

#include <format>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// What a state machine of a .lottie does, by what it tells its stage.
namespace {

using Layers = PhLottieMachineRun::Layers;
using Value = PhLottieMachine::Value;

class Stage final : public PhLottieMachineRun::Stage {
public:
  std::string log;
  bool blends = true;

  std::string take() { return std::exchange(log, {}); }
  void show(const PhLottieMachine::State &state, bool fromStart) override {
    log += state.name + (fromStart ? "! " : " ");
  }
  bool blend(const PhLottieMachine::State &state,
             const PhLottieMachine::Transition &by) override {
    if (blends)
      log += std::format("~{}:{} ", state.name, by.seconds);
    return blends;
  }
  void setTheme(const std::string &id) override { log += "theme:" + id + " "; }
  void setFrame(double frame) override {
    log += std::format("frame:{} ", frame);
  }
  void setProgress(double progress) override {
    log += std::format("progress:{} ", progress);
  }
  void tell(const std::string &event) override { log += "\"" + event + "\" "; }
};

std::shared_ptr<const PhLottieMachine> machineOf(const std::string &json) {
  bool isRead = false;
  const PhArchive file = PhArchive::fromJson(json, &isRead);
  EXPECT_TRUE(isRead) << json;
  return PhLottieMachine::read("m", "", file);
}

std::string state(const std::string &name, const std::string &transitions,
                  const std::string &more = "") {
  return R"({"type":"PlaybackState","name":")" + name + R"(","animation":"",)" +
         more + R"("transitions":[)" + transitions + "]}";
}
std::string to(const std::string &name, const std::string &guards = "") {
  return R"({"type":"Transition","toState":")" + name + R"(","guards":[)" +
         guards + "]}";
}
std::string isFired(const std::string &event) {
  return R"({"type":"Event","inputName":")" + event + R"("})";
}
std::string is(const std::string &type, const std::string &input,
               const std::string &how, const std::string &value) {
  return R"({"type":")" + type + R"(","inputName":")" + input +
         R"(","conditionType":")" + how + R"(","compareTo":)" + value + "}";
}
std::string tell(const std::string &event) {
  return R"({"type":"FireCustomEvent","value":")" + event + R"("})";
}
const std::string kInputs =
    R"("inputs":[{"type":"Numeric","name":"n","value":1},)"
    R"({"type":"Numeric","name":"most","value":3},)"
    R"({"type":"Boolean","name":"b","value":false},)"
    R"({"type":"String","name":"s","value":"one"},)"
    R"({"type":"Event","name":"go"},{"type":"Event","name":"back"}])";

std::string machine(const std::string &initial, const std::string &states,
                    const std::string &interactions = "") {
  return R"({"initial":")" + initial + R"(","states":[)" + states +
         R"(],"interactions":[)" + interactions + "]," + kInputs + "}";
}

} // namespace

TEST(PhLottieMachineTest, ReadsHowAStateIsPlayed) {
  const auto made = machineOf(machine(
      "a", state("a", "",
                 R"("autoplay":true,"loop":true,"loopCount":3,"speed":2,)"
                 R"("mode":"ReverseBounce","segment":"part","final":true,)"
                 R"("backgroundColor":4278190335,)") +
               "," + state("b", "")));
  ASSERT_TRUE(made);
  EXPECT_EQ(made->name, "m");
  EXPECT_EQ(made->leftOut, "");
  const PhLottieMachine::State &a = made->states[0], &b = made->states[1];
  EXPECT_TRUE(a.isPlaying && a.isLooping && a.isBackwards && a.isBouncing &&
              a.isFinal);
  EXPECT_EQ(a.rounds, 3);
  EXPECT_DOUBLE_EQ(a.speed, 2.0);
  EXPECT_EQ(a.marker, "part");
  EXPECT_FLOAT_EQ(a.background.r, 1.0f);
  EXPECT_FLOAT_EQ(a.background.g, 0.0f);
  EXPECT_FLOAT_EQ(a.background.a, 1.0f);
  EXPECT_FALSE(b.isPlaying || b.isLooping || b.isBackwards || b.isBouncing ||
               b.isFinal);
  EXPECT_DOUBLE_EQ(b.speed, 1.0);
  EXPECT_FLOAT_EQ(b.background.a, 0.0f);
}

TEST(PhLottieMachineTest, WhatIsNoneIsNotRead) {
  for (const char *json :
       {"{}", "[]", "3", R"({"initial":"a"})", R"({"initial":"a","states":3})",
        R"({"initial":"a","states":[{"type":"PlaybackState","name":"b"}]})",
        R"({"initial":"a","states":[{"type":"Other","name":"a"}]})"})
    EXPECT_FALSE(machineOf(json)) << json;
}

// The rest of it runs all the same.
TEST(PhLottieMachineTest, SaysWhatIsLeftOut) {
  const struct {
    std::string json, leftOut;
  } cases[] = {
      {machine("a", state("a", "",
                          R"("entryActions":[{"type":"OpenUrl","url":"x",)"
                          R"("target":"_blank"}],)")),
       "The action OpenUrl of the state machine m is left out."},
      {machine("a", state("a", to("nowhere"))),
       "A transition of the state a of the state machine m is left out."},
      {machine("a", state("a", to("a", isFired("n")))),
       "A transition of the state a of the state machine m is left out."},
      {machine("a", state("a", to("a", is("Numeric", "n", "Equal", "\"$b\"")))),
       "A transition of the state a of the state machine m is left out."},
      {machine("a", state("a", ""),
               R"({"type":"OnComplete","stateName":"x","actions":[]})"),
       "An interaction of the state machine m is left out."},
      {machine("a", state("a", "") + "," + state("a", "")),
       "A state of the state machine m is left out."},
  };
  for (const auto &each : cases) {
    const auto machine = machineOf(each.json);
    ASSERT_TRUE(machine) << each.json;
    EXPECT_EQ(machine->leftOut, each.leftOut);
    Stage stage;
    const PhLottieMachineRun run(*machine, stage);
    EXPECT_EQ(stage.log, "a! ");
  }
}

TEST(PhLottieMachineTest, GoesWhereItsInputsLead) {
  const auto machine = machineOf(::machine(
      "a",
      state("a",
            to("text", is("String", "s", "Equal", "\"two\"")) + "," +
                to("more", is("Numeric", "n", "GreaterThan", "\"$most\"")) +
                "," +
                to("both", is("Boolean", "b", "NotEqual", "false") + "," +
                               is("Numeric", "n", "LessThanOrEqual", "2"))) +
          "," + state("text", "") + "," + state("more", "") + "," +
          state("both", "")));
  ASSERT_TRUE(machine);
  ASSERT_EQ(machine->leftOut, "");
  const auto after = [&](const std::string &name, const Value &value) {
    Stage stage;
    PhLottieMachineRun run(*machine, stage);
    EXPECT_TRUE(run.setInput(name, value));
    EXPECT_EQ(run.input(name), value);
    return run.state().name;
  };
  EXPECT_EQ(after("n", 3.0), "a");
  EXPECT_EQ(after("n", 3.5), "more");
  EXPECT_EQ(after("most", 0.0), "more");
  EXPECT_EQ(after("s", std::string("two")), "text");
  EXPECT_EQ(after("b", true), "both");

  Stage stage;
  PhLottieMachineRun run(*machine, stage, {{"n", 2.5}, {"b", 1.0}});
  EXPECT_EQ(run.input("n"), Value(2.5));
  EXPECT_EQ(run.input("b"), Value(false)) << "a number is no bool";
  EXPECT_FALSE(run.setInput("n", true));
  EXPECT_FALSE(run.setInput("go", 1.0));
  EXPECT_FALSE(run.setInput("nothing", 1.0));
  EXPECT_FALSE(run.fire("n"));
  EXPECT_TRUE(run.setInput("b", true));
  EXPECT_EQ(run.state().name, "a") << "both of the guards have to hold";
}

// The first that holds, and one without a guard only if there is no other.
TEST(PhLottieMachineTest, ItsTransitionsHaveAnOrder) {
  const auto machine = machineOf(::machine(
      "a", state("a", to("c", isFired("back"))) + "," +
               state("c",
                     to("a") + "," + to("d", isFired("go")) + "," +
                         to("b", isFired("go")),
                     R"("entryActions":[{"type":"Fire","inputName":"go"}],)") +
               "," + state("b", "") + "," +
               state("d", to("a", isFired("go")))));
  Stage stage;
  PhLottieMachineRun run(*machine, stage);
  run.fire("go"); // nobody is waiting for it, and it is gone
  EXPECT_EQ(stage.take(), "a! ");
  run.fire("back");
  EXPECT_EQ(stage.take(), "c d ");
}

TEST(PhLottieMachineTest, TheGlobalStateGoesFirstFromEverywhere) {
  const auto machine = machineOf(::machine(
      "home",
      R"({"type":"GlobalState","name":"home","transitions":[)" +
          to("b", is("Numeric", "n", "Equal", "2")) + "," +
          to("a", isFired("go")) + R"(],"entryActions":[)" + tell("in") +
          R"(],"exitActions":[)" + tell("out") + "]}," +
          state("a", to("c", isFired("go")) + "," + to("c", isFired("back"))) +
          "," + state("b", to("c", isFired("back"))) + "," + state("c", "")));
  ASSERT_TRUE(machine);
  EXPECT_EQ(machine->global, 0);
  Stage stage;
  PhLottieMachineRun run(*machine, stage);
  EXPECT_EQ(run.state().name, "home");
  run.fire("go");
  EXPECT_EQ(stage.take(), "\"in\" \"out\" a ");
  run.fire("go"); // there already, so it is for the state
  EXPECT_EQ(stage.take(), "c ");
  run.setInput("n", 2.0);
  EXPECT_EQ(stage.take(), "b ");
  run.setInput("n", 2.0); // and is not begun again
  EXPECT_EQ(stage.take(), "");
  run.fire("back"); // the guard still holds: back it is
  EXPECT_EQ(stage.take(), "c b ");
}

TEST(PhLottieMachineTest, DoesItsActionsInTurn) {
  const auto machine = machineOf(::machine(
      "a",
      state("a", to("b", is("Numeric", "n", "Equal", "5")),
            R"("exitActions":[)" + tell("left") + "],") +
          "," +
          state("b", "",
                R"("entryActions":[{"type":"Increment","inputName":"n"},)"
                R"({"type":"Decrement","inputName":"n","value":"$most"},)"
                R"({"type":"SetFrame","value":"$n"},)"
                R"({"type":"SetProgress","value":0.5},)"
                R"({"type":"Reset","inputName":"n"},)"
                R"({"type":"SetString","inputName":"s","value":"$nothing"},)"
                R"({"type":"SetTheme","value":"$s"},)"
                R"({"type":"SetBoolean","inputName":"b","value":true},)"
                R"({"type":"Toggle","inputName":"b"}],)"),
      R"({"type":"Click","actions":[)"
      R"({"type":"SetNumeric","inputName":"n","value":4},)"
      R"({"type":"Increment","inputName":"n","value":1}]})"));
  ASSERT_TRUE(machine);
  ASSERT_EQ(machine->leftOut, "");
  Stage stage;
  PhLottieMachineRun run(*machine, stage);
  const Layers nothing;
  run.press(0, &nothing);
  EXPECT_EQ(stage.take(), "a! ");
  run.release(0, &nothing);
  EXPECT_EQ(stage.take(), "\"left\" b frame:3 progress:0.5 theme:$nothing ");
  EXPECT_EQ(run.input("n"), Value(1.0));
  EXPECT_EQ(run.input("b"), Value(false));
}

TEST(PhLottieMachineTest, IsOnItsWayForAWhile) {
  const std::string blend = R"({"type":"Tweened","toState":"b","duration":0.5,)"
                            R"("easing":[0.1,0.2,0.3,1.4],"guards":[)" +
                            isFired("go") + "]}";
  const auto machine = machineOf(::machine(
      "a", state("a", blend, R"("exitActions":[)" + tell("left") + "],") + "," +
               state("b", to("c", isFired("back")),
                     R"("entryActions":[)" + tell("there") + "],") +
               "," + state("c", "")));
  ASSERT_TRUE(machine);
  EXPECT_FLOAT_EQ(machine->states[0].transitions[0].arrive.y(), 1.4f);
  Stage stage;
  PhLottieMachineRun run(*machine, stage);
  run.blended(); // it is not
  run.fire("go");
  EXPECT_EQ(stage.take(), "a! \"left\" ~b:0.5 ");
  EXPECT_TRUE(run.isBlending());
  EXPECT_EQ(run.state().name, "a");
  run.fire("back"); // seen once it is there
  EXPECT_EQ(stage.take(), "");
  run.blended();
  EXPECT_EQ(stage.take(), "b! \"there\" c ");

  // Where there is no way to go it is there at once.
  stage.blends = false;
  PhLottieMachineRun another(*machine, stage);
  another.fire("go");
  EXPECT_EQ(stage.take(), "a! \"left\" b \"there\" ");
}

TEST(PhLottieMachineTest, HearsOfPointers) {
  const auto on = [](const std::string &what, const std::string &layer) {
    return R"({"type":")" + what + "\"," +
           (layer.empty() ? "" : R"("layerName":")" + layer + "\",") +
           R"("actions":[)" + tell(what.substr(0, 9) + layer) + "]}";
  };
  std::string all;
  for (const char *what :
       {"PointerEnter", "PointerExit", "PointerDown", "PointerUp", "Click"})
    for (const char *layer : {"", "x", "y"})
      all += (all.empty() ? "" : ",") + on(what, layer);
  const auto machine = machineOf(::machine("a", state("a", ""), all));
  ASSERT_TRUE(machine);
  EXPECT_EQ(machine->layers, (std::vector<std::string>{"x", "y"}));
  EXPECT_TRUE(machine->takesPointer);
  EXPECT_TRUE(machine->takesHover);
  Stage stage;
  PhLottieMachineRun run(*machine, stage);
  stage.take();
  const Layers none, x{"x"}, y{"y"}, both{"x", "y"};
  run.move(0, &none);
  EXPECT_EQ(stage.take(), "\"PointerEn\" ");
  run.move(0, &x);
  EXPECT_EQ(stage.take(), "\"PointerEnx\" ");
  run.move(0, &both);
  EXPECT_EQ(stage.take(), "\"PointerEny\" ");
  run.press(0, &both);
  EXPECT_EQ(stage.take(), "\"PointerDo\" \"PointerDox\" \"PointerDoy\" ");
  run.move(0, &y);
  EXPECT_EQ(stage.take(), "\"PointerExx\" ");
  // Let go of on what it was pressed on, and not on what it slid onto.
  run.release(0, &y);
  EXPECT_EQ(stage.take(), "\"PointerUp\" \"PointerUpy\" \"Click\" \"Clicky\" ");
  run.leave(0);
  EXPECT_EQ(stage.take(), "\"PointerEx\" \"PointerExy\" ");
  run.leave(0);
  EXPECT_EQ(stage.take(), "");

  // A finger was not there before, and is not after it.
  run.press(7, &x);
  EXPECT_EQ(stage.take(), "\"PointerEn\" \"PointerEnx\" "
                          "\"PointerDo\" \"PointerDox\" ");
  run.release(7, &x);
  EXPECT_EQ(stage.take(), "\"PointerUp\" \"PointerUpx\" \"Click\" \"Clickx\" "
                          "\"PointerEx\" \"PointerExx\" ");
  // Let go of outside of it all it did nothing.
  run.press(7, &x);
  stage.take();
  run.move(7, nullptr);
  EXPECT_EQ(stage.take(), "\"PointerEx\" \"PointerExx\" ");
  run.release(7, nullptr);
  EXPECT_EQ(stage.take(), "");
}

TEST(PhLottieMachineTest, HearsWhenAStateIsOver) {
  const auto machine = machineOf(
      ::machine("a", state("a", to("b", isFired("go"))) + "," + state("b", ""),
                R"({"type":"OnLoopComplete","stateName":"a","actions":[)" +
                    tell("round") +
                    R"(]},{"type":"OnComplete","stateName":"a","actions":[)"
                    R"({"type":"Fire","inputName":"go"}]},)"
                    R"({"type":"OnComplete","stateName":"b","actions":[)" +
                    tell("b") + "]}"));
  Stage stage;
  PhLottieMachineRun run(*machine, stage);
  run.played(2, false);
  EXPECT_EQ(stage.take(), "a! \"round\" \"round\" ");
  // The end of the one is not that of the other.
  run.played(1, true);
  EXPECT_EQ(stage.take(), "\"round\" b ");
  run.played(0, true);
  EXPECT_EQ(stage.take(), "\"b\" ");
}

TEST(PhLottieMachineTest, AFinalStateIsNotLeft) {
  const auto machine = machineOf(::machine(
      "a", R"({"type":"GlobalState","name":"all","transitions":[)" +
               to("a", isFired("back")) + "]}," +
               state("a", to("b", isFired("go"))) + "," +
               state("b", to("a", isFired("go")), R"("final":true,)")));
  Stage stage;
  PhLottieMachineRun run(*machine, stage);
  run.fire("go");
  run.fire("go");
  run.fire("back");
  EXPECT_EQ(stage.log, "a! b ");
}

TEST(PhLottieMachineTest, StopsWhereItGoesRoundWithoutAnEnd) {
  const auto machine = machineOf(
      ::machine("a", state("a", to("b", isFired("go"))) + "," +
                         state("b", to("c")) + "," + state("c", to("b"))));
  Stage stage;
  PhLottieMachineRun run(*machine, stage);
  EXPECT_EQ(run.problem(), "");
  run.fire("go");
  EXPECT_EQ(run.problem(),
            "The state machine m goes round without an end, and was stopped.");
  EXPECT_LT(stage.take().size(), 1000u);
  run.fire("go");
  EXPECT_EQ(stage.take(), "");
}
