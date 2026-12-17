// Groups that are started, and State Machines that run them one at a time.

#include <command/PhCommandServer.hpp>
#include <command/graph/PhUnpackGraphCommand.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphRun.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/PhGroupNode.hpp>
#include <graph/nodes/flow/PhOnceNode.hpp>
#include <graph/nodes/flow/PhStateMachineNode.hpp>
#include <graph/nodes/flow/PhWaitUntilNode.hpp>
#include <graph/nodes/graph/PhGraphInputNode.hpp>
#include <graph/nodes/graph/PhGraphOutputNode.hpp>
#include <graph/nodes/math/PhMathNode.hpp>
#include <graph/nodes/time/PhDelayNode.hpp>
#include <graph/run/PhGraphRunRecord.hpp>
#include "PhGraphAssetsTest.hpp"

#include <functional>
#include <memory>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

namespace {

using PhStateMachineTest = PhGraphAssetsTest;

template <typename T> T *addIn(PhContainerNode *group) {
  return static_cast<T *>(group->addNode(std::make_shared<T>()));
}

void wireIn(PhContainerNode *group, PhGraphNode *from, const char *output,
            PhGraphNode *to, const char *input) {
  ASSERT_NE(from->findOutput(output), nullptr) << output;
  ASSERT_NE(to->findInput(input), nullptr) << input;
  ASSERT_NE(group->container().connect(from->findOutput(output),
                                       to->findInput(input)),
            nullptr)
      << from->getName() << "." << output << " -> " << to->getName() << "."
      << input;
}

struct Faces {
  PhGraphInputNode *input = nullptr;
  PhGraphOutputNode *output = nullptr;
};

Faces facesOf(PhContainerNode *group) {
  Faces faces;
  for (auto *node : group->container().getNodes()) {
    if (auto *input = dynamic_cast<PhGraphInputNode *>(node))
      faces.input = input;
    if (auto *output = dynamic_cast<PhGraphOutputNode *>(node))
      faces.output = output;
  }
  return faces;
}

PhGraphNode *named(PhContainerNode *group, const std::string &name) {
  for (auto *node : group->container().getNodes())
    if (node->getName() == name)
      return node;
  return nullptr;
}

// How many pulses the counter called `name` in it has had.
int countOf(PhContainerNode *group, const std::string &name) {
  const auto *counter = named(group, name);
  if (!counter)
    return -1;
  const PhVariant value = counter->findOutput("count")->value();
  return value.isValid() ? std::stoi(phValueText(value)) : 0;
}

void pulse(PhGraphNode *node, const char *input) {
  node->findInput(input)->receivePulse();
}

uint64_t pulses(const PhGraphNode *node, const char *output) {
  return node->findOutput(output)->revision();
}

std::string textOf(const PhGraphNode *node, const char *output) {
  return phValueText(node->findOutput(output)->value());
}

// Once started it works for `seconds`, then finishes; ended early, it takes
// `tidy` s to put things in order. "Started" and "Tidied" count both.
template <typename State = PhGroupNode>
State *makeState(PhContainerNode *in, const std::string &name, double seconds,
                 double tidy = -1.0) {
  auto *state = addIn<State>(in);
  if constexpr (std::is_same_v<State, PhGroupNode>)
    state->setMode(PhGraphMode::Started);
  state->setName(name);
  const Faces faces = facesOf(state);
  auto *work = addIn<PhDelayNode>(state);
  work->setDelaySeconds(seconds);
  wireIn(state, faces.input, "started", work, "in");
  wireIn(state, work, "out", faces.output, "finish");
  auto *started = addIn<PhPulseCountNode>(state);
  started->setName("Started");
  wireIn(state, faces.input, "started", started, "in");
  if (tidy >= 0.0) {
    auto *tidying = addIn<PhDelayNode>(state);
    tidying->setDelaySeconds(tidy);
    auto *tidied = addIn<PhPulseCountNode>(state);
    tidied->setName("Tidied");
    wireIn(state, faces.input, "stopping", tidying, "in");
    wireIn(state, tidying, "out", tidied, "in");
  }
  return state;
}

// A Group that is started, in the graph of `scene`.
PhGroupNode *startedIn(PhGraphScene &scene) {
  auto *group = add<PhGroupNode>(scene);
  group->setMode(PhGraphMode::Started);
  return group;
}

void play(PhGraphScene &scene) {
  scene.load();
  scene.start();
  scene.update(0.01);
}

// Steps of 10 ms while `going` holds: how long that took.
double stepWhile(PhGraphScene &scene, const std::function<bool()> &going,
                 double most = 5.0) {
  double time = 0.0;
  for (; going() && time < most; time += 0.01)
    scene.update(0.01);
  EXPECT_LT(time, most);
  return time;
}

int goingStates(const PhContainerNode *machine) {
  int going = 0;
  for (const auto *node : machine->container().getNodes())
    if (const auto *state = dynamic_cast<const PhStartableNode *>(node))
      going += state->isGoing();
  return going;
}

// What a machine went through as the steps went by.
struct Watched {
  std::vector<std::string> states;
  bool twoAtOnce = false;
  bool stateShown = true;
};

Watched watch(PhGraphScene &scene, PhStateMachineNode *machine,
              const std::function<bool()> &going, double most = 5.0) {
  Watched watched;
  const auto look = [&] {
    watched.twoAtOnce |= goingStates(machine) > 1;
    const std::string now = machine->currentState();
    watched.stateShown &= textOf(machine, "state") == now;
    if (!now.empty() &&
        (watched.states.empty() || watched.states.back() != now))
      watched.states.push_back(now);
  };
  look();
  stepWhile(
      scene,
      [&] {
        look();
        return going();
      },
      most);
  return watched;
}

using Names = std::vector<std::string>;

// Waiting -> Search -> Grasp -> Carry, then done; "stop" leads to Waiting
// from any of them.
struct Arm {
  PhStateMachineNode *machine;
  PhGroupNode *waiting, *search, *grasp, *carry;
};

Arm makeArm(PhGraphScene &scene, double grasping = 0.05) {
  Arm arm{};
  arm.machine = add<PhStateMachineNode>(scene);
  auto *machine = arm.machine;
  const Faces faces = facesOf(machine);
  faces.input->setInputs({"stop (pulse)"});
  arm.waiting = makeState(machine, "Waiting", 0.05);
  arm.search = makeState(machine, "Search", 0.05);
  arm.grasp = makeState(machine, "Grasp", grasping, 0.1);
  arm.carry = makeState(machine, "Carry", 0.05);
  wireIn(machine, faces.input, "started", arm.waiting, "start");
  wireIn(machine, arm.waiting, "done", arm.search, "start");
  wireIn(machine, arm.search, "done", arm.grasp, "start");
  wireIn(machine, arm.grasp, "done", arm.carry, "start");
  wireIn(machine, arm.carry, "done", faces.output, "finish");
  wireIn(machine, faces.input, "stop", arm.waiting, "start");
  return arm;
}

} // namespace

TEST_F(PhStateMachineTest, AStateRunsWhatIsInIt) {
  PhGraphScene scene;
  auto *state = startedIn(scene);
  const Faces faces = facesOf(state);
  ASSERT_NE(faces.input, nullptr);
  ASSERT_NE(faces.output, nullptr);
  EXPECT_NE(state->findInput("start"), nullptr);
  EXPECT_NE(state->findOutput("done"), nullptr);
  EXPECT_EQ(state->findInput("speed"), nullptr);
  // What it is in it declares are its pins.
  faces.input->setInputs({"speed (number) = 2"});
  faces.output->setOutputs({"motor (number)"});
  ASSERT_NE(state->findInput("speed"), nullptr);
  ASSERT_NE(state->findOutput("motor"), nullptr);

  auto *work = addIn<PhDelayNode>(state);
  work->setDelaySeconds(0.1);
  auto *started = addIn<PhPulseCountNode>(state);
  started->setName("Started");
  auto *times = addIn<PhMathNode>(state);
  times->setOperation(PhMathNode::Operation::Multiply);
  times->findInput("b")->setValue(PhVariant(10.0));
  wireIn(state, faces.input, "speed", times, "a");
  wireIn(state, times, "out", faces.output, "motor");
  wireIn(state, faces.input, "started", work, "in");
  wireIn(state, faces.input, "started", started, "in");
  wireIn(state, work, "out", faces.output, "finish");
  EXPECT_TRUE(state->status().severity == PhSeverity::Ok)
      << state->status().message;

  play(scene);
  EXPECT_FALSE(state->isGoing());
  pulse(state, "start");
  scene.update(0.01);
  EXPECT_TRUE(state->isGoing());
  EXPECT_EQ(textOf(state, "running"), "true");
  EXPECT_EQ(textOf(state, "motor"), "20");
  EXPECT_NEAR(stepWhile(scene, [&] { return state->isGoing(); }), 0.09, 0.025);
  EXPECT_EQ(pulses(state, "done"), 1u);
  EXPECT_EQ(textOf(state, "running"), "false");

  // The same nodes start again, as if new.
  pulse(state, "start");
  scene.update(0.01);
  EXPECT_NEAR(stepWhile(scene, [&] { return state->isGoing(); }), 0.09, 0.025);
  EXPECT_EQ(pulses(state, "done"), 2u);
  EXPECT_EQ(countOf(state, "Started"), 2);
  EXPECT_EQ(pulses(state, "failed") + pulses(state, "cancelled"), 0u);
  scene.stop();
}

TEST_F(PhStateMachineTest, CancelledAStatePutsThingsInOrderFirst) {
  PhGraphScene top;
  auto *work = startedIn(top);
  const Faces faces = facesOf(work);
  auto *delay = addIn<PhDelayNode>(work);
  delay->setDelaySeconds(10.0);
  auto *tidying = addIn<PhDelayNode>(work);
  tidying->setDelaySeconds(0.1);
  auto *tidied = addIn<PhPulseCountNode>(work);
  tidied->setName("Tidied");
  wireIn(work, faces.input, "started", delay, "in");
  wireIn(work, delay, "out", faces.output, "finish");
  wireIn(work, faces.input, "stopping", tidying, "in");
  wireIn(work, tidying, "out", tidied, "in");

  play(top);
  pulse(work, "start");
  top.update(0.01);
  pulse(work, "cancel");
  top.update(0.01);
  EXPECT_TRUE(work->isGoing());
  EXPECT_TRUE(work->isStopping());
  EXPECT_NEAR(stepWhile(top, [&] { return work->isGoing(); }), 0.1, 0.03);
  EXPECT_EQ(countOf(work, "Tidied"), 1);
  EXPECT_EQ(pulses(work, "cancelled"), 1u);
  EXPECT_EQ(pulses(work, "done") + pulses(work, "failed"), 0u);
  top.stop();
}

TEST_F(PhStateMachineTest, ItsPinsAreWhatItDeclaresAndAreReadBack) {
  PhGraphScene scene;
  auto *state = startedIn(scene);
  state->setName("Work");
  const Faces faces = facesOf(state);
  faces.input->setInputs({"speed (number) = 2", "go (pulse)"});
  faces.output->setOutputs({"went (pulse)"});
  auto *once = addIn<PhOnceNode>(state);
  wireIn(state, faces.input, "go", once, "in");
  wireIn(state, once, "out", faces.output, "went");
  auto *speed = add<PhMathNode>(scene);
  wire(scene, speed, "out", state, "speed");

  // No longer declared, a wired pin stays for its wire and says so.
  faces.input->setInputs({"go (pulse)"});
  ASSERT_NE(state->findInput("speed"), nullptr);
  EXPECT_TRUE(state->status().severity == PhSeverity::Warning);
  faces.input->setInputs({"speed (number) = 2", "go (pulse)"});
  EXPECT_TRUE(state->status().severity == PhSeverity::Ok)
      << state->status().message;

  const std::string file = (root / "states.graph").string();
  ASSERT_TRUE(scene.saveToFile(file));
  PhGraphScene read;
  ASSERT_TRUE(read.loadFromFile(file));
  PhGroupNode *back = nullptr;
  for (auto *node : read.graph().getNodes())
    if (auto *found = dynamic_cast<PhGroupNode *>(node))
      back = found;
  ASSERT_NE(back, nullptr);
  EXPECT_EQ(back->getName(), "Work");
  ASSERT_NE(back->findInput("speed"), nullptr);
  ASSERT_NE(back->findInput("go"), nullptr);
  ASSERT_NE(back->findOutput("went"), nullptr);
  EXPECT_EQ(facesOf(back).input->inputs().size(), 2u);
  bool wired = false;
  for (const auto *connection : read.graph().getConnections())
    wired |= connection->toPort() == back->findInput("speed");
  EXPECT_TRUE(wired);

  // And it runs as it did: a pulse goes in and comes out.
  play(read);
  pulse(back, "start");
  read.update(0.01);
  pulse(back, "go");
  read.update(0.01);
  read.update(0.01);
  EXPECT_EQ(pulses(back, "went"), 1u);
  read.stop();
}

TEST_F(PhStateMachineTest, AMachineGoesFromStateToState) {
  PhGraphScene scene;
  const Arm arm = makeArm(scene);
  EXPECT_NE(arm.machine->findOutput("state"), nullptr);
  EXPECT_NE(arm.machine->findInput("stop"), nullptr);
  // What runs a robot has no time limit; an embedded Graph, as any Graph, has.
  EXPECT_EQ(facesOf(arm.machine).input->timeout(), 0.0);
  EXPECT_GT(facesOf(arm.grasp).input->timeout(), 0.0);
  play(scene);
  pulse(arm.machine, "start");
  scene.update(0.01);
  const Watched watched =
      watch(scene, arm.machine, [&] { return arm.machine->isGoing(); });
  EXPECT_EQ(watched.states, (Names{"Waiting", "Search", "Grasp", "Carry"}));
  EXPECT_FALSE(watched.twoAtOnce);
  EXPECT_TRUE(watched.stateShown);
  EXPECT_EQ(pulses(arm.machine, "done"), 1u);
  EXPECT_EQ(textOf(arm.machine, "state"), "");
  EXPECT_EQ(arm.machine->currentState(), "");
  for (auto *state : {arm.waiting, arm.search, arm.grasp, arm.carry})
    EXPECT_EQ(countOf(state, "Started"), 1) << state->getName();
  scene.stop();
}

TEST_F(PhStateMachineTest, TheNextStateWaitsForTheLastToPutThingsInOrder) {
  PhGraphScene scene;
  const Arm arm = makeArm(scene, 10.0);
  play(scene);
  pulse(arm.machine, "start");
  scene.update(0.01);
  stepWhile(scene, [&] { return !arm.grasp->isGoing(); });
  scene.update(0.01);
  ASSERT_EQ(arm.machine->currentState(), "Grasp");

  // As a script or an agent would, without a wire.
  arm.machine->pulse("stop");
  scene.update(0.01);
  EXPECT_TRUE(arm.grasp->isStopping());
  EXPECT_EQ(arm.machine->currentState(), "Grasp");
  const Watched watched =
      watch(scene, arm.machine, [&] { return !arm.waiting->isGoing(); });
  EXPECT_FALSE(watched.twoAtOnce);
  EXPECT_EQ(watched.states, (Names{"Grasp", "Waiting"}));
  EXPECT_EQ(countOf(arm.grasp, "Tidied"), 1);
  EXPECT_EQ(pulses(arm.grasp, "cancelled"), 1u);
  EXPECT_EQ(countOf(arm.waiting, "Started"), 2);
  // Waiting leads to Search again: the machine goes on.
  EXPECT_TRUE(arm.machine->isGoing());
  scene.stop();
}

// A run's record says which states it went through, when, and which pin led
// there: what the editor shows of a run that is over.
TEST_F(PhStateMachineTest, ARunWritesDownTheWayThroughTheStates) {
  PhGraphScene scene;
  const Arm arm = makeArm(scene, 10.0);
  auto run = std::make_shared<PhGraphRun>();
  run->record = std::make_shared<PhGraphRunRecord>();
  run->record->know({{arm.machine->getId(), "machine"}});
  scene.graph().beginRun(run);
  play(scene);
  pulse(arm.machine, "start");
  scene.update(0.01);
  stepWhile(scene, [&] { return !arm.grasp->isGoing(); });
  arm.machine->pulse("stop");
  stepWhile(scene, [&] { return !arm.waiting->isGoing(); });
  scene.update(0.01);

  const auto steps = run->record->steps();
  const auto machine =
      std::ranges::find(steps, std::string("machine"), &PhGraphRunStep::nodeId);
  ASSERT_NE(machine, steps.end());
  const std::string input = facesOf(arm.machine).input->getName();
  using Move = std::tuple<std::string, std::string, std::string>;
  std::vector<Move> moves;
  double last = -1.0;
  for (const auto &transition : machine->transitions) {
    moves.emplace_back(transition.from, transition.to, transition.via);
    EXPECT_GE(transition.at, last);
    last = transition.at;
  }
  EXPECT_EQ(moves, (std::vector<Move>{{"", "Waiting", input + ".started"},
                                      {"Waiting", "Search", "Waiting.done"},
                                      {"Search", "Grasp", "Search.done"},
                                      {"Grasp", "Waiting", input + ".stop"}}));
  scene.stop();
}

TEST_F(PhStateMachineTest, AStopIsNotLostToAStateThatFinishesJustThen) {
  PhGraphScene scene;
  const Arm arm = makeArm(scene);
  // Search works for a long time.
  dynamic_cast<PhDelayNode *>(named(arm.search, "Delay"))->setDelaySeconds(10);
  play(scene);
  pulse(arm.machine, "start");
  scene.update(0.01);
  stepWhile(scene, [&] { return !arm.search->isGoing(); });
  scene.update(0.01);
  ASSERT_EQ(arm.machine->currentState(), "Search");

  // Search finishes in the very step "stop" comes in.
  pulse(arm.machine, "stop");
  scene.update(20.0);
  scene.update(0.01);
  EXPECT_EQ(arm.machine->currentState(), "Waiting");
  EXPECT_EQ(countOf(arm.grasp, "Started"), 0);
  scene.stop();
}

TEST_F(PhStateMachineTest, OfWaysTakenWhileItWaitsTheLastCounts) {
  PhGraphScene scene;
  const Arm arm = makeArm(scene, 10.0);
  facesOf(arm.machine).input->setInputs({"stop (pulse)", "home (pulse)"});
  wireIn(arm.machine, facesOf(arm.machine).input, "home", arm.carry, "start");
  play(scene);
  pulse(arm.machine, "start");
  scene.update(0.01);
  stepWhile(scene, [&] { return !arm.grasp->isGoing(); });
  scene.update(0.01);

  // Two at once: one of them.
  pulse(arm.machine, "stop");
  pulse(arm.machine, "home");
  scene.update(0.01);
  // Then another while Grasp puts things in order: that one.
  scene.update(0.01);
  pulse(arm.machine, "home");
  const Watched watched =
      watch(scene, arm.machine, [&] { return arm.grasp->isGoing(); });
  scene.update(0.01);
  EXPECT_FALSE(watched.twoAtOnce);
  EXPECT_EQ(arm.machine->currentState(), "Carry");
  EXPECT_EQ(countOf(arm.waiting, "Started"), 1);
  scene.stop();
}

TEST_F(PhStateMachineTest, AStateMayLeadToItself) {
  PhGraphScene scene;
  auto *machine = add<PhStateMachineNode>(scene);
  const Faces faces = facesOf(machine);
  faces.input->setInputs({"again (pulse)"});
  auto *look = makeState(machine, "Look", 0.05);
  auto *hold = makeState(machine, "Hold", 10.0, 0.05);
  wireIn(machine, faces.input, "started", look, "start");
  wireIn(machine, look, "done", look, "start");
  wireIn(machine, faces.input, "again", hold, "start");
  play(scene);
  pulse(machine, "start");
  scene.update(0.01);
  for (int i = 0; i < 40; ++i)
    scene.update(0.01);
  EXPECT_GE(countOf(look, "Started"), 5);
  EXPECT_EQ(machine->currentState(), "Look");

  // Led to from where it is, it starts over once it has put things in order.
  pulse(machine, "again");
  scene.update(0.01);
  scene.update(0.01);
  ASSERT_EQ(machine->currentState(), "Hold");
  pulse(machine, "again");
  scene.update(0.01);
  EXPECT_TRUE(hold->isStopping());
  stepWhile(scene, [&] { return countOf(hold, "Started") < 2; });
  EXPECT_EQ(countOf(hold, "Tidied"), 1);
  EXPECT_EQ(machine->currentState(), "Hold");
  scene.stop();
}

TEST_F(PhStateMachineTest, AFailureNothingTakesUpFailsTheMachine) {
  PhGraphScene scene;
  auto *machine = add<PhStateMachineNode>(scene);
  const Faces faces = facesOf(machine);
  auto *fails = makeState(machine, "Fails", 10.0);
  auto *wait = addIn<PhWaitUntilNode>(fails);
  wait->setTimeout(0.05);
  wireIn(fails, facesOf(fails).input, "started", wait, "start");
  wireIn(machine, faces.input, "started", fails, "start");
  play(scene);
  pulse(machine, "start");
  scene.update(0.01);
  stepWhile(scene, [&] { return machine->isGoing(); });
  EXPECT_EQ(pulses(fails, "failed"), 1u);
  EXPECT_EQ(pulses(machine, "failed"), 1u);
  EXPECT_EQ(textOf(machine, "error"),
            "Fails: Wait Until: still waiting after 0.05 s");
  scene.stop();
}

TEST_F(PhStateMachineTest, CancelledItLetsItsStatePutThingsInOrder) {
  PhGraphScene scene;
  const Arm arm = makeArm(scene, 10.0);
  play(scene);
  pulse(arm.machine, "start");
  scene.update(0.01);
  stepWhile(scene, [&] { return !arm.grasp->isGoing(); });
  scene.update(0.01);
  pulse(arm.machine, "cancel");
  scene.update(0.01);
  EXPECT_TRUE(arm.machine->isGoing());
  EXPECT_NEAR(stepWhile(scene, [&] { return arm.machine->isGoing(); }), 0.1,
              0.03);
  EXPECT_EQ(countOf(arm.grasp, "Tidied"), 1);
  EXPECT_EQ(pulses(arm.machine, "cancelled"), 1u);
  EXPECT_EQ(textOf(arm.machine, "state"), "");
  // Started again, it begins from the beginning.
  pulse(arm.machine, "start");
  scene.update(0.01);
  EXPECT_EQ(arm.machine->currentState(), "Waiting");
  scene.stop();
}

TEST_F(PhStateMachineTest, AStateMayBeAMachine) {
  PhGraphScene scene;
  auto *machine = add<PhStateMachineNode>(scene);
  const Faces faces = facesOf(machine);
  auto *pick = addIn<PhStateMachineNode>(machine);
  pick->setName("Pick");
  const Faces inner = facesOf(pick);
  auto *search = makeState(pick, "Search", 0.05);
  auto *grasp = makeState(pick, "Grasp", 0.05);
  wireIn(pick, inner.input, "started", search, "start");
  wireIn(pick, search, "done", grasp, "start");
  wireIn(pick, grasp, "done", inner.output, "finish");
  auto *carry = makeState(machine, "Carry", 0.05);
  wireIn(machine, faces.input, "started", pick, "start");
  wireIn(machine, pick, "done", carry, "start");
  wireIn(machine, carry, "done", faces.output, "finish");

  play(scene);
  pulse(machine, "start");
  scene.update(0.01);
  Names inside;
  const Watched watched = watch(scene, machine, [&] {
    if (const auto now = pick->currentState();
        !now.empty() && (inside.empty() || inside.back() != now))
      inside.push_back(now);
    return machine->isGoing();
  });
  EXPECT_EQ(watched.states, (Names{"Pick", "Carry"}));
  EXPECT_EQ(inside, (Names{"Search", "Grasp"}));
  EXPECT_EQ(pulses(machine, "done"), 1u);
  scene.stop();
}

TEST_F(PhStateMachineTest, ReadBackAMachineRunsAsItDid) {
  PhGraphScene scene;
  makeArm(scene);
  const std::string file = (root / "arm.graph").string();
  ASSERT_TRUE(scene.saveToFile(file));
  PhGraphScene read;
  ASSERT_TRUE(read.loadFromFile(file));
  PhStateMachineNode *machine = nullptr;
  for (auto *node : read.graph().getNodes())
    if (auto *found = dynamic_cast<PhStateMachineNode *>(node))
      machine = found;
  ASSERT_NE(machine, nullptr);
  EXPECT_EQ(goingStates(machine), 0);
  EXPECT_NE(machine->findInput("stop"), nullptr);
  play(read);
  pulse(machine, "start");
  read.update(0.01);
  const Watched watched =
      watch(read, machine, [&] { return machine->isGoing(); });
  EXPECT_EQ(watched.states, (Names{"Waiting", "Search", "Grasp", "Carry"}));
  EXPECT_EQ(pulses(machine, "done"), 1u);
  read.stop();
}

TEST_F(PhStateMachineTest, AStateOrAMachineBecomesAGraphOfItsOwn) {
  PhGraphScene scene;
  auto &runs = runServer();
  auto *state = startedIn(scene);
  state->setName("Work");
  {
    const Faces faces = facesOf(state);
    faces.input->setInputs({"speed (number) = 2"});
    auto *work = addIn<PhDelayNode>(state);
    work->setDelaySeconds(0.1);
    wireIn(state, faces.input, "started", work, "in");
    wireIn(state, work, "out", faces.output, "finish");
  }
  const Arm arm = makeArm(scene);
  arm.machine->setName("Arm");
  auto *count = add<PhPulseCountNode>(scene);
  wire(scene, state, "done", count, "in");
  wire(scene, arm.machine, "done", count, "in");

  ASSERT_EQ(runs.extractGraph(state, "assets://Work.asset").severity,
            PhSeverity::Ok);
  ASSERT_EQ(runs.extractGraph(arm.machine, "assets://Arm.asset").severity,
            PhSeverity::Ok);
  const auto partNamed = [&](const std::string &name) {
    for (auto *node : scene.graph().getNodes())
      if (auto *part = dynamic_cast<PhGraphPartNode *>(node);
          part && part->getName() == name)
        return part;
    return static_cast<PhGraphPartNode *>(nullptr);
  };
  auto *work = partNamed("Work");
  auto *machine = partNamed("Arm");
  ASSERT_NE(work, nullptr);
  ASSERT_NE(machine, nullptr);
  ASSERT_NE(work->definition(), nullptr);
  EXPECT_TRUE(work->definition()->isGraph);
  EXPECT_TRUE(machine->definition()->isGraph);
  EXPECT_NE(work->findInput("speed"), nullptr);
  EXPECT_NE(machine->findInput("stop"), nullptr);

  // They do what they did, on the same wires.
  play(scene);
  pulse(work, "start");
  pulse(machine, "start");
  scene.update(0.01);
  EXPECT_NEAR(stepWhile(scene, [&] { return work->isGoing(); }), 0.09, 0.025);
  stepWhile(scene, [&] { return machine->isGoing(); });
  EXPECT_EQ(pulses(work, "done"), 1u);
  EXPECT_EQ(pulses(machine, "done"), 1u);
  EXPECT_EQ(textOf(count, "count"), "2");
  scene.stop();
}

TEST_F(PhStateMachineTest, AnUnpackedGraphIsAGroupThatPlaysAsItDid) {
  PhGraphScene work;
  {
    auto *input = add<PhGraphInputNode>(work);
    input->setInputs({"speed (number) = 2"});
    auto *delay = add<PhDelayNode>(work);
    delay->setDelaySeconds(0.1);
    auto *output = add<PhGraphOutputNode>(work);
    wire(work, input, "started", delay, "in");
    wire(work, delay, "out", output, "finish");
  }
  const std::string path = save("Work", work);

  PhGraphScene scene;
  auto *part = addPart(scene, path);
  ASSERT_NE(part->findInput("speed"), nullptr);
  auto *speed = add<PhMathNode>(scene);
  wire(scene, speed, "out", part, "speed");

  PhCommandServer commands;
  commands.execute(std::make_unique<PhUnpackGraphCommand>(part));
  PhGroupNode *group = nullptr;
  for (auto *node : scene.graph().getNodes())
    if (auto *found = dynamic_cast<PhGroupNode *>(node))
      group = found;
  ASSERT_NE(group, nullptr);
  EXPECT_EQ(group->mode(), PhGraphMode::Started);
  EXPECT_EQ(group->status().severity, PhSeverity::Ok)
      << group->status().message;
  ASSERT_NE(named(group, "Delay"), nullptr);
  ASSERT_NE(group->findInput("speed"), nullptr);

  // Its own now: saved with the graph it is in, and the Graph may go.
  const std::string file = (root / "unpacked.graph").string();
  ASSERT_TRUE(scene.saveToFile(file));
  std::filesystem::remove_all(root / "assets");
  PhGraphScene read;
  ASSERT_TRUE(read.loadFromFile(file));
  PhGroupNode *back = nullptr;
  for (auto *node : read.graph().getNodes())
    if (auto *found = dynamic_cast<PhGroupNode *>(node))
      back = found;
  ASSERT_NE(back, nullptr);
  EXPECT_EQ(back->mode(), PhGraphMode::Started);
  ASSERT_NE(named(back, "Delay"), nullptr);
  bool wired = false;
  for (const auto *connection : read.graph().getConnections())
    wired |= connection->toPort() == back->findInput("speed");
  EXPECT_TRUE(wired);

  play(read);
  pulse(back, "start");
  read.update(0.01);
  EXPECT_NEAR(stepWhile(read, [&] { return back->isGoing(); }), 0.09, 0.025);
  EXPECT_EQ(pulses(back, "done"), 1u);
  read.stop();
}

TEST_F(PhStateMachineTest, AGroupIsStartedOrSplicedIn) {
  PhGraphScene scene;
  auto *group = add<PhGroupNode>(scene);
  EXPECT_EQ(group->mode(), PhGraphMode::Always);
  EXPECT_FALSE(group->runsApart());
  const Faces faces = facesOf(group);
  ASSERT_NE(faces.input, nullptr);
  ASSERT_NE(faces.output, nullptr);
  EXPECT_EQ(group->findInput("start"), nullptr);

  group->setMode(PhGraphMode::Started);
  EXPECT_TRUE(group->runsApart());
  ASSERT_NE(group->findInput("start"), nullptr);
  EXPECT_NE(group->findOutput("done"), nullptr);
  auto *count = add<PhPulseCountNode>(scene);
  wire(scene, group, "done", count, "in");

  // Back to Always, a pin it has no more stays while it is wired.
  group->setMode(PhGraphMode::Always);
  EXPECT_EQ(group->findInput("start"), nullptr);
  EXPECT_NE(group->findOutput("done"), nullptr);
  EXPECT_EQ(group->status().severity, PhSeverity::Warning);
}
