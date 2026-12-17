#include "graph/run/PhGraphRunServer.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "command/PhCommandServer.hpp"
#include "command/graph/PhGraphEditCommand.hpp"
#include "command/graph/PhReplaceWithGraphCommand.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectAffinity.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphRun.hpp"
#include "graph/PhGroupNode.hpp"
#include "graph/nodes/flow/PhStateMachineNode.hpp"
#include "graph/nodes/graph/PhGraphPartNode.hpp"
#include "graph/run/PhGraphClaims.hpp"
#include "graph/run/PhGraphConversion.hpp"
#include "graph/run/PhGraphLibrary.hpp"
#include "graph/run/PhGraphRunSettings.hpp"
#include "graph/run/PhGraphRunner.hpp"
#include "math/PhRandom.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "serialization/PhIdRemap.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_set>

namespace {

using Clock = std::chrono::steady_clock;
using Definition = std::shared_ptr<const PhGraphDefinition>;

constexpr size_t kRemembered = 500;
// How long a graph nothing holds stays read.
constexpr auto kKeptFor = std::chrono::seconds(60);
// How often the files are looked at. A call looks at its own as it is made.
constexpr auto kLooksEvery = std::chrono::milliseconds(250);

} // namespace

namespace {

PhVariant variantMap(std::map<std::string, PhVariant> fields) {
  return PhVariant(
      std::make_shared<std::map<std::string, PhVariant>>(std::move(fields)));
}

} // namespace

struct PhGraphRunServer::Impl {
  // The Graph nodes that are a Graph, by their ids.
  struct Instance {
    PhRef<PhObject> node;
    std::string assetId;
    std::string graphId;
    std::string name;
  };
  mutable std::mutex instancesMutex;
  std::map<std::string, Instance> instances;

  // A graph asked for by name. ⚠️ Its keeper is a scene: made and destroyed
  // on the engine's thread.
  struct Entry {
    Definition definition; // null until read
    uint64_t stamp = 0;    // PhGraphLibrary::stampOf as it was read
    Clock::time_point used = Clock::now();
    bool wanted = true; // to be read at the next update
  };

  struct Run {
    PhGraphRunInfo info;
    std::stop_source stop;
    // What to run: a graph by name, or the open graph's definition.
    std::string graph;
    Definition definition;
    std::string trigger;
    std::shared_ptr<PhGraphRun> outer;
    // Told as it is over, then let go of.
    std::shared_ptr<PhGraphRunHandoff> handoff;
    // What its nodes do, and gave as it ended; null when it is too old to
    // be looked into, or run from again.
    std::shared_ptr<PhGraphRunRecord> record;
    std::shared_ptr<PhGraphRunValues> values;
    // Of one run again from a node: that node, and what the others give.
    std::string from;
    std::shared_ptr<const PhGraphRunValues> resume;
  };

  mutable std::mutex mutex;
  std::condition_variable_any changed; // an entry read, a run queued
  std::map<std::string, std::shared_ptr<Entry>> entries;
  // Definitions replaced since, kept while a run still goes by them.
  std::vector<Definition> former;
  std::deque<std::shared_ptr<Run>> queue;
  std::deque<std::shared_ptr<Run>> runs; // oldest first
  std::vector<std::jthread> workers;
  size_t idle = 0;
  std::stop_source stopping;
  std::thread::id engineThread;
  PhGraphLibrary library;
  PhGraphClaims claims;
  uint64_t moved = 0; // the connection to PhAssetServer::changed
  std::atomic<bool> assetsMoved{false};
  Clock::time_point looked; // at the files
  PhSignal<PhGraphRunInfo> finished;
  PhSignal<PhGraphsChangedEvent> graphsChanged;
  std::atomic<uint64_t> revision{0};

  // --- Reading (the engine's thread) ----------------------------------------

  Definition read(const std::string &graph) {
    auto definition =
        std::make_shared<PhGraphDefinition>(*library.latest(graph));
    if (!definition->error.empty())
      return definition;
    PhArchive own = definition->archive;
    PhIdRemap::freshen(own);
    definition->keeper = std::make_shared<PhGraph>();
    if (PhGraphArchive::loadGraph(*definition->keeper, own))
      definition->keeper->loadNode();
    return definition;
  }

  bool isStale(const std::string &graph, const Entry &entry) {
    return !entry.definition || !library.isCurrent(graph) ||
           library.stampOf(graph) != entry.stamp;
  }

  // Locked on entry and on return; not while reading.
  void readInto(const std::string &graph, Entry &entry,
                std::unique_lock<std::mutex> &lock) {
    lock.unlock();
    Definition definition;
    try {
      definition = read(graph);
    } catch (const std::exception &e) {
      auto failed = std::make_shared<PhGraphDefinition>();
      failed->name = graph;
      failed->error = e.what();
      definition = std::move(failed);
    }
    const uint64_t stamp = library.stampOf(graph);
    lock.lock();
    if (entry.definition)
      former.push_back(std::move(entry.definition));
    entry.definition = std::move(definition);
    entry.stamp = stamp;
    entry.wanted = false;
    changed.notify_all();
  }

  std::shared_ptr<Entry> entryFor(const std::string &graph) {
    auto &entry = entries[graph];
    if (!entry)
      entry = std::make_shared<Entry>();
    entry->used = Clock::now();
    return entry;
  }

  // The graph as its file is now: read here on the engine's thread,
  // waited for on any other.
  Definition acquire(const std::string &graph, std::stop_token stop) {
    std::unique_lock lock(mutex);
    const auto entry = entryFor(graph);
    if (!isStale(graph, *entry))
      return entry->definition;
    if (std::this_thread::get_id() == engineThread) {
      readInto(graph, *entry, lock);
      return entry->definition;
    }
    entry->wanted = true;
    PhEngine::getInstance().wake();
    changed.wait(lock, stop,
                 [&] { return stopping.stop_requested() || !entry->wanted; });
    return entry->wanted ? nullptr : entry->definition;
  }

  // --- Running --------------------------------------------------------------

  static size_t history() {
    const auto *settings = PhSettingsServer::section<PhGraphRunSettings>();
    return static_cast<size_t>(std::max(
        0, settings ? settings->history : PhGraphRunSettings().history));
  }

  // Of each graph the last few keep what their nodes did. One called from
  // another is there to be looked into, and goes with it; one that was started
  // has someone who may ask for its result.
  void forgetOld() {
    const size_t most = history();
    std::map<std::string, size_t> seen;
    size_t started = 0;
    std::deque<std::shared_ptr<Run>> kept;
    for (auto it = runs.rbegin(); it != runs.rend(); ++it) {
      const auto &run = *it;
      const std::string &graph =
          run->info.graphId.empty() ? run->info.graph : run->info.graphId;
      const bool isRecent = ++seen[graph] <= most;
      const bool isCalled = !run->info.caller.empty();
      started += isCalled ? 0 : 1;
      if (run->info.isOver()) {
        if (!isRecent) {
          run->record.reset();
          run->values.reset();
        }
        if (isCalled ? !isRecent : started > kRemembered)
          continue;
      }
      kept.push_front(run);
    }
    runs = std::move(kept);
  }

  void remember(std::shared_ptr<Run> run) {
    runs.push_back(std::move(run));
    forgetOld();
    ++revision;
  }

  // Kept as one that failed without starting. Locked on entry, not on return.
  std::string refuse(std::shared_ptr<Run> run, std::string error,
                     std::unique_lock<std::mutex> &lock) {
    run->info.state = PhGraphRunState::Failed;
    run->info.error = std::move(error);
    const PhGraphRunInfo info = run->info;
    auto handoff = std::move(run->handoff);
    remember(std::move(run));
    lock.unlock();
    tell(info);
    if (handoff)
      handoff->ended(info);
    return info.id;
  }

  std::string enqueue(std::shared_ptr<Run> run, std::string error = {}) {
    const auto *settings = PhSettingsServer::section<PhGraphRunSettings>();
    const size_t most = static_cast<size_t>(
        std::max(1, settings ? settings->concurrentRuns : 16));
    const size_t limit = static_cast<size_t>(
        std::max(1, settings ? settings->queueLimit : 1000));
    std::unique_lock lock(mutex);
    run->info.id = PhRandom::randId();
    const std::string id = run->info.id;
    if (error.empty() && (stopping.stop_requested() || queue.size() >= limit))
      error =
          "too many runs are waiting (" + std::to_string(queue.size()) + ")";
    if (!error.empty())
      return refuse(std::move(run), std::move(error), lock);
    queue.push_back(run);
    remember(std::move(run));
    if (idle < queue.size() && workers.size() < most)
      workers.emplace_back([this] { work(); });
    lock.unlock();
    changed.notify_all();
    return id;
  }

  void work() {
    PhThread::setCurrentThreadName("GraphRun");
    const std::stop_token over = stopping.get_token();
    std::unique_lock lock(mutex);
    for (;;) {
      ++idle;
      changed.wait(lock, over, [&] { return !queue.empty(); });
      --idle;
      if (over.stop_requested())
        return;
      const std::shared_ptr<Run> run = std::move(queue.front());
      queue.pop_front();
      lock.unlock();
      const PhGraphRunInfo info = carryOut(*run);
      tell(info);
      if (const auto handoff = std::move(run->handoff))
        handoff->ended(info);
      lock.lock();
    }
  }

  // From its start to its end, on this thread. Not locked.
  PhGraphRunInfo carryOut(Run &run) {
    {
      std::lock_guard lock(mutex);
      run.info.state = PhGraphRunState::Running;
      run.info.startedAt =
          std::chrono::duration<double>(
              std::chrono::system_clock::now().time_since_epoch())
              .count();
    }
    ++revision;
    PhGraphRunInfo info = perform(run);
    std::lock_guard lock(mutex);
    info.id = run.info.id;
    info.caller = run.info.caller;
    info.graphId = run.info.graphId;
    if (info.graph.empty())
      info.graph = run.info.graph;
    run.info = info;
    run.definition.reset();
    run.outer.reset();
    ++revision;
    return info;
  }

  PhGraphRunInfo perform(Run &run) {
    PhGraphRunRequest request;
    request.definition = run.definition;
    request.trigger = run.trigger;
    request.input = run.info.input;
    request.stop = run.stop.get_token();
    request.id = run.info.id;
    request.outer = run.outer;
    request.handoff = run.handoff;
    request.from = run.from;
    request.resume = std::move(run.resume);
    request.progress = [this, &run](const PhGraphRunInfo &info) {
      std::lock_guard lock(mutex);
      run.info.output = info.output;
      run.info.startedAt = info.startedAt;
      run.info.duration = info.duration;
    };
    if (!request.definition)
      request.definition = acquire(run.graph, request.stop);
    if (request.definition) {
      if (history() > 0) {
        request.record = std::make_shared<PhGraphRunRecord>();
        request.values = std::make_shared<PhGraphRunValues>();
      }
      std::lock_guard lock(mutex);
      run.info.graphId = request.definition->archive.value("id", "");
      if (!request.definition->assetPath.empty())
        run.info.graph = request.definition->assetPath;
      run.record = request.record;
      run.values = request.values;
      forgetOld();
    }
    return runOf(request);
  }

  static PhGraphRunInfo runOf(const PhGraphRunRequest &request) {
    PhGraphRunInfo info;
    info.input = request.input;
    if (!request.definition || request.stop.stop_requested()) {
      info.state = PhGraphRunState::Stopped;
      info.error = "stopped";
      return info;
    }
    try {
      return phRunGraph(request);
    } catch (const std::exception &e) {
      info.state = PhGraphRunState::Failed;
      info.error = e.what();
      return info;
    }
  }

  void tell(const PhGraphRunInfo &info) {
    if (info.state == PhGraphRunState::Failed ||
        info.state == PhGraphRunState::NoOutput)
      // The run's id is what its record is looked up by (getSteps).
      PH_LOG_WARN("Graph {} did not finish{} (run {}): {}", info.graph,
                  info.nodeName.empty() ? "" : " at " + info.nodeName, info.id,
                  info.error);
    finished.notify(info);
  }

  // `runId` again from `nodeId`, by `definition`, or by the graph's file when
  // null.
  std::string rerun(const std::string &runId, const std::string &nodeId,
                    Definition definition) {
    auto again = std::make_shared<Run>();
    std::string error;
    {
      std::lock_guard lock(mutex);
      const auto earlier = std::ranges::find_if(
          runs, [&](const auto &run) { return run->info.id == runId; });
      if (earlier == runs.end())
        error = "no such run: it may have been forgotten";
      else if (!(*earlier)->info.isOver())
        error = "the run is still going";
      else if (!(*earlier)->values)
        error = "what the run's nodes gave is no longer kept: only that of "
                "the last few runs of each graph is";
      else if (definition &&
               definition->archive.value("id", "") != (*earlier)->info.graphId)
        error = "the run is of another graph";
      if (earlier != runs.end()) {
        const Run &run = **earlier;
        again->graph = run.info.graph;
        again->trigger = run.trigger;
        again->info.graph = run.info.graph;
        again->info.input = run.info.input;
        again->resume = run.values;
      }
    }
    again->definition = std::move(definition);
    again->from = nodeId;
    return enqueue(std::move(again), std::move(error));
  }

  // --- Letting go (the engine's thread) -------------------------------------

  // What stays: what someone holds or asked for lately, and what those call.
  std::unordered_set<std::string> inUse() const {
    std::unordered_set<std::string> kept;
    std::vector<std::string> open;
    const auto now = Clock::now();
    for (const auto &[name, entry] : entries)
      if (entry.use_count() > 1 || now - entry->used < kKeptFor)
        open.push_back(name);
    while (!open.empty()) {
      const std::string name = std::move(open.back());
      open.pop_back();
      const auto entry = entries.find(name);
      if (entry == entries.end() || !kept.insert(name).second ||
          !entry->second->definition)
        continue;
      for (const auto &part : entry->second->definition->parts)
        open.push_back(part);
    }
    return kept;
  }
};

PhGraphRunServer::PhGraphRunServer() : _impl(std::make_unique<Impl>()) {}
PhGraphRunServer::~PhGraphRunServer() { finalize(); }

namespace {

PhDiagnostic replaceWithNew(PhGraphNode &node, const std::string &assetPath,
                            const PhArchive &graph) {
  if (const std::string why = phWhyNotCreateGraphAsset(assetPath); !why.empty())
    return PhDiagnostic::error(why);
  const std::string asset = phCreateGraphAsset(assetPath, graph);
  if (asset.empty())
    return PhDiagnostic::error("could not write " + assetPath);
  phRunWhereOwned(&node, [&] {
    PhEngine::getInstance().getSubsystem<PhCommandServer>().execute(
        std::make_unique<PhReplaceWithGraphCommand>(&node, asset));
  });
  return PhDiagnostic::ok(assetPath);
}

} // namespace

bool PhGraphRunServer::initialize() {
  _impl->engineThread = std::this_thread::get_id();
  _impl->stopping = std::stop_source();
  if (auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>())
    _impl->moved = assets->changed().connect(
        [this](const PhAssetsChangedEvent &) { _impl->assetsMoved = true; });
  _impl->claims.readAssets();
  return true;
}

void PhGraphRunServer::finalize() {
  if (auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>())
    assets->changed().disconnect(_impl->moved);
  _impl->moved = 0;
  clear();
}

void PhGraphRunServer::clear() {
  _impl->stopping.request_stop();
  std::vector<std::jthread> workers;
  {
    std::lock_guard lock(_impl->mutex);
    for (const auto &run : _impl->runs)
      run->stop.request_stop();
    workers = std::move(_impl->workers);
  }
  _impl->changed.notify_all();
  workers.clear();
  // A node's worker may be in here still (runHere), and a scene that unloads
  // asks: let go of outside the lock.
  decltype(_impl->runs) runs;
  decltype(_impl->former) former;
  decltype(_impl->entries) entries;
  decltype(_impl->queue) queued;
  {
    std::lock_guard lock(_impl->mutex);
    queued.swap(_impl->queue);
    runs.swap(_impl->runs);
    former.swap(_impl->former);
    entries.swap(_impl->entries);
  }
  for (const auto &run : queued)
    if (const auto handoff = std::move(run->handoff)) {
      PhGraphRunInfo info = run->info;
      info.state = PhGraphRunState::Stopped;
      info.error = "stopped";
      handoff->ended(info);
    }
  queued.clear();
  runs.clear();
  former.clear();
  entries.clear();
  ++_impl->revision;
  _impl->library.clear();
  _impl->stopping = std::stop_source();
}

std::string PhGraphRunServer::start(const std::string &graph,
                                    const PhVariant &input) {
  auto run = std::make_shared<Impl::Run>();
  run->graph = graph;
  run->info.graph = graph;
  run->info.input = input;
  return _impl->enqueue(std::move(run));
}

std::string
PhGraphRunServer::startGraph(const PhGraph &graph, const PhGraphNode &trigger,
                             const PhVariant &event,
                             std::shared_ptr<PhGraphRunHandoff> handoff) {
  auto run = std::make_shared<Impl::Run>();
  auto definition = std::make_shared<PhGraphDefinition>(
      phReadGraph(PhGraphArchive::saveGraph(graph), graph.getName()));
  if (definition->error.empty())
    definition->error = phWhyNotRun(graph.rootContainer());
  run->definition = std::move(definition);
  run->trigger = trigger.getId();
  run->handoff = std::move(handoff);
  run->info.graph = graph.getName();
  run->info.input = event;
  return _impl->enqueue(std::move(run));
}

std::string PhGraphRunServer::rerunGraph(const PhGraph &graph,
                                         const std::string &runId,
                                         const std::string &nodeId) {
  auto definition = std::make_shared<PhGraphDefinition>(
      phReadGraph(PhGraphArchive::saveGraph(graph), graph.getName()));
  // A Graph's model, open: run as the Graph is.
  definition->isGraph = graph.isModel();
  if (definition->error.empty() && !definition->isGraph)
    definition->error = phWhyNotRun(graph.rootContainer());
  return _impl->rerun(runId, nodeId, std::move(definition));
}

std::string PhGraphRunServer::rerun(const std::string &runId,
                                    const std::string &nodeId) {
  return _impl->rerun(runId, nodeId, nullptr);
}

bool PhGraphRunServer::stop(const std::string &runId) {
  std::lock_guard lock(_impl->mutex);
  for (const auto &run : _impl->runs)
    if (run->info.id == runId && !run->info.isOver())
      return run->stop.request_stop();
  return false;
}

std::vector<PhVariant> PhGraphRunServer::getGraphs() const {
  std::vector<PhVariant> graphs;
  const auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  if (!assets)
    return graphs;
  for (const auto &path : assets->assetPathsOfType("GraphResource")) {
    const auto definition = _impl->library.find(path);
    const PhGraphSignature &signature = definition->signature;
    auto graph = std::make_shared<std::map<std::string, PhVariant>>();
    (*graph)["graph"] = PhFilePath::shorten(path);
    (*graph)["name"] = definition->name;
    (*graph)["description"] = signature.description;
    (*graph)["inputs"] = phDescribeParameters(signature.inputs);
    (*graph)["outputs"] = phDescribeParameters(signature.outputs);
    if (!definition->error.empty())
      (*graph)["error"] = definition->error;
    graphs.push_back(PhVariant(std::move(graph)));
  }
  return graphs;
}

PhGraphRunInfo PhGraphRunServer::getRun(const std::string &runId) const {
  std::lock_guard lock(_impl->mutex);
  for (const auto &run : _impl->runs)
    if (run->info.id == runId)
      return run->info;
  return {};
}

std::vector<PhGraphRunInfo>
PhGraphRunServer::getRuns(const std::string &graph) const {
  std::lock_guard lock(_impl->mutex);
  // An asset's id, or a path written another way, by what was read for it.
  std::string graphId = graph;
  if (const auto entry = _impl->entries.find(graph);
      entry != _impl->entries.end() && entry->second->definition)
    graphId = entry->second->definition->archive.value("id", graph);
  std::vector<PhGraphRunInfo> infos;
  for (auto run = _impl->runs.rbegin(); run != _impl->runs.rend(); ++run)
    if (const PhGraphRunInfo &info = (*run)->info;
        graph.empty() || info.graph == graph || info.graphId == graphId)
      infos.push_back(info);
  return infos;
}

std::vector<PhVariant>
PhGraphRunServer::getInstances(const std::string &graph) const {
  std::string assetId = graph;
  if (auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>())
    if (const PhAsset *asset = assets->getByPath(graph))
      assetId = asset->id;
  std::vector<PhVariant> found;
  std::lock_guard lock(_impl->instancesMutex);
  for (const auto &[id, instance] : _impl->instances)
    if (instance.assetId == assetId || instance.graphId == graph)
      found.emplace_back(variantMap(
          {{"id", PhVariant(id)}, {"name", PhVariant(instance.name)}}));
  return found;
}

PhVariant
PhGraphRunServer::getInstanceValues(const std::string &instance) const {
  PhRef<PhObject> node;
  {
    std::lock_guard lock(_impl->instancesMutex);
    const auto found = _impl->instances.find(instance);
    if (found == _impl->instances.end())
      return {};
    node = found->second.node;
  }
  auto values = std::make_shared<std::map<std::string, PhVariant>>();
  bool there = false;
  phRunWhereOwned(node, [&] {
    auto *graph = dynamic_cast<PhGraphPartNode *>(node.get());
    if (!graph)
      return;
    there = true;
    const auto pinsOf = [](const std::vector<PhGraphPort *> &pins) {
      auto named = std::make_shared<std::map<std::string, PhVariant>>();
      for (const auto *pin : pins)
        if (pin->isData())
          (*named)[pin->getName()] = pin->value();
      return PhVariant(std::move(named));
    };
    for (auto *inside : std::as_const(*graph).container().getNodes())
      if (const std::string model = graph->modelIdOf(inside->getId());
          !model.empty())
        (*values)[model] =
            variantMap({{"inputs", pinsOf(inside->getInputs())},
                        {"outputs", pinsOf(inside->getOutputs())}});
  });
  return there ? PhVariant(std::move(values)) : PhVariant();
}

void PhGraphRunServer::setInstance(PhGraphPartNode &node,
                                   const std::string &assetId,
                                   const std::string &graphId,
                                   const std::string &where) {
  std::lock_guard lock(_impl->instancesMutex);
  if (assetId.empty()) {
    _impl->instances.erase(node.getId());
    return;
  }
  _impl->instances[node.getId()] = {PhRef<PhObject>(&node), assetId, graphId,
                                    where};
}

std::vector<PhGraphRunStep>
PhGraphRunServer::getSteps(const std::string &runId) const {
  std::shared_ptr<PhGraphRunRecord> record;
  bool isOver = false;
  {
    std::lock_guard lock(_impl->mutex);
    for (const auto &run : _impl->runs)
      if (run->info.id == runId) {
        record = run->record;
        isOver = run->info.isOver();
      }
  }
  auto steps = record ? record->steps() : std::vector<PhGraphRunStep>();
  // What was at work when the run was stopped, or ran out of time.
  if (isOver)
    for (auto &step : steps)
      if (step.state == PhGraphRunState::Running)
        step.state = PhGraphRunState::Stopped;
  return steps;
}

uint64_t PhGraphRunServer::revision() const { return _impl->revision; }

PhSignal<PhGraphRunInfo> &PhGraphRunServer::finished() {
  return _impl->finished;
}

PhSignal<PhGraphsChangedEvent> &PhGraphRunServer::graphsChanged() {
  return _impl->graphsChanged;
}

PhGraphRunInfo PhGraphRunServer::runHere(const std::string &graph,
                                         const PhVariant &input,
                                         std::stop_token stop,
                                         std::shared_ptr<PhGraphRun> outer) {
  auto run = std::make_shared<Impl::Run>();
  run->graph = graph;
  run->info.id = PhRandom::randId();
  run->info.graph = graph;
  run->info.input = input;
  run->info.caller = outer ? outer->id : std::string();
  run->outer = std::move(outer);
  const std::stop_callback stops(std::move(stop),
                                 [&run] { run->stop.request_stop(); });
  {
    std::lock_guard lock(_impl->mutex);
    _impl->remember(run);
  }
  return _impl->carryOut(*run);
}

std::shared_ptr<void> PhGraphRunServer::hold(const std::string &graph) {
  std::lock_guard lock(_impl->mutex);
  auto entry = _impl->entryFor(graph);
  if (entry->wanted)
    PhEngine::getInstance().wake();
  return entry;
}

PhDiagnostic PhGraphRunServer::extractGraph(PhContainerNode *group,
                                            const std::string &assetPath) {
  if (!group)
    return PhDiagnostic::error("no such group");
  std::string why;
  PhArchive graph;
  phRunWhereOwned(group, [&] {
    why = phWhyNotEditGroup(group);
    if (why.empty() && !dynamic_cast<PhGroupNode *>(group) &&
        !dynamic_cast<PhStateMachineNode *>(group))
      why = "\"" + group->getName() +
            "\" is neither a Group nor a State Machine: group it, to make a "
            "graph of that group";
    if (why.empty())
      graph = phExtractGraph(*group);
  });
  return why.empty() ? replaceWithNew(*group, assetPath, graph)
                     : PhDiagnostic::error(why);
}

PhDiagnostic PhGraphRunServer::duplicateGraph(PhGraphPartNode *node,
                                              const std::string &assetPath) {
  if (!node)
    return PhDiagnostic::error("no such node");
  const auto definition = library().latest(node->asset());
  if (definition->assetId.empty())
    return PhDiagnostic::error(definition->error);
  std::string why;
  phRunWhereOwned(node, [&] { why = phWhyNotEditGroup(node->getParent()); });
  if (!why.empty())
    return PhDiagnostic::error(why);
  PhArchive graph = definition->archive;
  PhIdRemap::freshen(graph);
  return replaceWithNew(*node, assetPath, graph);
}

PhGraphLibrary &PhGraphRunServer::library() { return _impl->library; }
PhGraphClaims &PhGraphRunServer::claims() { return _impl->claims; }

void PhGraphRunServer::update() {
  const auto now = Clock::now();
  const bool moved = _impl->assetsMoved.exchange(false);
  if (moved || now - _impl->looked > kLooksEvery) {
    _impl->looked = now;
    if (moved)
      _impl->claims.readAssets();
    // The open graphs that have what changed as a part.
    if (_impl->library.refresh(moved))
      _impl->graphsChanged.notify({_impl->library.revision()});
  }

  std::vector<Definition> gone;
  {
    std::unique_lock lock(_impl->mutex);
    if (_impl->entries.empty() && _impl->former.empty())
      return;
    std::vector<std::pair<std::string, std::shared_ptr<Impl::Entry>>> asked;
    for (const auto &[name, entry] : _impl->entries)
      if (entry->wanted ||
          (entry->definition && _impl->library.stampOf(name) != entry->stamp))
        asked.emplace_back(name, entry);
    for (const auto &[name, entry] : asked)
      _impl->readInto(name, *entry, lock);
    asked.clear();

    const auto kept = _impl->inUse();
    std::erase_if(_impl->entries, [&](auto &item) {
      if (kept.contains(item.first))
        return false;
      if (item.second->definition)
        _impl->former.push_back(std::move(item.second->definition));
      return true;
    });
    std::erase_if(_impl->former, [&](Definition &definition) {
      if (definition.use_count() > 1)
        return false;
      gone.push_back(std::move(definition));
      return true;
    });
  }
  // Their scenes unload here, outside the lock: a node letting go of what it
  // holds may ask this server.
  gone.clear();
}

PH_REGISTRATION {
  PhType<PhGraphsChangedEvent>("GraphsChangedEvent")
      .module("Graph")
      .constructor<>()
      .property("revision", &PhGraphsChangedEvent::revision)
      .meta(PhMeta::Description,
            "Goes up each time; what has the same revision is built the same");

  PhType<PhGraphRunServer>("GraphRunServer")
      .module("Graph")
      .base_class<PhSubsystem>()
      .signal("finished", &PhGraphRunServer::finished)
      .signal("graphsChanged", &PhGraphRunServer::graphsChanged)
      .method("getGraphs", &PhGraphRunServer::getGraphs)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The project's Graphs: what each is for and what it takes and "
            "gives. Each is one action, run with start.")
      .method("start", &PhGraphRunServer::start)
      .params({"graph", "input"})
      .defaults({PhVariant()})
      .meta(PhMeta::Description,
            "Run a Graph once, as it is now, saved or not. graph: its "
            "asset's path or id; input: an object of its Graph Input's "
            "values by name. Returns the run's id at once: getRun tells how "
            "it goes, the finished signal when it is over.")
      .method("rerun", &PhGraphRunServer::rerun)
      .params({"runId", "nodeId"})
      .meta(PhMeta::Description,
            "Run a graph again from one of its nodes, as "
            "its file is now: the node runs as a pulse to it would run it, "
            "the others give what they gave in the run runId, whose event it "
            "has too. nodeId: as the graph's file names it (getSteps), or "
            "empty for the whole run again. Of the last few runs of each "
            "graph. Returns the new run's id.")
      .method("stop", &PhGraphRunServer::stop)
      .params({"runId"})
      .meta(PhMeta::Description,
            "Ask a run to end; false when it already has. One that holds "
            "something cleans up first: getRun tells when it is over.")
      .method("getRun", &PhGraphRunServer::getRun)
      .meta(PhMeta::ReadOnly, true)
      .params({"runId"})
      .meta(PhMeta::Description,
            "How a run goes or went: its state (Queued, Running, Succeeded, "
            "Failed, Stopped, NoOutput), what went in and came out -- from one "
            "that is running, what it gives now, such as its progress -- "
            "and the node that failed with its error.")
      .method("getRuns", &PhGraphRunServer::getRuns)
      .meta(PhMeta::ReadOnly, true)
      .params({"graph"})
      .defaults({std::string()})
      .meta(PhMeta::Description,
            "The latest runs, newest first: of every graph, or of one, by its "
            "asset's path or id. A run another one called has that one's id "
            "as its caller.")
      .method("getInstances", &PhGraphRunServer::getInstances)
      .meta(PhMeta::ReadOnly, true)
      .params({"graph"})
      .meta(PhMeta::Description,
            "The Graph nodes that are a Graph now, in open scenes and in "
            "runs: {id, name}, the name saying where it is. By the Graph's "
            "asset or its graph's id.")
      .method("getInstanceValues", &PhGraphRunServer::getInstanceValues)
      .meta(PhMeta::ReadOnly, true)
      .params({"instance"})
      .meta(PhMeta::Description,
            "What the nodes inside a Graph node hold now, by the ids the "
            "Graph's own file gives them: {node id: {inputs, outputs}}, each "
            "by the pin's name. Null when the node is gone.")
      .method("getSteps", &PhGraphRunServer::getSteps)
      .meta(PhMeta::ReadOnly, true)
      .params({"runId"})
      .meta(PhMeta::Description,
            "What each node of a run did: what it took and gave, how long it "
            "took, how often it ran and asked, and its error. In a For Each "
            "once for each item. Of the last few runs of each graph.")
      .method("extractGraph", &PhGraphRunServer::extractGraph)
      .params({"group", "assetPath"})
      .meta(PhMeta::Description,
            "Make a node graph asset of a group at assetPath (.asset), and a "
            "node that is that graph of the group, to use it elsewhere too. "
            "The message is the asset's path, or why it was not made.")
      .method("duplicateGraph", &PhGraphRunServer::duplicateGraph)
      .params({"node", "assetPath"})
      .meta(PhMeta::Description,
            "Copy the graph a node is to a new asset at assetPath (.asset), "
            "and make the node that copy: for a version of its own.");
}
