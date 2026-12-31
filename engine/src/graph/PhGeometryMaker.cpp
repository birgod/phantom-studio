#include "graph/PhGeometryMaker.hpp"

#include "PhEngine.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhGeometryModify.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/geometry/PhGeometryNodes.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "math/PhAABB.hpp"
#include "math/PhExpression.hpp"
#include "network/PhWebhookSignature.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/graph/PhGeometryGraphResource.hpp"
#include "serialization/PhIdRemap.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <exception>
#include <format>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

using Geometry = PhGeometry::Ref;
using Given = PhGeometryFormula::Given;

constexpr const char *kTime = "time";
constexpr int kDeepest = 256; // groups and wires in one another

// Which numbers they are, to the bit.
std::string textOf(const PhExpressionValue &value) {
  std::string text = std::format("{}{}", value.width, value.truth ? "t" : "n");
  for (int i = 0; i < value.width; ++i)
    text += std::format(":{:x}", std::bit_cast<uint64_t>(value.v[i]));
  return text;
}

// A node's own properties: not where it lies in the graph, or its name.
std::string settingsOf(PhGraphNode &node) {
  PhTypeInfo *common = PhTypeRegistry::getType<PhGraphNode>();
  PhArchive all = PhReflectionArchive::save(&node, node.typeInfo());
  const PhArchive shared = PhReflectionArchive::save(&node, common);
  for (const auto &[key, value] : shared.members())
    if (key != "__type")
      all.remove(key);
  return all.dump(PhArchive::Format::JSON);
}

// A property as wide as the numbers for it: one number is all of a vector.
PhVariant fitting(PhExpressionValue value, const PhVariant &held) {
  if (value.width != 1)
    return value.toVariant();
  if (held.isBool())
    return PhVariant(value.v[0] != 0.0);
  value.truth = false;
  if (held.getAs<PhVector2f>())
    value.width = 2;
  else if (held.getAs<PhVector3f>())
    value.width = 3;
  std::fill_n(value.v.begin() + 1, value.width - 1, value.v[0]);
  return value.toVariant();
}

// Where there are points alone, a little ball on each.
Geometry withPoints(const Geometry &geometry) {
  const size_t count = geometry->pointCount();
  if (count == 0 || geometry->faceCount() > 0 || geometry->copyCount() > 0)
    return geometry;
  PhAABB bounds;
  for (const PhVector3f &at : geometry->positions())
    bounds.expand(at);
  const float across = (bounds.max - bounds.min).norm();
  // Smaller the more there are, so that they stay apart.
  const float size =
      std::max(across, 0.1f) *
      std::clamp(0.3f / std::sqrt(static_cast<float>(count)), 0.002f, 0.02f);
  // By their places and colours alone: they are marks, not what is put there.
  auto points = std::make_shared<PhGeometry>();
  points->setPositions(
      {geometry->positions().begin(), geometry->positions().end()});
  if (const auto *color = geometry->column(PhGeometryPart::Points, "color"))
    points->setColumn(PhGeometryPart::Points, *color);
  const Geometry ball = PhGeometryModify::fromMesh(
      *PhPrimitiveMesh3d::makeSphereGeometry(size, 6, 4), true);
  return PhGeometryModify::copyTo(points, ball, {.facesOut = false});
}

} // namespace

struct PhGeometryMaker::Impl {
  // ── The graph ──────────────────────────────────────────────────────────────

  Model model;
  std::unique_ptr<PhGraph> graph;
  std::unordered_map<std::string, std::string> original; // ids
  // What each input is wired to, in the order it was.
  std::unordered_map<const PhGraphPort *, std::vector<const PhGraphPort *>>
      wires;
  std::unordered_map<const PhGraphNode *, std::string> settings;
  // Of the properties pins write into, what they were.
  std::map<std::pair<const PhGraphNode *, std::string>, PhVariant> held;

  // ── What was made ──────────────────────────────────────────────────────────

  struct Made {
    Geometry geometry;
    std::optional<PhDiagnostic> said;
    double milliseconds = 0.0;
    size_t bytes = 0;
    uint64_t used = 0; // in which call
    bool isOfTime = false;
  };
  std::unordered_map<std::string, Made> made; // by all that decides it
  uint64_t call = 0;
  size_t bytes = 0;

  Mesh input;
  uint64_t inputs = 0; // how many there were
  Geometry drawn;
  Mesh mesh;
  bool drawsPoints = false;
  bool cutShort = false;

  // ── The call under way ─────────────────────────────────────────────────────

  const Request *request = nullptr;
  Result *result = nullptr;
  struct Outcome {
    Geometry geometry; // null: it failed
    std::string key;
    bool isOfTime = false;
  };
  std::unordered_map<const PhGraphNode *, Outcome> done;
  std::unordered_set<const PhGraphNode *> under;
  std::unordered_map<const PhContainerNode *, Given> givens;
  std::unordered_map<const PhContainerNode *, bool> timeIsGiven;
  std::optional<PhDiagnostic> failed; // the first
  std::string failedAt;

  // What a wire comes from: a node, or a value there is no node for.
  struct Source {
    const PhGraphNode *node = nullptr;
    PhVariant value;
    std::string wrong;
  };

  bool load(const Model &another);
  void follow(const PhGraphPort &input, std::vector<Source> &sources,
              int depth = 0) const;
  std::optional<PhExpressionValue> numberOf(const Source &source, bool &ofTime,
                                            std::string &error);
  const Given &givenIn(const PhContainerNode *group);
  bool isTimeRead(const std::vector<std::string> &names,
                  const PhContainerNode *group) {
    givenIn(group);
    return !timeIsGiven[group] &&
           std::ranges::find(names, kTime) != names.end();
  }
  bool applyPins(PhGeometryNode &node, bool &ofTime, std::string &error);
  const Outcome &make(PhGeometryNode &node);
  const Outcome &fail(PhGeometryNode &node, std::string why);
  void report(const PhGraphNode &node, const std::optional<PhDiagnostic> &said,
              const Geometry &geometry, double milliseconds, bool isKept);
  void dropOld();
  PhGeometryNode *shown() const;
  // By its id in the graph someone has open.
  std::string idOf(const PhGraphNode &node) const {
    const auto found = original.find(node.id());
    return found == original.end() ? node.id() : found->second;
  }
};

bool PhGeometryMaker::Impl::load(const Model &another) {
  if (model == another && graph)
    return true;
  graph.reset();
  model = another;
  original.clear();
  wires.clear();
  settings.clear();
  held.clear();
  if (!model)
    return false;
  PhArchive copy = model->model;
  for (const auto &[before, now] : PhIdRemap::freshen(copy))
    original.emplace(now, before);
  auto read = std::make_unique<PhGraph>();
  read->setFamily(PhGeometryGraphResource::kFamily);
  if (!PhGraphArchive::loadGraph(*read, copy))
    return false;
  graph = std::move(read);
  for (const PhGraphConnection *wire : graph->allConnectionsRecursive())
    if (wire->fromPort() && wire->toPort())
      wires[wire->toPort()].push_back(wire->fromPort());
  return true;
}

void PhGeometryMaker::Impl::follow(const PhGraphPort &input,
                                   std::vector<Source> &sources,
                                   int depth) const {
  const auto found = wires.find(&input);
  if (found == wires.end())
    return;
  if (depth > kDeepest) {
    sources.push_back({.wrong = "The wires go in a circle."});
    return;
  }
  for (const PhGraphPort *from : found->second) {
    const PhGraphNode *node = from->node();
    if (!node)
      continue;
    if (const auto *group = dynamic_cast<const PhContainerNode *>(node)) {
      // Into it, to what its Graph Output takes in.
      const auto *slot = group->slotForPort(from->id());
      if (const PhGraphPort *inside = slot ? group->proxyPort(*slot) : nullptr)
        follow(*inside, sources, depth + 1);
      continue;
    }
    if (!dynamic_cast<const PhGraphInputNode *>(node)) {
      sources.push_back({.node = node});
      continue;
    }
    const PhContainerNode *group = node->parent();
    if (!group) {
      const auto given = request->values.find(from->name());
      sources.push_back({.value = given != request->values.end()
                                      ? given->second
                                      : from->value()});
      continue;
    }
    // Out of the group it is in, to what that takes in.
    const auto *slot = group->slotForPort(from->id());
    const PhGraphPort *outside =
        slot ? group->findPort(slot->externalPortId) : nullptr;
    if (!outside)
      continue;
    if (wires.contains(outside))
      follow(*outside, sources, depth + 1);
    else
      sources.push_back({.value = outside->value().isValid()
                                      ? outside->value()
                                      : group->slotFallback(*slot)});
  }
}

// What a formula in that group, or in none, reads by name.
const Given &PhGeometryMaker::Impl::givenIn(const PhContainerNode *group) {
  if (const auto found = givens.find(group); found != givens.end())
    return found->second;
  Given given;
  bool ofTime = false;
  if (group) {
    given = givenIn(group->parent());
    ofTime = timeIsGiven[group->parent()];
  } else {
    given[kTime] = PhExpressionValue(request->time);
  }
  // ⚠️ There before its own are looked for: a wire may lead back here.
  givens[group] = given;
  timeIsGiven[group] = ofTime;
  for (const PhGraphNode *node :
       group ? group->container().nodes() : graph->nodes()) {
    const auto *input = dynamic_cast<const PhGraphInputNode *>(node);
    if (!input)
      continue;
    for (const PhGraphParameter &parameter :
         phGraphParameters(input->parameters())) {
      PhVariant value = parameter.fallback;
      if (!group) {
        if (const auto set = request->values.find(parameter.name);
            set != request->values.end())
          value = set->second;
      } else if (const PhGraphPort *port = input->findOutput(parameter.name)) {
        const auto *slot = group->slotForPort(port->id());
        const PhGraphPort *outside =
            slot ? group->findPort(slot->externalPortId) : nullptr;
        if (outside && wires.contains(outside)) {
          std::vector<Source> sources;
          follow(*outside, sources);
          std::string error;
          bool moves = false;
          const auto number = sources.empty()
                                  ? std::nullopt
                                  : numberOf(sources.front(), moves, error);
          if (!number)
            continue;
          // Of a moment: whoever reads it is, whatever it is called.
          result->usesTime |= moves;
          value = number->toVariant();
        } else if (outside && outside->value().isValid()) {
          value = outside->value();
        }
      }
      if (!value.isValid())
        continue;
      if (const auto number = PhExpressionValue::from(value)) {
        given[parameter.name] = *number;
        ofTime |= parameter.name == kTime;
      }
    }
  }
  timeIsGiven[group] = ofTime;
  return givens[group] = std::move(given);
}

// Null without an error where nothing is given.
std::optional<PhExpressionValue>
PhGeometryMaker::Impl::numberOf(const Source &source, bool &ofTime,
                                std::string &error) {
  if (!source.wrong.empty()) {
    error = source.wrong;
    return std::nullopt;
  }
  if (!source.node) {
    if (!source.value.isValid())
      return std::nullopt;
    const auto number = PhExpressionValue::from(source.value);
    if (!number)
      error = "What is wired into it is no number.";
    return number;
  }
  const auto *number = dynamic_cast<const PhGeometryNumberNode *>(source.node);
  if (!number) {
    error = std::format(
        "{} is worked out on the graphics card, for a solid: wire a Number or "
        "the Graph Input into this.",
        source.node->name());
    return std::nullopt;
  }
  const PhExpression formula(number->formula());
  if (!formula.error().empty()) {
    error = std::format("{}: {}", number->name(), formula.error());
    return std::nullopt;
  }
  const Given given = givenIn(number->parent());
  std::vector<PhExpressionValue> values;
  for (const std::string &name : formula.names()) {
    const auto found = given.find(name);
    if (found == given.end()) {
      error = std::format("{}: there is no \"{}\" here.", number->name(), name);
      return std::nullopt;
    }
    values.push_back(found->second);
  }
  ofTime |= isTimeRead(formula.names(), number->parent());
  std::string why;
  const auto worked = formula.evaluate(values, &why);
  if (!worked || !worked->isFinite()) {
    error = std::format("{}: {}", number->name(),
                        why.empty() ? "that comes to no number." : why);
    return std::nullopt;
  }
  return worked;
}

bool PhGeometryMaker::Impl::applyPins(PhGeometryNode &node, bool &ofTime,
                                      std::string &error) {
  bool any = false;
  for (const PhGraphPort *port : node.inputs()) {
    const std::string &property = port->drivesProperty();
    if (property.empty() || !wires.contains(port))
      continue;
    any = true;
    const auto [before, isNew] =
        held.try_emplace({&node, property}, PhVariant());
    if (isNew)
      before->second = PhPropertyEditSession::read(&node, property);
    std::vector<Source> sources;
    follow(*port, sources);
    std::optional<PhExpressionValue> number;
    if (!sources.empty())
      number = numberOf(sources.back(), ofTime, error);
    if (!error.empty()) {
      error = std::format("\"{}\": {}", property, error);
      return false;
    }
    if (!PhPropertyEditSession::applyDirect(
            &node, property,
            number ? fitting(*number, before->second) : before->second)) {
      error =
          std::format("\"{}\" does not take what is wired into it.", property);
      return false;
    }
  }
  if (any || !settings.contains(&node))
    settings[&node] = settingsOf(node);
  return true;
}

void PhGeometryMaker::Impl::report(const PhGraphNode &node,
                                   const std::optional<PhDiagnostic> &said,
                                   const Geometry &geometry,
                                   double milliseconds, bool isKept) {
  Report report;
  report.milliseconds = milliseconds;
  report.isKept = isKept;
  if (geometry) {
    report.points = geometry->pointCount();
    report.faces = geometry->faceCount();
    report.copies = geometry->copyCount();
  }
  report.said = said.value_or(PhDiagnostic::ok(
      report.copies > 0
          ? std::format("{} points, {} faces, {} copies", report.points,
                        report.faces, report.copies)
          : std::format("{} points, {} faces", report.points, report.faces)));
  const std::string id = idOf(node);
  const auto from = model->origins.find(id);
  if (from == model->origins.end()) {
    result->nodes[id] = std::move(report);
    return;
  }
  // Within a part: the graph has the node that is the part.
  if (report.said.severity < PhSeverity::Warning)
    return;
  report.said.message = from->second.where + ": " + report.said.message;
  Report &whole = result->nodes[from->second.node];
  if (whole.said.severity < report.said.severity)
    whole.said = report.said;
}

const PhGeometryMaker::Impl::Outcome &
PhGeometryMaker::Impl::fail(PhGeometryNode &node, std::string why) {
  PhDiagnostic said = PhDiagnostic::error(std::move(why));
  report(node, said, nullptr, 0.0, false);
  if (!failed) {
    failed = std::move(said);
    failedAt = node.name();
  }
  return done[&node] = {};
}

const PhGeometryMaker::Impl::Outcome &
PhGeometryMaker::Impl::make(PhGeometryNode &node) {
  if (const auto found = done.find(&node); found != done.end())
    return found->second;
  if (!under.insert(&node).second)
    return fail(node, "The wires go in a circle through this node.");
  struct Leave {
    std::unordered_set<const PhGraphNode *> &under;
    const PhGraphNode *node;
    ~Leave() { under.erase(node); }
  } leave{under, &node};

  // What comes in, made first.
  PhGeometryMaking making;
  std::string key = node.typeInfo()->name();
  bool ofTime = false;
  for (const PhGraphPort *port : node.inputs()) {
    if (!port->drivesProperty().empty())
      continue;
    key += std::format("\n{}<", port->name());
    std::vector<Source> sources;
    follow(*port, sources);
    auto &all = making._inputs[port->name()];
    for (const Source &source : sources) {
      if (!source.wrong.empty())
        return fail(node, source.wrong);
      auto *from = const_cast<PhGeometryNode *>(
          dynamic_cast<const PhGeometryNode *>(source.node));
      if (!from) {
        // The mesh of a part looked at by itself, say: there is none.
        if (!source.node)
          continue;
        return fail(node,
                    std::format("{} gives no geometry.", source.node->name()));
      }
      const Outcome outcome = make(*from);
      if (result->isStopped)
        return done[&node] = {};
      if (done.contains(&node)) // in a circle, said there
        return done[&node];
      if (!outcome.geometry)
        return done[&node] = {};
      ofTime |= outcome.isOfTime;
      key += outcome.key + ",";
      all.push_back(outcome.geometry);
    }
  }
  if (request->isStopped && request->isStopped()) {
    result->isStopped = true;
    return done[&node] = {};
  }

  std::string error;
  if (!applyPins(node, ofTime, error))
    return fail(node, std::move(error));
  key += "\n" + settings[&node];
  making._given = givenIn(node.parent());
  for (const std::string &text : node.formulas()) {
    const std::vector<std::string> names = PhGeometryFormula(text).names();
    for (const std::string &name : names)
      if (const auto found = making._given.find(name);
          found != making._given.end())
        key += std::format("\n{}={}", name, textOf(found->second));
    ofTime |= isTimeRead(names, node.parent());
  }
  if (node.readsMesh()) {
    result->readsMesh = true;
    making._mesh = request->mesh;
    key += std::format("\nmesh {}", request->mesh ? inputs : 0);
  }
  result->usesTime |= ofTime;
  key = phSha256(key);

  const auto kept = made.find(key);
  if (kept != made.end()) {
    Made &before = kept->second;
    before.used = call;
    report(node, before.said, before.geometry, before.milliseconds, true);
    return done[&node] = {before.geometry, std::move(key), ofTime};
  }

  const auto started = std::chrono::steady_clock::now();
  Geometry geometry;
  try {
    geometry = node.make(making);
  } catch (const std::exception &e) {
    return fail(node, e.what());
  }
  const double milliseconds = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - started)
                                  .count();
  if (!geometry || making.hasFailed())
    return fail(node, making._said ? making._said->message
                                   : std::string("Nothing came of it."));
  Made now{.geometry = geometry,
           .said = making._said,
           .milliseconds = milliseconds,
           .bytes = geometry->bytes(),
           .used = call,
           .isOfTime = ofTime};
  bytes += now.bytes;
  report(node, now.said, geometry, milliseconds, false);
  made.emplace(key, std::move(now));
  return done[&node] = {geometry, std::move(key), ofTime};
}

void PhGeometryMaker::Impl::dropOld() {
  // One of a moment that is over is not asked for again.
  std::erase_if(made, [&](const auto &entry) {
    const bool isOver = entry.second.isOfTime && entry.second.used != call;
    bytes -= isOver ? entry.second.bytes : 0;
    return isOver;
  });
  while (bytes > kMostKept) {
    const auto oldest = std::ranges::min_element(
        made, {}, [](const auto &entry) { return entry.second.used; });
    if (oldest == made.end() || oldest->second.used == call)
      break;
    bytes -= oldest->second.bytes;
    made.erase(oldest);
  }
}

PhGeometryNode *PhGeometryMaker::Impl::shown() const {
  PhGeometryNode *output = nullptr;
  for (PhGraphNode *node : graph->allNodesRecursive()) {
    auto *geometry = dynamic_cast<PhGeometryNode *>(node);
    if (!geometry)
      continue;
    if (!request->show.empty() && idOf(*node) == request->show)
      return geometry;
    if (!output && !node->parent() &&
        dynamic_cast<PhGeometryOutputNode *>(node))
      output = geometry;
  }
  return output;
}

PhGeometryMaker::PhGeometryMaker() : _impl(std::make_unique<Impl>()) {}
PhGeometryMaker::~PhGeometryMaker() = default;

size_t PhGeometryMaker::keptBytes() const { return _impl->bytes; }

PhGeometryMaker::Result PhGeometryMaker::make(const Request &request) {
  Impl &impl = *_impl;
  Result result;
  ++impl.call;
  impl.request = &request;
  impl.result = &result;
  impl.done.clear();
  impl.under.clear();
  impl.givens.clear();
  impl.timeIsGiven.clear();
  impl.failed.reset();
  if (!impl.load(request.model)) {
    result.status = PhDiagnostic::error("The graph could not be read.");
    return result;
  }
  if (request.mesh != impl.input) {
    impl.input = request.mesh;
    ++impl.inputs;
  }
  PhGeometryNode *end = impl.shown();
  if (!end) {
    result.status =
        PhDiagnostic::info("There is no Geometry Output in the graph.");
    return result;
  }
  result.geometry = impl.make(*end).geometry;
  if (result.isStopped) {
    result.geometry = nullptr;
    result.status = PhDiagnostic::info("Stopped.");
    return result;
  }
  impl.dropOld();
  if (!result.geometry) {
    result.status = PhDiagnostic::error(
        impl.failed ? std::format("{}: {}", impl.failedAt, impl.failed->message)
                    : std::string("Nothing came of it."));
    return result;
  }
  result.shown = impl.idOf(*end);
  if (impl.drawn != result.geometry || !impl.mesh ||
      impl.drawsPoints != request.showsPoints) {
    impl.cutShort = false;
    impl.mesh = PhGeometryModify::toMesh(
        request.showsPoints ? withPoints(result.geometry) : result.geometry,
        &impl.cutShort);
    impl.drawn = result.geometry;
    impl.drawsPoints = request.showsPoints;
  }
  result.mesh = impl.mesh;
  if (impl.cutShort)
    result.status = PhDiagnostic::warning(
        std::format("More than {} points: the rest is left out.",
                    PhGeometryModify::kMostPoints));
  else if (result.geometry->isEmpty())
    result.status = PhDiagnostic::info("There is nothing in it.");
  else
    result.status = PhDiagnostic::ok(std::format("{} points, {} triangles",
                                                 impl.mesh->vertexCount(),
                                                 impl.mesh->indexCount() / 3));
  return result;
}

// ── On the loading threads ───────────────────────────────────────────────────

struct PhGeometryRun::Work {
  PhGeometryMaker maker; // of the thread that is at it

  mutable std::mutex mutex;
  mutable std::condition_variable done;
  std::optional<PhGeometryMaker::Request> wanted;
  std::optional<PhGeometryMaker::Result> made;
  bool isRunning = false;
  std::atomic<bool> isStopped{false};
};

PhGeometryRun::PhGeometryRun() : _work(std::make_shared<Work>()) {}
PhGeometryRun::~PhGeometryRun() { _work->isStopped = true; }

void PhGeometryRun::ask(PhGeometryMaker::Request request) {
  {
    std::lock_guard lock(_work->mutex);
    _work->wanted = std::move(request);
    if (std::exchange(_work->isRunning, true))
      return;
  }
  run(_work);
}

void PhGeometryRun::run(const std::shared_ptr<Work> &work) {
  auto once = [work] {
    std::optional<PhGeometryMaker::Request> request;
    {
      std::lock_guard lock(work->mutex);
      request = std::exchange(work->wanted, std::nullopt);
    }
    PhGeometryMaker::Result result;
    if (request && !work->isStopped) {
      request->isStopped = [&] { return work->isStopped.load(); };
      try {
        result = work->maker.make(*request);
      } catch (const std::exception &e) {
        result.status = PhDiagnostic::error(e.what());
      }
    }
    {
      std::lock_guard lock(work->mutex);
      work->made = std::move(result);
      if (!work->wanted || work->isStopped) {
        work->isRunning = false;
        work->done.notify_all();
        return;
      }
    }
    // Behind whatever else waits for a thread by now.
    run(work);
  };
  if (auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>())
    resources->runInBackground(std::move(once));
  else
    once();
}

std::optional<PhGeometryMaker::Result> PhGeometryRun::take() {
  std::lock_guard lock(_work->mutex);
  return std::exchange(_work->made, std::nullopt);
}

bool PhGeometryRun::isBusy() const {
  std::lock_guard lock(_work->mutex);
  return _work->isRunning;
}

bool PhGeometryRun::isPending() const {
  std::lock_guard lock(_work->mutex);
  return _work->isRunning || _work->made;
}

bool PhGeometryRun::wait(std::chrono::milliseconds timeout) const {
  std::unique_lock lock(_work->mutex);
  return _work->done.wait_for(lock, timeout,
                              [this] { return !_work->isRunning; });
}
