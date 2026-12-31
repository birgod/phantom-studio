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
#include "graph/nodes/geometry/PhGeometryFlowNodes.hpp"
#include "graph/nodes/geometry/PhGeometryNodes.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "math/PhAABB.hpp"
#include "math/PhExpression.hpp"
#include "math/PhSplinePath3d.hpp"
#include "network/PhWebhookSignature.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResource.hpp"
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
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

using Geometry = PhGeometry::Ref;
using Given = PhGeometryFormula::Given;

constexpr const char *kTime = "time";
constexpr const char *kTurn = "turn", *kTurns = "turns"; // of a repeat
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
    uint64_t used = 0; // when
    bool isOfTime = false;
    std::vector<Geometry> parts; // of a repeat's, what its turns begin with
  };
  std::unordered_map<std::string, Made> made; // by all that decides it
  // Counts up with each use of one of those.
  uint64_t uses = 0;
  uint64_t before = 0; // the call that is under way
  size_t bytes = 0;

  Mesh input;
  uint64_t inputs = 0; // how many there were
  std::shared_ptr<const PhSplineShape3d> spline;
  uint64_t splines = 0;
  std::shared_ptr<const PhDistanceField> solid;
  uint64_t solids = 0;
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
    // The innermost repeat it is another in each turn of, 1 the outermost; 0
    // for none.
    int level = 0;
  };
  std::unordered_map<const PhGraphNode *, Outcome> done;
  // The repeats that are under way, the innermost last.
  struct Turn {
    const PhGeometryRepeatNode *begin = nullptr;
    int index = 0, count = 0;
    Outcome with; // what the Repeat Begin gives in it
  };
  std::vector<Turn> turns;
  using Begins = std::set<PhGeometryRepeatNode *>;
  std::unordered_map<const PhGraphNode *, Begins> open;
  std::unordered_set<const PhGraphNode *> under;
  std::unordered_map<const PhContainerNode *, Given> givens;
  std::unordered_map<const PhContainerNode *, bool> timeIsGiven;
  // Which of the names in a group are others in each turn of which repeat.
  std::unordered_map<const PhContainerNode *, std::map<std::string, int>>
      turned;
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
  // What something goes by beside what comes into it.
  struct By {
    bool time = false;
    int level = 0;

    void add(const By &other) {
      time |= other.time;
      level = std::max(level, other.level);
    }
  };
  std::optional<PhExpressionValue> numberOf(const Source &source, By &by,
                                            std::string &error);
  const Given &givenIn(const PhContainerNode *group);
  By readBy(const std::vector<std::string> &names,
            const PhContainerNode *group) {
    givenIn(group);
    By by;
    by.time =
        !timeIsGiven[group] && std::ranges::find(names, kTime) != names.end();
    const auto &others = turned[group];
    for (const std::string &name : names)
      if (const auto found = others.find(name); found != others.end())
        by.level = std::max(by.level, found->second);
    return by;
  }
  bool applyPins(PhGeometryNode &node, By &by, std::string &error);
  const Outcome &make(PhGeometryNode &node);
  // What a node makes something of, and all that decides what: false when there
  // is none, and `done` says so.
  struct Going {
    PhGeometryMaking making;
    std::string key;
    By by;
  };
  bool gather(PhGeometryNode &node, Going &going);
  const Outcome &finish(PhGeometryNode &node, Going &going);
  // Why a node cannot have the graph's solid; empty when it can.
  std::string wrongOfSolid(const PhGeometryNode &node) const;

  // ── Repeats ────────────────────────────────────────────────────────────────

  // The Repeat Begins before a node whose Repeat End is not.
  const Begins &openOf(const PhGraphNode &node);
  PhGeometryRepeatNode *beginOf(const PhGraphNode &end, std::string &error);
  // What the turns of one begin with; null when there is nothing to begin.
  const std::vector<Geometry> *partsOf(PhGeometryRepeatNode &begin,
                                       Outcome &given, int &count);
  const Outcome &repeat(PhGeometryNode &end);
  void enter(const PhGraphNode &node);
  void newTurn() {
    givens.clear();
    timeIsGiven.clear();
    turned.clear();
  }
  const Outcome &fail(PhGeometryNode &node, std::string why);
  void report(const PhGraphNode &node, const std::optional<PhDiagnostic> &said,
              const Geometry &geometry, double milliseconds, bool isKept);
  void dropOld();
  void drop(size_t to, uint64_t usedUntil);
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
  std::map<std::string, int> others;
  if (group) {
    given = givenIn(group->parent());
    ofTime = timeIsGiven[group->parent()];
    others = turned[group->parent()];
  } else {
    given[kTime] = PhExpressionValue(request->time);
    if (!turns.empty()) {
      given[kTurn] = PhExpressionValue(double(turns.back().index));
      given[kTurns] = PhExpressionValue(double(turns.back().count));
      others[kTurn] = others[kTurns] = int(turns.size());
    }
  }
  // ⚠️ There before its own are looked for: a wire may lead back here.
  givens[group] = given;
  timeIsGiven[group] = ofTime;
  turned[group] = others;
  for (const PhGraphNode *node :
       group ? group->container().nodes() : graph->nodes()) {
    const auto *input = dynamic_cast<const PhGraphInputNode *>(node);
    if (!input)
      continue;
    for (const PhGraphParameter &parameter :
         phGraphParameters(input->parameters())) {
      PhVariant value = parameter.fallback;
      By by;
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
          const auto number = sources.empty()
                                  ? std::nullopt
                                  : numberOf(sources.front(), by, error);
          if (!number)
            continue;
          // Of a moment: whoever reads it is, whatever it is called.
          result->usesTime |= by.time;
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
        others.erase(parameter.name);
        if (by.level > 0)
          others[parameter.name] = by.level;
      }
    }
  }
  timeIsGiven[group] = ofTime;
  turned[group] = std::move(others);
  return givens[group] = std::move(given);
}

// Null without an error where nothing is given.
std::optional<PhExpressionValue>
PhGeometryMaker::Impl::numberOf(const Source &source, By &by,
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
  by.add(readBy(formula.names(), number->parent()));
  std::string why;
  const auto worked = formula.evaluate(values, &why);
  if (!worked || !worked->isFinite()) {
    error = std::format("{}: {}", number->name(),
                        why.empty() ? "that comes to no number." : why);
    return std::nullopt;
  }
  return worked;
}

bool PhGeometryMaker::Impl::applyPins(PhGeometryNode &node, By &by,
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
      number = numberOf(sources.back(), by, error);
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
    // Of all the turns there were.
    if (const auto before = result->nodes.find(id);
        !turns.empty() && before != result->nodes.end()) {
      report.milliseconds += before->second.milliseconds;
      report.isKept = report.isKept && before->second.isKept;
      if (before->second.said.severity > report.said.severity)
        report.said = before->second.said;
    }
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

bool PhGeometryMaker::Impl::gather(PhGeometryNode &node, Going &going) {
  auto &[making, key, by] = going;
  std::string error;
  if (!applyPins(node, by, error)) {
    fail(node, std::move(error));
    return false;
  }
  making._given = givenIn(node.parent());
  for (const std::string &text : node.formulas())
    by.add(readBy(PhGeometryFormula(text).names(), node.parent()));

  // What comes in, made first.
  key = node.typeInfo()->name();
  for (const PhGraphPort *port : node.inputs()) {
    if (!port->drivesProperty().empty() || port->dataType() != "geometry")
      continue;
    key += std::format("\n{}<", port->name());
    std::vector<Source> sources;
    follow(*port, sources);
    if (node.isChoosing() && !sources.empty()) {
      const auto which = node.choose(making, sources.size());
      if (!which) {
        fail(node, making._said ? making._said->message
                                : std::string("It cannot say which."));
        return false;
      }
      sources = {std::move(sources[std::min(*which, sources.size() - 1)])};
    }
    auto &all = making._inputs[port->name()];
    for (const Source &source : sources) {
      if (!source.wrong.empty()) {
        fail(node, source.wrong);
        return false;
      }
      auto *from = const_cast<PhGeometryNode *>(
          dynamic_cast<const PhGeometryNode *>(source.node));
      if (!from) {
        // The mesh of a part looked at by itself, say: there is none.
        if (!source.node)
          continue;
        fail(node, std::format("{} gives no geometry.", source.node->name()));
        return false;
      }
      const Outcome outcome = make(*from);
      if (done.contains(&node)) // in a circle, said there
        return false;
      if (result->isStopped || !outcome.geometry) {
        done[&node] = {};
        return false;
      }
      by.add({outcome.isOfTime, outcome.level});
      key += outcome.key + ",";
      all.push_back(outcome.geometry);
    }
  }
  if (request->isStopped && request->isStopped()) {
    result->isStopped = true;
    done[&node] = {};
    return false;
  }

  key += "\n" + settings[&node];
  for (const std::string &text : node.formulas()) {
    const std::vector<std::string> names = PhGeometryFormula(text).names();
    for (const std::string &name : names)
      if (const auto found = making._given.find(name);
          found != making._given.end())
        key += std::format("\n{}={}", name, textOf(found->second));
  }
  if (node.readsMesh()) {
    result->readsMesh = true;
    making._mesh = request->mesh;
    key += std::format("\nmesh {}", request->mesh ? inputs : 0);
  }
  if (node.readsSpline()) {
    result->readsSpline = true;
    making._spline = request->spline;
    key += std::format("\nspline {}", request->spline ? splines : 0);
  }
  if (const auto box = node.readsSolid()) {
    if (std::string wrong = wrongOfSolid(node); !wrong.empty()) {
      fail(node, std::move(wrong));
      return false;
    }
    result->solid = std::make_shared<const PhGeometrySolidBox>(*box);
    making._solid = request->solid;
    key += std::format("\nsolid {}", request->solid ? solids : 0);
  }
  for (const PhRef<PhResource> &each : node.resources()) {
    PhResource *resource = each.get();
    if (!resource)
      continue;
    // Before it is read: what changes meanwhile is another version.
    const uint64_t version = resource->version();
    try {
      resource->load();
    } catch (const std::exception &) {
      // It says so itself, and the node has nothing of it.
    }
    result->resources.emplace_back(each, version);
    key += std::format("\nresource {} {}", resource->serial(), version);
  }
  result->usesTime |= by.time;
  key = phSha256(key);
  return true;
}

std::string
PhGeometryMaker::Impl::wrongOfSolid(const PhGeometryNode &node) const {
  if (node.parent())
    return "A Solid to Mesh has to be in the graph itself, not in a group or "
           "a part of it.";
  const auto wiredTo = [&](const PhGraphNode &each) -> const PhGraphPort * {
    const auto *pin = each.findInput("distance");
    const auto found = pin ? wires.find(pin) : wires.end();
    return found == wires.end() ? nullptr : found->second.back();
  };
  const PhGraphPort *solid = wiredTo(node);
  if (!solid)
    return "Wire a shape into the distance, such as a Sphere.";
  // The shader is of one.
  for (const PhGraphNode *other : graph->nodes()) {
    const bool isOutput =
        other->typeInfo()->name() == "ShaderSolidOutputNode" ||
        other->typeName() == "ShaderSolidOutputNode";
    const bool isAnother = dynamic_cast<const PhGeometrySolidNode *>(other);
    if ((isOutput || isAnother) && wiredTo(*other) && wiredTo(*other) != solid)
      return "A graph has one solid: wire the same into this as into the "
             "others, and combine them before.";
  }
  return {};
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
  if (dynamic_cast<PhGeometryRepeatEndNode *>(&node))
    return repeat(node);
  for (const Turn &turn : turns)
    if (turn.begin == &node) {
      report(node, PhDiagnostic::ok(std::format("{} turns", turn.count)),
             turn.with.geometry, 0.0, true);
      return done[&node] = turn.with;
    }
  Going going;
  if (!gather(node, going))
    return done[&node];
  return finish(node, going);
}

const PhGeometryMaker::Impl::Outcome &
PhGeometryMaker::Impl::finish(PhGeometryNode &node, Going &going) {
  auto &[making, key, by] = going;
  const auto kept = made.find(key);
  if (kept != made.end()) {
    Made &old = kept->second;
    old.used = ++uses;
    report(node, old.said, old.geometry, old.milliseconds, true);
    return done[&node] = {old.geometry, std::move(key), by.time, by.level};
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
           .used = ++uses,
           .isOfTime = by.time,
           .parts = {}};
  bytes += now.bytes;
  report(node, now.said, geometry, milliseconds, false);
  made.emplace(key, std::move(now));
  return done[&node] = {geometry, std::move(key), by.time, by.level};
}

// ── Repeats ──────────────────────────────────────────────────────────────────

const PhGeometryMaker::Impl::Begins &
PhGeometryMaker::Impl::openOf(const PhGraphNode &node) {
  const auto [found, isNew] = open.try_emplace(&node);
  if (!isNew)
    return found->second; // of one in a circle, what is known so far
  Begins begins;
  for (const PhGraphPort *port : node.inputs()) {
    if (!port->drivesProperty().empty())
      continue;
    std::vector<Source> sources;
    follow(*port, sources);
    for (const Source &source : sources)
      if (source.node) {
        const Begins &its = openOf(*source.node);
        begins.insert(its.begin(), its.end());
      }
  }
  open[&node] = begins;
  if (dynamic_cast<const PhGeometryRepeatEndNode *>(&node)) {
    std::string error;
    if (auto *begin = beginOf(node, error))
      open[&node].erase(begin);
  } else if (auto *begin = const_cast<PhGeometryRepeatNode *>(
                 dynamic_cast<const PhGeometryRepeatNode *>(&node))) {
    open[&node].insert(begin);
  }
  return open[&node];
}

// The innermost of those before it.
PhGeometryRepeatNode *PhGeometryMaker::Impl::beginOf(const PhGraphNode &end,
                                                     std::string &error) {
  Begins begins;
  for (const PhGraphPort *port : end.inputs()) {
    std::vector<Source> sources;
    follow(*port, sources);
    for (const Source &source : sources)
      if (source.node) {
        const Begins &its = openOf(*source.node);
        begins.insert(its.begin(), its.end());
      }
  }
  std::vector<PhGeometryRepeatNode *> innermost;
  for (PhGeometryRepeatNode *begin : begins)
    if (std::ranges::none_of(begins, [&](const PhGeometryRepeatNode *other) {
          return other != begin && openOf(*other).contains(begin);
        }))
      innermost.push_back(begin);
  if (innermost.size() == 1)
    return innermost.front();
  error = innermost.empty()
              ? "There is no Repeat Begin before it."
              : "Two Repeat Begins come to it: each needs an end of its own.";
  return nullptr;
}

const std::vector<Geometry> *
PhGeometryMaker::Impl::partsOf(PhGeometryRepeatNode &begin, Outcome &given,
                               int &count) {
  Going going;
  if (!gather(begin, going))
    return nullptr;
  given = {nullptr, going.key, going.by.time, going.by.level};
  auto found = made.find(going.key);
  if (found == made.end()) {
    Made now{.geometry = going.making.input("geometry"),
             .said = {},
             .isOfTime = going.by.time,
             .parts = {}};
    now.parts = begin.parts(now.geometry);
    // Of so many that nobody can wait for them, the first.
    if (now.parts.size() > PhGeometryRepeatNode::kMostTurns) {
      now.said = PhDiagnostic::warning(
          std::format("There are {}: only the first {} have a turn.",
                      now.parts.size(), PhGeometryRepeatNode::kMostTurns));
      now.parts.resize(PhGeometryRepeatNode::kMostTurns);
    }
    now.bytes = now.geometry->bytes();
    for (const Geometry &part : now.parts)
      now.bytes += part->bytes();
    bytes += now.bytes;
    found = made.emplace(going.key, std::move(now)).first;
  }
  found->second.used = ++uses;
  if (found->second.said)
    report(begin, found->second.said, found->second.geometry, 0.0, true);
  given.geometry = found->second.geometry;
  count = begin.each() == PhGeometryEach::Times
              ? begin.times()
              : static_cast<int>(found->second.parts.size());
  return &found->second.parts;
}

const PhGeometryMaker::Impl::Outcome &
PhGeometryMaker::Impl::repeat(PhGeometryNode &end) {
  std::string error;
  PhGeometryRepeatNode *begin = beginOf(end, error);
  if (!begin)
    return fail(end, std::move(error));
  Outcome with;
  int count = 0;
  const auto *kept = partsOf(*begin, with, count);
  if (!kept)
    return done[&end] = {};
  // Its own: what is kept may be let go of meanwhile.
  const std::vector<Geometry> parts = *kept;
  const bool goesOn = begin->each() == PhGeometryEach::Times;
  const auto level = static_cast<int>(turns.size()) + 1;

  Going whole;
  whole.by = {with.isOfTime, with.level};
  whole.key = "turns of " + with.key;
  auto &all = whole.making._inputs["geometry"];
  if (goesOn)
    all.push_back(with.geometry);
  const std::string from = with.key;
  Outcome fault;
  bool isWell = true;
  for (int i = 0; i < count && isWell; ++i) {
    if (!goesOn) {
      with.geometry = parts[size_t(i)];
      with.key = phSha256(std::format("{} {}", from, i));
    }
    with.level = level;
    turns.push_back({begin, i, count, with});
    newTurn();
    Going going;
    isWell = gather(end, going);
    if (isWell) {
      whole.by.time |= going.by.time;
      if (goesOn) {
        with.geometry = going.making.input("geometry");
        with.key = going.key;
        with.isOfTime |= going.by.time;
        all = {with.geometry};
        whole.key = "turns of " + going.key;
      } else {
        for (const Geometry &each : going.making.inputs("geometry"))
          all.push_back(each);
        whole.key += "," + going.key;
      }
    }
    // What is the same in every turn need not be asked for again.
    std::erase_if(done, [&](const auto &entry) {
      const bool isOfTurn = entry.second.level >= level;
      if (!isOfTurn && entry.second.geometry)
        whole.by.level = std::max(whole.by.level, entry.second.level);
      return isOfTurn;
    });
    turns.pop_back();
    if (bytes > kMostKept)
      drop(kMostKept / 2, uses);
  }
  newTurn();
  if (!isWell)
    return done[&end] = {};
  whole.key = phSha256(whole.key);
  return finish(end, whole);
}

// To look at what is within a repeat, or has no end: it is as in the first
// turn, of the outermost first.
void PhGeometryMaker::Impl::enter(const PhGraphNode &node) {
  std::vector<PhGeometryRepeatNode *> begins(openOf(node).begin(),
                                             openOf(node).end());
  std::ranges::stable_sort(begins, {}, [&](const PhGeometryRepeatNode *each) {
    return openOf(*each).size();
  });
  for (PhGeometryRepeatNode *begin : begins) {
    Outcome with;
    int count = 0;
    const auto *parts = partsOf(*begin, with, count);
    if (!parts)
      return;
    with.geometry =
        parts->empty() ? std::make_shared<PhGeometry>() : parts->front();
    with.key = phSha256(with.key + " 0");
    with.level = static_cast<int>(turns.size()) + 1;
    turns.push_back({begin, 0, count, std::move(with)});
    newTurn();
  }
}

void PhGeometryMaker::Impl::dropOld() {
  // One of a moment that is over is not asked for again.
  std::erase_if(made, [&](const auto &entry) {
    const bool isOver = entry.second.isOfTime && entry.second.used <= before;
    bytes -= isOver ? entry.second.bytes : 0;
    return isOver;
  });
  if (bytes > kMostKept)
    drop(kMostKept, before);
}

// Those not used for the longest, until the rest is no more than that.
void PhGeometryMaker::Impl::drop(size_t to, uint64_t usedUntil) {
  std::vector<std::pair<uint64_t, std::string>> oldest;
  for (const auto &[key, each] : made)
    oldest.emplace_back(each.used, key);
  std::ranges::sort(oldest);
  for (const auto &[used, key] : oldest) {
    if (bytes <= to || used > usedUntil)
      break;
    const auto found = made.find(key);
    bytes -= found->second.bytes;
    made.erase(found);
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
  impl.before = impl.uses;
  impl.request = &request;
  impl.result = &result;
  impl.done.clear();
  impl.under.clear();
  impl.givens.clear();
  impl.timeIsGiven.clear();
  impl.turned.clear();
  impl.turns.clear();
  impl.open.clear();
  impl.failed.reset();
  if (!impl.load(request.model)) {
    result.status = PhDiagnostic::error("The graph could not be read.");
    return result;
  }
  if (request.mesh != impl.input) {
    impl.input = request.mesh;
    ++impl.inputs;
  }
  if (const auto &spline = request.spline;
      spline != impl.spline &&
      !(spline && impl.spline && *spline == *impl.spline)) {
    impl.spline = spline;
    ++impl.splines;
  }
  if (request.solid != impl.solid) {
    impl.solid = request.solid;
    ++impl.solids;
  }
  PhGeometryNode *end = impl.shown();
  if (!end) {
    result.status =
        PhDiagnostic::info("There is no Geometry Output in the graph.");
    return result;
  }
  impl.enter(*end);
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
  if (dynamic_cast<PhGeometryOutputNode *>(end) && !impl.turns.empty())
    result.status = PhDiagnostic::warning(
        std::format("There is no Repeat End after {}: this is its first turn.",
                    impl.turns.back().begin->name()));
  else if (impl.cutShort)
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
