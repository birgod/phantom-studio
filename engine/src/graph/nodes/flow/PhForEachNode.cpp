#include "graph/nodes/flow/PhForEachNode.hpp"

#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphInterfaceNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphRun.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/run/PhGraphDefinition.hpp"
#include "graph/run/PhGraphInstance.hpp"
#include "graph/run/PhGraphRunRecord.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <functional>
#include <map>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using Values = std::map<std::string, PhVariant>;
using List = std::vector<PhVariant>;

// How long one step may take, for a scene to keep its pace and a run to look at
// its clock.
constexpr auto kInScene = std::chrono::milliseconds(4);
constexpr auto kInRun = std::chrono::milliseconds(50);

double seconds(Clock::duration duration) {
  return std::chrono::duration<double>(duration).count();
}

bool isWired(const PhGraphNode &node, const PhGraphPort &input) {
  const auto *container = node.owningContainer();
  return container && std::ranges::any_of(container->connectionsForNode(&node),
                                          [&](const auto *wire) {
                                            return wire->toPort() == &input;
                                          });
}

} // namespace

struct PhForEachNode::Impl {
  struct Item {
    size_t index;
    std::unique_ptr<PhGraphInstance> instance;
    Clock::time_point last;
    uint64_t keeps; // the pulses "keep" had before it
  };
  // What came of an item: the values of `gathered`, or why not.
  struct Outcome {
    bool isKept = false;
    std::string error;
    List values;
  };
  // An output that is a list, and the pin inside that has an item's share.
  struct Gathered {
    std::string output;
    std::string pinId;
  };

  int parallel = 1;
  PhForEachOnError onError = PhForEachOnError::Stop;

  uint64_t seen = 0; // of "start"
  bool isGoing = false;
  bool isDueAgain = false; // started again while it was going
  bool isEnding = false;
  bool isCancelled = false;
  std::shared_ptr<List> items;
  PhArchive body;
  std::vector<std::pair<std::string, PhVariant>> given; // by the pin inside
  std::vector<Gathered> gathered;
  bool isKeepWired = false;
  std::vector<Outcome> outcomes;
  std::vector<Item> active;
  size_t next = 0;
  size_t over = 0;
  size_t failed = 0;
  std::string failure;
  std::stop_source stop;

  void open(PhForEachNode &node) {
    auto run = std::make_shared<PhGraphRun>();
    run->outer = node.run();
    if (run->outer)
      run->id = run->outer->id;
    run->stop = run->outer ? run->outer->stop : stop.get_token();
    if (run->outer && run->outer->record)
      run->record = std::make_shared<PhGraphRunRecord>();

    Item item{next, nullptr, Clock::now(), 0};
    item.instance =
        std::make_unique<PhGraphInstance>(body, node.name(), std::move(run));
    PhGraphInstance &instance = *item.instance;
    auto *in = instance.node(node.inputAnchor()->id());
    const auto *out = instance.node(node.outputAnchor()->id());
    in->findOutput("item")->setValue((*items)[next]);
    in->findOutput("index")->setValue(PhVariant(static_cast<int64_t>(next)));
    for (const auto &[pin, value] : given)
      if (auto *port = in->findPort(instance.ownId(pin)))
        port->setValue(value);
    instance.open();
    item.keeps = out->findInput("keep")->revision();
    instance.begin(*in, [in] { in->trigger("each"); });
    ++next;
    active.push_back(std::move(item));
  }

  void settle(PhForEachNode &node, Item &item) {
    PhGraphInstance &instance = *item.instance;
    const PhGraphRun &run = instance.run();
    Outcome &outcome = outcomes[item.index];
    ++over;
    const bool hasFailed = run.failed() && !isCancelled;
    if (hasFailed) {
      ++failed;
      outcome.error = run.failedNodeName().empty()
                          ? run.failure()
                          : run.failedNodeName() + ": " + run.failure();
      if (onError == PhForEachOnError::Stop && failure.empty()) {
        failure = std::format("item {}: {}", item.index + 1, outcome.error);
        end();
      }
    } else if (!isEnding) {
      auto *out = instance.node(node.outputAnchor()->id());
      instance.graph().readInputs(*out);
      outcome.isKept =
          !isKeepWired || out->findInput("keep")->revision() != item.keeps;
      for (const auto &list : gathered) {
        const auto *port = out->findPort(instance.ownId(list.pinId));
        outcome.values.push_back(port ? port->value() : PhVariant());
      }
    }
    if (run.record)
      node.run()->record->absorb(item.index, *run.record, hasFailed);
    // To be looked at, in a graph that goes on: no run keeps what they had.
    else if (over == items->size() || hasFailed)
      show(node.container(), instance);
  }

  static void show(PhGraphContainer &container, const PhGraphInstance &of) {
    for (auto *node : container.nodes()) {
      if (const auto *did = of.node(node->id()))
        for (auto *port : node->outputs())
          if (port->isData())
            if (const auto *had = did->findPort(of.ownId(port->id())))
              port->setValue(had->value());
      if (auto *group = dynamic_cast<PhContainerNode *>(node);
          group && group->ownsContents())
        show(group->container(), of);
    }
  }

  // Starts no more items, and ends those going on.
  void end() {
    if (std::exchange(isEnding, true))
      return;
    for (auto &item : active)
      item.instance->end();
  }

  void forget() {
    active.clear();
    outcomes.clear();
    given.clear();
    items.reset();
    body = {};
    isGoing = false;
  }
};

PhForEachNode::PhForEachNode()
    : PhContainerNode("For Each"), _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("start");
  addInput("items", "json");
  addOutput("results", "json");
  addOutput("count", "number");
  addOutput("failedCount", "number");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
  ensurePins();
}

PhForEachNode::~PhForEachNode() {
  _impl->stop.request_stop();
  _impl->active.clear();
}

// The pins of the two ends inside that no slot stands for.
void PhForEachNode::ensurePins() {
  auto *in = inputAnchor();
  if (!in->findOutput("each"))
    in->addExecOutput("each");
  if (!in->findOutput("item"))
    in->addOutput("item", "any");
  if (!in->findOutput("index"))
    in->addOutput("index", "number");
  auto *out = outputAnchor();
  if (!out->findInput("keep"))
    out->addExecInput("keep");
  if (!out->findInput("result"))
    out->addInput("result", "any");
}

void PhForEachNode::rebindInterface() {
  PhContainerNode::rebindInterface();
  ensurePins();
}

int PhForEachNode::parallel() const { return _impl->parallel; }
void PhForEachNode::setParallel(int count) {
  count = std::clamp(count, 1, 256);
  if (_impl->parallel == count)
    return;
  _impl->parallel = count;
  notifyPropertyChanged("parallel");
}

PhForEachOnError PhForEachNode::onError() const { return _impl->onError; }
void PhForEachNode::setOnError(PhForEachOnError what) {
  if (_impl->onError == what)
    return;
  _impl->onError = what;
  notifyPropertyChanged("onError");
}

int64_t PhForEachNode::finished() const {
  return static_cast<int64_t>(_impl->over);
}
int64_t PhForEachNode::total() const {
  return _impl->items ? static_cast<int64_t>(_impl->items->size()) : finished();
}

PhDiagnostic PhForEachNode::status() const {
  if (const std::string why = phWhyNotRun(container()); !why.empty())
    return PhDiagnostic::error(why);
  for (const auto &slot : interfaceSlots())
    if (slot.kind == PhGraphPortKind::Exec)
      return PhDiagnostic::warning("\"" + slot.name +
                                   "\" is a pulse, which does not pass into "
                                   "an item or out of one.");
  // Where nothing runs by itself: a run, a Graph, a OneShot Graph Scene.
  if (const auto *ownerGraph = graph();
      ownerGraph &&
      (ownerGraph->execution() == PhGraphExecution::OneShot ||
       ownerGraph->isModel() || ownerGraph->run()) &&
      !isWired(*this, *findInput("start")))
    return PhDiagnostic::warning(
        "Nothing starts it: wire what comes before it to \"start\".");
  return PhDiagnostic::ok({});
}

bool PhForEachNode::isGoing() const { return _impl->isGoing; }
bool PhForEachNode::needsGraphTick() const {
  return _impl->isGoing || _impl->isDueAgain;
}

void PhForEachNode::cancel() {
  if (!isGoing())
    return;
  _impl->isCancelled = true;
  _impl->end();
  advance();
}

std::string PhForEachNode::failureMessage() const { return _impl->failure; }

void PhForEachNode::process() {
  if (!isGoing()) {
    const uint64_t start = findInput("start")->revision();
    if (std::exchange(_impl->seen, start) == start)
      return;
    begin();
  }
  if (isGoing())
    advance();
}

void PhForEachNode::begin() {
  Impl &impl = *_impl;
  impl.forget();
  impl.isGoing = true;
  impl.isDueAgain = false;
  impl.isEnding = impl.isCancelled = false;
  impl.next = impl.over = impl.failed = 0;
  impl.failure.clear();
  impl.gathered.clear();
  impl.stop = std::stop_source();

  PhVariant items = findInput("items")->value();
  if (items.isString())
    items = phValueFromJson(items.toString()).value_or(items);
  impl.items = items.getAs<List>();
  if (!impl.items)
    impl.failure =
        items.isValid() ? "\"items\" is not a list" : "\"items\" has nothing";
  else if (const PhDiagnostic why = status(); why.severity == PhSeverity::Error)
    impl.failure = why.message;
  if (!impl.failure.empty()) {
    finish();
    return;
  }
  impl.outcomes.resize(impl.items->size());

  const PhArchive self = PhGraphArchive::saveNode(*this);
  impl.body = PhArchive::object(
      {{"nodes", self["nodes"]}, {"connections", self["connections"]}});
  impl.gathered.push_back(
      {"results", outputAnchor()->findInput("result")->id()});
  for (const auto &slot : interfaceSlots()) {
    const auto *outside = findPort(slot.externalPortId);
    if (slot.kind != PhGraphPortKind::Data || !outside)
      continue;
    if (slot.direction == PhGraphPortDirection::Input)
      impl.given.emplace_back(slot.proxyPortId, outside->value());
    else
      impl.gathered.push_back({outside->name(), slot.proxyPortId});
  }
  impl.isKeepWired =
      isWired(*outputAnchor(), *outputAnchor()->findInput("keep"));
}

void PhForEachNode::advance() {
  Impl &impl = *_impl;
  const auto current = run();
  const auto until = Clock::now() + (current ? kInRun : kInScene);
  for (;;) {
    bool hasMore = false;
    while (!impl.isEnding && impl.next < impl.items->size() &&
           impl.active.size() < static_cast<size_t>(impl.parallel)) {
      impl.open(*this);
      hasMore = true;
    }
    for (size_t i = 0; i < impl.active.size();) {
      auto &item = impl.active[i];
      const auto now = Clock::now();
      const double due = seconds(now - std::exchange(item.last, now));
      if (!item.instance->step(due)) {
        hasMore = hasMore || item.instance->graph().hasPulses();
        ++i;
        continue;
      }
      // Out of the list first: what it settles may end the others.
      Impl::Item over = std::move(item);
      impl.active.erase(impl.active.begin() + static_cast<ptrdiff_t>(i));
      impl.settle(*this, over);
      hasMore = true;
    }
    if (impl.active.empty() &&
        (impl.isEnding || impl.next == impl.items->size())) {
      finish();
      return;
    }
    // The run it is in is over: that one ends this.
    if (current && current->stop.stop_requested())
      return;
    if (!hasMore)
      return;
    if (Clock::now() >= until) {
      if (current)
        current->wake();
      return;
    }
  }
}

void PhForEachNode::finish() {
  Impl &impl = *_impl;
  const bool hasFailed = !impl.failure.empty();
  if (!hasFailed && !impl.isCancelled)
    for (size_t i = 0; i < impl.gathered.size(); ++i) {
      auto list = std::make_shared<List>();
      for (const auto &outcome : impl.outcomes)
        if (outcome.isKept)
          list->push_back(outcome.values[i]);
        else if (!outcome.error.empty() &&
                 impl.onError == PhForEachOnError::KeepError)
          list->push_back(i == 0 ? PhVariant(std::make_shared<Values>(
                                       Values{{"error", outcome.error}}))
                                 : PhVariant());
      if (i == 0)
        findOutput("count")->setValue(
            PhVariant(static_cast<int64_t>(list->size())));
      findOutput(impl.gathered[i].output)->setValue(PhVariant(list));
    }
  findOutput("failedCount")
      ->setValue(PhVariant(static_cast<int64_t>(impl.failed)));
  findOutput("error")->setValue(PhVariant(impl.failure));
  const bool isCancelled = impl.isCancelled;
  impl.isDueAgain = !isCancelled && findInput("start")->revision() != impl.seen;
  impl.forget();
  if (!isCancelled)
    trigger(hasFailed ? "failed" : "done");
}

void PhForEachNode::onStart() {
  PhContainerNode::onStart();
  _impl->seen = findInput("start")->revision();
  _impl->isDueAgain = false;
}

// Its graph lets what goes on in it clean up before it stops (PhGraph);
// this is for a node taken out of one that goes on.
void PhForEachNode::onStop() {
  _impl->stop.request_stop();
  for (cancel(); isGoing(); advance())
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  PhContainerNode::onStop();
}

PH_REGISTRATION {
  PhEnum<PhForEachOnError>("ForEachOnError")
      .module("Graph")
      .value("Stop", PhForEachOnError::Stop)
      .value("KeepError", PhForEachOnError::KeepError)
      .value("Drop", PhForEachOnError::Drop);

  PhType<PhForEachNode>("ForEachNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhContainerNode>()
      .type_meta(PhMeta::Category, "Flow")
      .type_meta("label", std::string("For Each"))
      .type_meta(PhMeta::Description,
                 "Runs what is in it once for each element of a list, and "
                 "gathers what each gives. Open it to wire what is done with "
                 "an item; wire `keep` to have only the items that reach it "
                 "in the results.")
      .property("parallel", &PhForEachNode::parallel,
                &PhForEachNode::setParallel)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 256)
      .meta(PhMeta::Description,
            "How many items go on at once. The results are in the order of "
            "the items either way.")
      .property("onError", &PhForEachNode::onError, &PhForEachNode::setOnError)
      .meta(PhMeta::Description,
            "An item that fails: Stop ends all of it as failed, KeepError "
            "puts {\"error\": why} in its place, Drop leaves it out.")
      .readonly_property("finished", &PhForEachNode::finished)
      .meta(PhMeta::Description, "How many items are over.")
      .readonly_property("total", &PhForEachNode::total)
      .meta(PhMeta::Description, "How many items there are.")
      .readonly_property("status", &PhForEachNode::status)
      .meta(PhMeta::Description, "Whether it can run as it is.");
}
