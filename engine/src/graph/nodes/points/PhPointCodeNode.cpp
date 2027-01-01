#include "graph/nodes/points/PhPointCodeNode.hpp"

#include "core/PhObjectMeta.hpp"
#include "core/PhRef.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "math/PhExpression.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhGpuPoints.hpp"
#include "render/PhPointCode.hpp"
#include "render/PhPointGrid.hpp"
#include "render/PhPointOps.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace {

constexpr const char *kFirst =
    "// Runs for every point: p comes in, and goes on as it is left.\n"
    "void main(inout Point p, float height = 0.1, float speed = 1.0)\n"
    "{\n"
    "    p.position.y += height * sin(p.position.x * 5.0 + time * speed);\n"
    "}\n";

using Points = std::shared_ptr<PhGpuPoints>;
using Program = std::shared_ptr<const PhPointProgram>;

std::string pinType(const std::string &type) {
  return type == "bool"     ? "bool"
         : type == "float2" ? "vec2"
         : type == "float3" ? "vec3"
         : type == "float4" ? "any"
                            : "number";
}

// Where the points were found, and how far each side of it goes out for every
// one of what `passed` counts.
struct Whereabouts {
  PhAABB box;
  double at = 0.0;
  PhVector3f down{0.0f, 0.0f, 0.0f};
  PhVector3f up{0.0f, 0.0f, 0.0f};

  Whereabouts(const PhAABB &found, double when,
              const std::optional<Whereabouts> &before)
      : box(found), at(when) {
    if (!before || !before->box.isValid() || !box.isValid() || at <= before->at)
      return;
    const auto passed = static_cast<float>(at - before->at);
    for (int axis = 0; axis < 3; ++axis) {
      down[axis] =
          std::max(before->box.min[axis] - box.min[axis], 0.0f) / passed;
      up[axis] = std::max(box.max[axis] - before->box.max[axis], 0.0f) / passed;
    }
  }

  // Where they may have come to: as far on as they went, half as much again
  // for what speeds up, and a little.
  PhAABB by(double when) const {
    PhAABB roomy = box;
    if (!box.isValid())
      return roomy;
    const float on = 1.5f * static_cast<float>(std::max(when - at, 0.0));
    for (int axis = 0; axis < 3; ++axis) {
      const float little = (box.max[axis] - box.min[axis]) * 0.05f;
      roomy.min[axis] -= little + on * down[axis];
      roomy.max[axis] += little + on * up[axis];
    }
    return roomy;
  }
};

} // namespace

struct PhPointCodeNode::Impl {
  explicit Impl(PhGraphNode *node) : status(node) {}

  std::string text = kFirst;
  int count = 0;
  float stepRate = 0.0f;
  float nearbyReach = 0.1f;
  PhPointGrid grid;
  PhStatus status;

  std::shared_ptr<PhPointCode> code;
  // The last that compiled, which goes on until `code` has; and the one before,
  // which undo asks for next.
  std::shared_ptr<PhPointCode> compiled;
  std::shared_ptr<PhPointCode> before;
  Program program; // of `compiled`

  // Pins the code no longer asks for, to come back with their wires.
  std::map<std::string, std::shared_ptr<PhGraphPort>> formerPins;

  // What was worked with the last time.
  std::vector<uint64_t> seen;
  uint64_t seenReset = 0;
  bool changed = true;

  Points last;
  double time = 0.0;
  double lastStep = 0.0;
  double due = 0.0; // the time no step was made for yet
  uint32_t number = 0;

  // Where the points went is told by the GPU, some frames late.
  PhPointSurvey survey;
  Points asked;
  double askedAt = 0.0;
  std::optional<Whereabouts> found;
  float largest = 1.0f;
  // How far on the points are: the seconds they went through or, of code that
  // does not go on by itself, how often they were made. How many frames an
  // answer takes changes from one to the next.
  double passed = 0.0;

  void startOver() {
    last.reset();
    time = lastStep = due = 0.0;
    number = 0;
    found.reset();
    asked.reset();
    passed = 0.0;
  }
  // Whether a step is to be made though nothing came in.
  bool isDue() const {
    return program && program->goesOn &&
           (stepRate > 0.0f ? due * stepRate >= 1.0 - 1e-6 : due > 0.0);
  }

  // The newest code that compiled, in place of the one before it.
  void takeCompiled() {
    if (code == compiled) {
      // Made again, by another compiler.
      if (auto made = code ? code->program() : nullptr; made != program) {
        program = std::move(made);
        changed = true;
      }
      return;
    }
    auto made = code->program();
    if (!made)
      return;
    program = std::move(made);
    changed = true;
    const auto old = std::exchange(before, std::exchange(compiled, code));
    if (old && old != before && old != compiled && old.use_count() == 1)
      old->discard();
  }

  Points step(const Points &points, double delta,
              std::vector<std::optional<std::array<double, 4>>> values) {
    passed += program->goesOn ? delta : 1.0;
    PhPointCode::Step step;
    step.points = points;
    step.count = static_cast<uint32_t>(count);
    step.previous = program->usesPrevious ? last : nullptr;
    step.number = number;
    step.time = time;
    step.deltaTime = delta;
    step.values = std::move(values);
    // Until it is told where they went: about where they came from.
    step.bounds = found ? found->by(passed) : guessed(points);
    step.nearbyReach = nearbyReach;
    step.grid = &grid;
    step.largest = std::max(largest, points ? points->largest() : 1.0f);
    return PhPointCode::run(*program, step);
  }
  static PhAABB guessed(const Points &points) {
    PhAABB bounds = points ? points->bounds() : PhAABB();
    if (!bounds.isValid())
      return bounds;
    const PhVector3f out = (bounds.max - bounds.min) * 0.5f;
    bounds.expand(PhVector3f(bounds.min - out));
    bounds.expand(PhVector3f(bounds.max + out));
    return bounds;
  }

  // Asks where the points are, and takes the answer to the last time. Whether
  // `last` is told of anew.
  bool locate() {
    bool told = false;
    if (const auto answer = survey.take(); answer && asked && last) {
      PhAABB box;
      if (answer->count > 0) {
        box.expand(answer->min);
        box.expand(answer->max);
      }
      found = Whereabouts(box, askedAt, found);
      largest = answer->count > 0 ? answer->largest : 0.0f;
      // Of the very points there are, that is where they are.
      const bool still = asked->buffer() == last->buffer() && !program->goesOn;
      last = std::make_shared<PhGpuPoints>(last->buffer(), last->count(),
                                           still ? box : found->by(passed),
                                           largest);
      if (still)
        asked = last;
      told = true;
    }
    if (last && !survey.isPending() &&
        (!asked || asked->buffer() != last->buffer())) {
      // Whether it could be asked or not: a GPU that would not is not asked
      // every frame about the same ones.
      asked = last;
      askedAt = passed;
      survey.ask(*last);
    }
    return told;
  }
};

PhPointCodeNode::PhPointCodeNode() : _impl(std::make_unique<Impl>(this)) {
  setName("Point Code");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("points", "points");
  addExecInput("reset");
  addOutput("points", "points");
  _impl->status.info("Waiting for points.");
  _impl->code = PhPointCode::of(_impl->text);
  syncPins();
}

PhPointCodeNode::~PhPointCodeNode() = default;

const std::string &PhPointCodeNode::code() const { return _impl->text; }
void PhPointCodeNode::setCode(const std::string &code) {
  if (_impl->text == code)
    return;
  _impl->text = code;
  _impl->code = PhPointCode::of(code);
  _impl->changed = true;
  syncPins();
  if (graph())
    follow();
  notifyPropertyChanged("code");
  notifyPropertyChanged("looksNearby");
}

int PhPointCodeNode::count() const { return _impl->count; }
void PhPointCodeNode::setCount(int count) {
  count = std::clamp(count, 0, static_cast<int>(PhGpuPoints::MostPoints));
  if (_impl->count == count)
    return;
  _impl->count = count;
  _impl->changed = true;
  notifyPropertyChanged("count");
}

float PhPointCodeNode::stepRate() const { return _impl->stepRate; }
void PhPointCodeNode::setStepRate(float perSecond) {
  perSecond =
      std::isfinite(perSecond) ? std::clamp(perSecond, 0.0f, 1000.0f) : 0.0f;
  if (_impl->stepRate == perSecond)
    return;
  _impl->stepRate = perSecond;
  notifyPropertyChanged("stepRate");
}

float PhPointCodeNode::nearbyReach() const { return _impl->nearbyReach; }
void PhPointCodeNode::setNearbyReach(float metres) {
  metres = std::isfinite(metres) ? std::clamp(metres, 0.001f, 1000.0f) : 0.1f;
  if (_impl->nearbyReach == metres)
    return;
  _impl->nearbyReach = metres;
  _impl->changed = true;
  notifyPropertyChanged("nearbyReach");
}

// In a comment as well, which does no harm: the code is read by the compiler.
bool PhPointCodeNode::looksNearby() const {
  return _impl->text.find("nearby") != std::string::npos;
}

PhDiagnostic PhPointCodeNode::status() const { return _impl->status.get(); }

void PhPointCodeNode::setGraph(PhGraph *graph) {
  PhGraphNode::setGraph(graph);
  // Not before it is in one: a node read from a file is made with the code of a
  // new one, which is not to be compiled for that.
  if (graph)
    follow();
}

void PhPointCodeNode::follow() {
  _impl->code->whenBuilt(
      [self = PhRef<PhObject>(this), code = std::weak_ptr(_impl->code)] {
        auto *node = dynamic_cast<PhPointCodeNode *>(self.get());
        const auto built = code.lock();
        if (!node || !built || node->_impl->code != built)
          return;
        // A graph that does not run says it as well. One that runs may have
        // said more by now.
        if (auto status = built->status(); status.severity != PhSeverity::Ok)
          node->_impl->status.report(std::move(status));
        else if (built->program() != node->_impl->program)
          node->_impl->status.ok("Ready");
      });
  if (auto status = _impl->code->status(); status.severity == PhSeverity::Error)
    _impl->status.report(std::move(status));
  else if (!_impl->code->program())
    _impl->status.info("Compiling");
  _impl->code->build();
}

PhGraphPort *PhPointCodeNode::pinNamed(const std::string &name) const {
  for (PhGraphPort *port : inputs())
    if (port->name() == name && port->drivesProperty().empty())
      return port;
  return nullptr;
}

void PhPointCodeNode::syncPins() {
  const auto values = _impl->code->values();
  // Half written: what it will take is not known yet, and what is wired up is
  // not to be lost over it. ⚠️ In no graph yet, it is being read from a file
  // (PhGraphArchive), which brings the pins it had after this: those of a new
  // node would be there twice.
  if (!values && graph())
    return;
  // All of them, to be put back in the order of the code.
  for (PhGraphPort *port : inputs())
    if (port->drivesProperty().empty() && port->isData() &&
        port->name() != "points")
      _impl->formerPins[port->name()] = detachPort(port);
  if (!values)
    return;
  for (const auto &value : *values) {
    const std::string type = pinType(value.type);
    if (auto former = _impl->formerPins.extract(value.name)) {
      former.mapped()->setDataType(type);
      addPort(std::move(former.mapped()));
    } else {
      addInput(value.name, type);
    }
  }
}

bool PhPointCodeNode::needsGraphTick() const {
  const Impl &d = *_impl;
  return d.isDue() || d.survey.isPending() ||
         (d.code == d.compiled ? d.code->program() != d.program
                               : d.code->program() != nullptr);
}

void PhPointCodeNode::process() {
  Impl &d = *_impl;
  d.takeCompiled();
  if (const uint64_t reset = findInput("reset")->revision();
      std::exchange(d.seenReset, reset) != reset) {
    d.startOver();
    d.changed = true;
  }
  std::vector<uint64_t> seen;
  for (const PhGraphPort *port : inputs())
    if (port->isData())
      seen.push_back(port->revision());
  if (d.seen != seen) {
    d.seen = std::move(seen);
    d.changed = true;
  }

  const auto points = findInput("points")->value().getAs<PhGpuPoints>();
  const bool some =
      points ? points->count() > 0 : d.count > 0 && !wiredInto("points");
  const auto give = [&] {
    findOutput("points")->setValue(d.last ? PhVariant(d.last) : PhVariant());
  };
  // What is wrong with the code comes first, though the last goes on.
  PhDiagnostic status = d.code->status();
  const bool isWrong = status.severity == PhSeverity::Error ||
                       status.severity == PhSeverity::Warning;
  if (!some || !d.program) {
    if (d.last) {
      d.startOver();
      give();
    }
    d.changed = true;
    d.status.report(
        isWrong ? std::move(status)
        : !some ? PhDiagnostic::info("Waiting for points: wire some in, or set "
                                     "how many it begins with.")
                : PhDiagnostic::info("Compiling"));
    return;
  }

  std::vector<std::optional<std::array<double, 4>>> values;
  std::string wrong;
  for (const auto &value : d.program->values) {
    auto &given = values.emplace_back();
    const PhGraphPort *port = pinNamed(value.name);
    if (!port || !port->value().isValid() || port->value().isNull())
      continue;
    const auto read = PhExpressionValue::from(port->value());
    if (!read) {
      wrong =
          std::format("{} is not a number or a vector of up to 4", value.name);
      continue;
    }
    given = read->v;
    // One number goes for all of a vector's.
    if (read->width == 1)
      given->fill(read->v[0]);
  }

  bool stepped = false, failed = false;
  const auto step = [&](double delta) {
    Points made = d.step(points, delta, values);
    failed = !made;
    if (failed)
      return;
    d.last = std::move(made);
    d.lastStep = delta;
    stepped = true;
  };
  // The first is where it starts from: no time has passed.
  if (!d.last)
    step(0.0);
  if (!d.program->goesOn) {
    d.due = 0.0;
  } else if (!failed) {
    int steps = d.due > 0.0 ? 1 : 0;
    double each = d.due;
    if (d.stepRate > 0.0f) {
      each = 1.0 / d.stepRate;
      const double whole = std::floor(d.due * d.stepRate + 1e-6);
      d.due = std::max(d.due - whole * each, 0.0);
      steps = static_cast<int>(std::min<double>(whole, MostSteps));
    } else {
      d.due = 0.0;
    }
    for (int i = 0; i < steps && !failed; ++i) {
      ++d.number;
      d.time += each;
      step(each);
    }
  }
  // The same moment with what is new. A simulation takes that along in its next
  // step: another now would be one too many.
  if (!stepped && !failed && d.changed && !d.program->usesPrevious)
    step(d.lastStep);
  d.changed = false;

  if (d.locate() || stepped)
    give();
  if (isWrong)
    d.status.report(std::move(status));
  else if (failed)
    d.status.error("The GPU could not make the points.");
  else if (!wrong.empty())
    d.status.error(wrong);
  else
    d.status.ok("Ready");
}

void PhPointCodeNode::onStart() {
  _impl->startOver();
  _impl->changed = true;
  _impl->seenReset = findInput("reset")->revision();
}

void PhPointCodeNode::onUpdate(double deltaTime) {
  // It goes on from its first points: until there are some, no time passes.
  if (_impl->last && std::isfinite(deltaTime))
    _impl->due += std::max(deltaTime, 0.0);
}

PH_REGISTRATION {
  PhType<PhPointCodeNode>("PointCodeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Points")
      .typeMeta(PhMeta::Label, "Point Code")
      // What was compiled goes with an exported project (PhProjectExport).
      .typeMeta(PhMeta::UsesProviders, "shaderGraph")
      .typeMeta(PhMeta::Description,
                "HLSL of your own, run on the GPU for every point. The "
                "arguments of its main after the point are the inputs. Code "
                "that goes on from previous() is a simulation of its own.")
      .property("code", &PhPointCodeNode::code, &PhPointCodeNode::setCode)
      .meta(PhMeta::Widget, "code")
      .meta(PhMeta::Description,
            "void main(inout Point p, float amount = 0.5) and whatever it "
            "calls. A point has a position, size (0 is not shown), rotation "
            "(a quaternion), color, velocity, intensity and custom, four "
            "numbers for any use. An argument is a float, float2, float3, "
            "float4, int or bool; = 0.5 is what it is with nothing given. "
            "There are index and count, time, deltaTime and frame, "
            "previous() for the point as it was left the step before, "
            "previous(i) and incoming(i) for another one, nearby() for those "
            "round it (Nearby other = nearby(); while (other.next()) "
            "p.position += other.away * 0.1;), random(n), "
            "noise(p), swirl(p), turnAbout(axis, angle), turnBy(rotation, "
            "vector) and turnAfter(last, first). A loop without an end can "
            "hang the whole GPU.")
      .property("count", &PhPointCodeNode::count, &PhPointCodeNode::setCount)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, static_cast<int>(PhGpuPoints::MostPoints))
      .meta(PhMeta::Description,
            "How many points it begins with when nothing is wired in: all at "
            "the origin, for the code to put somewhere by their index.")
      .property("stepRate", &PhPointCodeNode::stepRate,
                &PhPointCodeNode::setStepRate)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1000.0)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Description,
            "How many steps a second code that reads the clock or previous() "
            "makes, so that it does the same at any frame rate. 0 is one a "
            "frame.")
      .readOnlyProperty("looksNearby", &PhPointCodeNode::looksNearby)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("nearbyReach", &PhPointCodeNode::nearbyReach,
                &PhPointCodeNode::setNearbyReach)
      .meta(PhMeta::EditorVisibleWhen, "looksNearby")
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 1000.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far off nearby() finds other points. The further, the more "
            "there are to go through: no more than the code needs.")
      .readOnlyProperty("status", &PhPointCodeNode::status);
}
