#include "scene/graph/nodes/cv/PhOpticalFlowNode.hpp"

#include "PhEngine.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhImagePainter.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhOpticalFlow.hpp"
#include "cv/PhOpticalFlowServer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResource.hpp"
#include "resource/cv/PhOpticalFlowResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace {

// What a step is made of: another of these is another step.
struct StepKey {
  std::string method;
  std::string modelFile;
  PhFlowStepOptions options;
  bool operator==(const StepKey &) const = default;
};

PhOpticalFlowServer *flowServer() {
  return PhEngine::getInstance().findSubsystem<PhOpticalFlowServer>();
}

bool needsModel(const std::string &method) {
  auto *server = flowServer();
  const auto found = server ? server->findMethod(method) : std::nullopt;
  return found && found->needsModel;
}

PhVariant vec2(const PhVector2f &v) {
  return PhVariant(std::make_shared<PhVector2f>(v));
}

// A pulse arrived since the revision kept.
bool pulsed(PhGraphPort *port, uint64_t &kept) {
  if (!port)
    return false;
  const uint64_t now = port->revision();
  const bool arrived = now != kept;
  kept = now;
  return arrived;
}

} // namespace

// ── Optical Flow ──────────────────────────────────────────────────────────

struct PhOpticalFlowNode::Impl {
  std::string method;
  PhRef<PhResource> model;
  PhFlowStepOptions options;
  int resolution = 240;
  float maxMotion = 0.02f;
  PhFlowColours colours = PhFlowColours::Wheel;
  uint64_t resetRevision = 0;

  // The job's.
  StepKey jobKey;
  int jobResolution = 0;
  float jobMaxMotion = 0.0f;
  PhFlowColours jobColours = PhFlowColours::Wheel;
  bool jobReset = false;
  std::optional<StepKey> made;
  std::unique_ptr<PhFlowSequence> sequence;
  std::shared_ptr<const PhImage> picture;
  const PhImage *lastPicture = nullptr;
  uint64_t lastRevision = 0;
  int lastResolution = -1;
  std::shared_ptr<PhImage> flow;
  std::shared_ptr<PhImage> shown;
  std::string error;
};

PhOpticalFlowNode::PhOpticalFlowNode() : _impl(std::make_unique<Impl>()) {
  setName("Optical Flow");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("image", "image");
  addExecInput("reset");
  addOutput("flow", "image");
  addOutput("image", "image");
  addOutput("error", "string");
  addExecOutput("done");
}

PhOpticalFlowNode::~PhOpticalFlowNode() = default;

std::string PhOpticalFlowNode::getMethod() const { return _impl->method; }
void PhOpticalFlowNode::setMethod(const std::string &method) {
  if (_impl->method == method)
    return;
  _impl->method = method;
  notifyPropertyChanged("method");
}
PhRef<PhResource> PhOpticalFlowNode::getModel() const { return _impl->model; }
void PhOpticalFlowNode::setModel(PhRef<PhResource> model) {
  if (_impl->model.shared() == model.shared())
    return;
  _impl->model = std::move(model);
  notifyPropertyChanged("model");
}
bool PhOpticalFlowNode::methodNeedsModel() const {
  return needsModel(_impl->method);
}
std::string PhOpticalFlowNode::methodChoices() const {
  return PhOpticalFlowResource::methodChoicesOf(false);
}
std::string PhOpticalFlowNode::modelChoices() const {
  return PhOpticalFlowResource::modelChoicesOf(_impl->method);
}

#define PH_FLOW_NODE_SETTING(Class, Type, Getter, Setter, member, name, ...)   \
  Type Class::Getter() const { return _impl->member; }                         \
  void Class::Setter(Type value) {                                             \
    __VA_ARGS__;                                                               \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    notifyPropertyChanged(name);                                               \
  }
PH_FLOW_NODE_SETTING(PhOpticalFlowNode, PhFlowQuality, getQuality, setQuality,
                     options.quality, "quality", )
PH_FLOW_NODE_SETTING(PhOpticalFlowNode, PhFlowModelValues, getModelValues,
                     setModelValues, options.modelValues, "modelValues", )
PH_FLOW_NODE_SETTING(PhOpticalFlowNode, int, getResolution, setResolution,
                     resolution, "resolution", value = std::max(0, value))
PH_FLOW_NODE_SETTING(PhOpticalFlowNode, float, getMaxMotion, setMaxMotion,
                     maxMotion, "maxMotion", value = std::max(0.0f, value))
PH_FLOW_NODE_SETTING(PhOpticalFlowNode, PhFlowColours, getColours, setColours,
                     colours, "colours", )

bool PhOpticalFlowNode::prepareJob() {
  _impl->jobReset |= pulsed(findInput("reset"), _impl->resetRevision);
  auto *input = findInput("image");
  auto picture = input ? input->value().getAs<PhImage>() : nullptr;
  if (!picture)
    return false;
  // A new picture; the same one again is no motion.
  const uint64_t revision = getPropertyRevision();
  if (picture.get() == _impl->lastPicture && revision == _impl->lastRevision)
    return false;
  _impl->lastPicture = picture.get();
  _impl->lastRevision = revision;
  _impl->picture = std::move(picture);
  _impl->jobKey.method = _impl->method;
  if (_impl->jobKey.method.empty())
    if (auto *server = flowServer())
      _impl->jobKey.method = server->defaultMethod(PhFlowKind::Dense);
  _impl->jobKey.modelFile =
      PhOpticalFlowResource::modelFileOf(_impl->model.get());
  _impl->jobKey.options = _impl->options;
  _impl->jobResolution = _impl->resolution;
  _impl->jobMaxMotion = _impl->maxMotion;
  _impl->jobColours = _impl->colours;
  return true;
}

void PhOpticalFlowNode::runJob() {
  _impl->flow = nullptr;
  _impl->shown = nullptr;
  _impl->error.clear();
  if (!_impl->made || *_impl->made != _impl->jobKey) {
    _impl->made = _impl->jobKey;
    _impl->sequence.reset();
    auto *server = flowServer();
    std::string error;
    if (_impl->jobKey.method.empty())
      error = "No way of finding optical flow needs no model: enable the "
              "OpenCV plugin, or choose ONNX Model and a model.";
    else if (server)
      if (auto step =
              server->createDense(_impl->jobKey.method, _impl->jobKey.modelFile,
                                  _impl->jobKey.options, error))
        _impl->sequence = std::make_unique<PhFlowSequence>(std::move(step));
    _impl->error = error;
  }
  if (!_impl->sequence) {
    if (_impl->error.empty())
      _impl->error = "No way of finding optical flow.";
    _impl->made.reset();
    return;
  }
  if (_impl->jobReset || _impl->jobResolution != _impl->lastResolution) {
    _impl->sequence->reset();
    _impl->jobReset = false;
    _impl->lastResolution = _impl->jobResolution;
  }
  if (!_impl->sequence->push(_impl->picture, _impl->jobResolution, _impl->flow,
                             _impl->error))
    return;
  _impl->shown = phColorizeFlow(*_impl->flow,
                                _impl->jobMaxMotion *
                                    static_cast<float>(_impl->flow->width()),
                                _impl->jobColours);
}

void PhOpticalFlowNode::publishResult() {
  findOutput("error")->setValue(_impl->error);
  // The first picture gives no flow, and is no failure: the last flow stays.
  if (!_impl->flow && _impl->error.empty())
    return;
  findOutput("flow")->setValue(_impl->flow ? PhVariant(_impl->flow)
                                           : PhVariant());
  findOutput("image")->setValue(_impl->shown ? PhVariant(_impl->shown)
                                             : PhVariant());
  if (_impl->flow)
    trigger("done");
}

void PhOpticalFlowNode::onAsyncReset() {
  _impl->lastPicture = nullptr;
  _impl->picture = nullptr;
  _impl->jobReset = true;
  if (auto *reset = findInput("reset"))
    _impl->resetRevision = reset->revision();
}

// ── Flow Colorize ─────────────────────────────────────────────────────────

PhFlowColorizeNode::PhFlowColorizeNode() {
  setName("Flow Colorize");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("flow", "image");
  addOutput("image", "image");
}

void PhFlowColorizeNode::setMaxMotion(float widths) {
  widths = std::max(0.0f, widths);
  if (_maxMotion == widths)
    return;
  _maxMotion = widths;
  notifyPropertyChanged("maxMotion");
}

void PhFlowColorizeNode::setColours(PhFlowColours colours) {
  if (_colours == colours)
    return;
  _colours = colours;
  notifyPropertyChanged("colours");
}

void PhFlowColorizeNode::process() {
  auto flow = findInput("flow")->value().getAs<PhImage>();
  std::shared_ptr<PhImage> out =
      flow ? phColorizeFlow(*flow,
                            _maxMotion * static_cast<float>(flow->width()),
                            _colours)
           : nullptr;
  findOutput("image")->setValue(out ? PhVariant(out) : PhVariant());
}

// ── Flow Stats ────────────────────────────────────────────────────────────

struct PhFlowStatsNode::Impl {
  PhFlowRegion region;
  float threshold = 0.002f;
  float trigger = 0.05f;
  int columns = 0, rows = 0;
  bool moving = false;
};

PhFlowStatsNode::PhFlowStatsNode() : _impl(std::make_unique<Impl>()) {
  setName("Flow Stats");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("flow", "image");
  addOutput("motion", "vec2");
  addOutput("speed", "number");
  addOutput("activity", "number");
  addOutput("direction", "number");
  addOutput("moving", "bool");
  addOutput("grid", "tensor");
  addExecOutput("started");
  addExecOutput("stopped");
}

PhFlowStatsNode::~PhFlowStatsNode() = default;

PH_FLOW_NODE_SETTING(PhFlowStatsNode, float, getRegionX, setRegionX, region.x,
                     "regionX", value = std::clamp(value, 0.0f, 1.0f))
PH_FLOW_NODE_SETTING(PhFlowStatsNode, float, getRegionY, setRegionY, region.y,
                     "regionY", value = std::clamp(value, 0.0f, 1.0f))
PH_FLOW_NODE_SETTING(PhFlowStatsNode, float, getRegionWidth, setRegionWidth,
                     region.width, "regionWidth",
                     value = std::clamp(value, 0.0f, 1.0f))
PH_FLOW_NODE_SETTING(PhFlowStatsNode, float, getRegionHeight, setRegionHeight,
                     region.height, "regionHeight",
                     value = std::clamp(value, 0.0f, 1.0f))
PH_FLOW_NODE_SETTING(PhFlowStatsNode, float, getThreshold, setThreshold,
                     threshold, "threshold", value = std::max(0.0f, value))
PH_FLOW_NODE_SETTING(PhFlowStatsNode, float, getTrigger, setTrigger, trigger,
                     "trigger", value = std::clamp(value, 0.0f, 1.0f))
PH_FLOW_NODE_SETTING(PhFlowStatsNode, int, getColumns, setColumns, columns,
                     "columns", value = std::clamp(value, 0, 256))
PH_FLOW_NODE_SETTING(PhFlowStatsNode, int, getRows, setRows, rows, "rows",
                     value = std::clamp(value, 0, 256))

void PhFlowStatsNode::onStart() {
  PhGraphNode::onStart();
  _impl->moving = false;
}

void PhFlowStatsNode::process() {
  auto flow = findInput("flow")->value().getAs<PhImage>();
  if (!flow || !phIsFlow(*flow))
    return;
  const PhFlowMeasure measure =
      phMeasureFlow(*flow, _impl->region, _impl->threshold);
  findOutput("motion")->setValue(vec2(measure.motion));
  findOutput("speed")->setValue(static_cast<double>(measure.speed));
  findOutput("activity")->setValue(static_cast<double>(measure.activity));
  findOutput("direction")->setValue(static_cast<double>(measure.direction));

  if (_impl->columns > 0 && _impl->rows > 0) {
    const auto cells =
        phMeasureFlowGrid(*flow, _impl->columns, _impl->rows, _impl->threshold);
    std::vector<float> rows;
    rows.reserve(cells.size() * 4);
    for (const PhFlowMeasure &cell : cells) {
      rows.push_back(cell.motion.x());
      rows.push_back(cell.motion.y());
      rows.push_back(cell.speed);
      rows.push_back(cell.activity);
    }
    findOutput("grid")->setValue(PhVariant(PhTensor::fromFloats(
        {static_cast<int64_t>(cells.size()), 4}, rows.data())));
  } else {
    findOutput("grid")->setValue(PhVariant());
  }

  // On at the trigger, off under half of it: a hand held still at the edge
  // does not flicker it.
  const bool was = _impl->moving;
  if (!was && _impl->trigger > 0.0f && measure.activity >= _impl->trigger)
    _impl->moving = true;
  else if (was && measure.activity < _impl->trigger * 0.5f)
    _impl->moving = false;
  findOutput("moving")->setValue(_impl->moving);
  if (_impl->moving && !was)
    trigger("started");
  else if (!_impl->moving && was)
    trigger("stopped");
}

// ── Track Points ──────────────────────────────────────────────────────────

struct PhTrackPointsNode::Impl {
  std::string method;
  PhRef<PhResource> model;
  PhFlowStepOptions options;
  float maxError = 1.0f;
  int minPoints = 0;
  uint64_t seedRevision = 0;
  bool seedPending = true;

  // The job's.
  StepKey jobKey;
  float jobMaxError = 1.0f;
  int jobMinPoints = 0;
  std::vector<PhVector2f> jobSeed;
  bool jobSeedGiven = false;
  std::optional<StepKey> made;
  std::unique_ptr<PhPointTracker> tracker;
  std::shared_ptr<const PhImage> picture;
  const PhImage *lastPicture = nullptr;
  uint64_t lastRevision = 0;
  std::vector<PhTrackedPoint> before;
  std::shared_ptr<PhTensor> rows;
  std::shared_ptr<PhImage> shown;
  int found = 0;
  std::string error;
};

PhTrackPointsNode::PhTrackPointsNode() : _impl(std::make_unique<Impl>()) {
  setName("Track Points");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("image", "image");
  addInput("points", "tensor");
  addExecInput("seed");
  addOutput("points", "tensor");
  addOutput("count", "number");
  addOutput("image", "image");
  addOutput("error", "string");
  addExecOutput("done");
}

PhTrackPointsNode::~PhTrackPointsNode() = default;

std::string PhTrackPointsNode::getMethod() const { return _impl->method; }
void PhTrackPointsNode::setMethod(const std::string &method) {
  if (_impl->method == method)
    return;
  _impl->method = method;
  notifyPropertyChanged("method");
}
PhRef<PhResource> PhTrackPointsNode::getModel() const { return _impl->model; }
void PhTrackPointsNode::setModel(PhRef<PhResource> model) {
  if (_impl->model.shared() == model.shared())
    return;
  _impl->model = std::move(model);
  notifyPropertyChanged("model");
}
bool PhTrackPointsNode::methodNeedsModel() const {
  return needsModel(_impl->method);
}
std::string PhTrackPointsNode::methodChoices() const {
  return PhOpticalFlowResource::methodChoicesOf(true);
}
std::string PhTrackPointsNode::modelChoices() const {
  return PhOpticalFlowResource::modelChoicesOf(_impl->method);
}

PH_FLOW_NODE_SETTING(PhTrackPointsNode, PhFlowQuality, getQuality, setQuality,
                     options.quality, "quality", )
PH_FLOW_NODE_SETTING(PhTrackPointsNode, int, getWindow, setWindow,
                     options.window, "window",
                     value = std::clamp(value, 0, 255))
PH_FLOW_NODE_SETTING(PhTrackPointsNode, int, getLevels, setLevels,
                     options.levels, "levels", value = std::clamp(value, 0, 10))
PH_FLOW_NODE_SETTING(PhTrackPointsNode, float, getMaxError, setMaxError,
                     maxError, "maxError", value = std::max(0.0f, value))
PH_FLOW_NODE_SETTING(PhTrackPointsNode, int, getMinPoints, setMinPoints,
                     minPoints, "minPoints", value = std::max(0, value))
#undef PH_FLOW_NODE_SETTING

bool PhTrackPointsNode::prepareJob() {
  _impl->seedPending |= pulsed(findInput("seed"), _impl->seedRevision);
  auto *input = findInput("image");
  auto picture = input ? input->value().getAs<PhImage>() : nullptr;
  if (!picture)
    return false;
  // Points to seed from, when a seed is due and there are any.
  std::shared_ptr<PhTensor> seed;
  if (_impl->seedPending)
    if (auto points = findInput("points")->value().getAs<PhTensor>();
        points && points->floatData() && points->rank() == 2 &&
        points->dim(1) >= 2)
      seed = std::move(points);
  const uint64_t revision = getPropertyRevision();
  if (picture.get() == _impl->lastPicture && revision == _impl->lastRevision &&
      !seed)
    return false;
  _impl->lastPicture = picture.get();
  _impl->lastRevision = revision;
  _impl->picture = std::move(picture);

  _impl->jobSeedGiven = false;
  if (seed) {
    const float *v = seed->floatData();
    const int64_t n = seed->dim(0), stride = seed->dim(1);
    _impl->jobSeed.clear();
    for (int64_t i = 0; i < n; ++i)
      _impl->jobSeed.emplace_back(v[i * stride], v[i * stride + 1]);
    _impl->jobSeedGiven = true;
    _impl->seedPending = false;
  }
  _impl->jobKey.method = _impl->method;
  if (_impl->jobKey.method.empty())
    if (auto *server = flowServer()) {
      _impl->jobKey.method = server->defaultMethod(PhFlowKind::Points);
      if (_impl->jobKey.method.empty())
        _impl->jobKey.method = server->defaultMethod(PhFlowKind::Dense);
    }
  _impl->jobKey.modelFile =
      PhOpticalFlowResource::modelFileOf(_impl->model.get());
  _impl->jobKey.options = _impl->options;
  _impl->jobMaxError = _impl->maxError;
  _impl->jobMinPoints = _impl->minPoints;
  return true;
}

void PhTrackPointsNode::runJob() {
  _impl->error.clear();
  if (!_impl->made || *_impl->made != _impl->jobKey) {
    _impl->made = _impl->jobKey;
    std::string error;
    std::vector<PhVector2f> keep;
    if (_impl->tracker)
      for (const PhTrackedPoint &p : _impl->tracker->points())
        keep.push_back(p.position);
    _impl->tracker.reset();
    auto *server = flowServer();
    if (_impl->jobKey.method.empty())
      error = "No way of following points needs no model: enable the OpenCV "
              "plugin.";
    else if (server)
      if (auto step = server->createPoints(_impl->jobKey.method,
                                           _impl->jobKey.modelFile,
                                           _impl->jobKey.options, error)) {
        _impl->tracker = std::make_unique<PhPointTracker>(std::move(step));
        // Another way goes on from where the points are.
        if (!keep.empty() && !_impl->jobSeedGiven)
          _impl->tracker->seed(std::move(keep));
      }
    _impl->error = error;
  }
  if (!_impl->tracker) {
    if (_impl->error.empty())
      _impl->error = "No way of following points.";
    _impl->made.reset();
    return;
  }
  _impl->tracker->setMaxError(_impl->jobMaxError);
  if (_impl->jobSeedGiven)
    _impl->tracker->seed(_impl->jobSeed);
  _impl->before = _impl->tracker->points();
  if (!_impl->tracker->track(_impl->picture, _impl->error))
    return;

  const auto &points = _impl->tracker->points();
  _impl->found = _impl->tracker->foundCount();
  std::vector<float> rows;
  rows.reserve(points.size() * 4);
  for (const PhTrackedPoint &p : points) {
    rows.push_back(p.position.x());
    rows.push_back(p.position.y());
    rows.push_back(p.found ? 1.0f : 0.0f);
    rows.push_back(p.error);
  }
  _impl->rows =
      points.empty()
          ? nullptr
          : PhTensor::fromFloats({static_cast<int64_t>(points.size()), 4},
                                 rows.data());

  // The picture with where each found point came from.
  _impl->shown = PhImageOps::convert(*_impl->picture, PhPixelFormat::RGBA8);
  if (_impl->shown) {
    const PhImagePainter paint{_impl->shown->data(), _impl->shown->width(),
                               _impl->shown->height()};
    for (size_t i = 0; i < points.size(); ++i) {
      if (!points[i].found)
        continue;
      const PhVector2f &to = points[i].position;
      if (i < _impl->before.size() && _impl->before[i].found)
        paint.line(_impl->before[i].position.x(), _impl->before[i].position.y(),
                   to.x(), to.y(), 1, {255, 220, 0});
      paint.cross(to.x(), to.y(), 3, {40, 255, 80});
    }
  }
}

void PhTrackPointsNode::publishResult() {
  findOutput("points")->setValue(_impl->rows ? PhVariant(_impl->rows)
                                             : PhVariant());
  findOutput("count")->setValue(static_cast<double>(_impl->found));
  findOutput("image")->setValue(_impl->shown ? PhVariant(_impl->shown)
                                             : PhVariant());
  findOutput("error")->setValue(_impl->error);
  // Too few left: the next picture seeds anew.
  if (_impl->error.empty() && _impl->jobMinPoints > 0 &&
      _impl->found < _impl->jobMinPoints)
    _impl->seedPending = true;
  if (_impl->error.empty())
    trigger("done");
}

void PhTrackPointsNode::onAsyncReset() {
  _impl->lastPicture = nullptr;
  _impl->picture = nullptr;
  _impl->seedPending = true;
  if (auto *seed = findInput("seed"))
    _impl->seedRevision = seed->revision();
}

// ── Registration ──────────────────────────────────────────────────────────

namespace {

constexpr const char *kMethodText =
    "How the flow is found: OpenCV DIS (quick, for live video), OpenCV "
    "Farneback (smoother, slower), ONNX Model (a network such as RAFT). "
    "Default: the first that needs no model.";
constexpr const char *kColoursText =
    "How the flow is drawn: Wheel (the Middlebury colours, still is white) "
    "or Dark (hue the direction, brightness the speed, still is black).";
constexpr const char *kModelText =
    "The network (.onnx) for ONNX Model: two pictures in, the flow out.";

} // namespace

PH_REGISTRATION {
  PhType<PhOpticalFlowNode>("OpticalFlowNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Optical Flow"))
      .method("methodChoices", &PhOpticalFlowNode::methodChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("modelChoices", &PhOpticalFlowNode::modelChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "method", [](const PhOpticalFlowNode &n) { return n.getMethod(); },
          [](PhOpticalFlowNode &n, const std::string &v) { n.setMethod(v); })
      .meta(PhMeta::ProviderKind, "opticalFlow")
      .meta("options_method", "methodChoices")
      .meta(PhMeta::Description, kMethodText)
      .readonly_property("methodNeedsModel",
                         &PhOpticalFlowNode::methodNeedsModel)
      .meta(PhMeta::EditorVisible, false)
      .property("model", &PhOpticalFlowNode::getModel,
                &PhOpticalFlowNode::setModel)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "modelChoices")
      .meta(PhMeta::EditorVisibleWhen, "methodNeedsModel")
      .meta(PhMeta::Description, kModelText)
      .property("modelValues", &PhOpticalFlowNode::getModelValues,
                &PhOpticalFlowNode::setModelValues)
      .meta(PhMeta::EditorVisibleWhen, "methodNeedsModel")
      .meta(PhMeta::Description,
            "How the network wants the pictures' values: Byte (0..255, as "
            "RAFT; Auto), Unit (0..1) or Centered (-1..1).")
      .property("quality", &PhOpticalFlowNode::getQuality,
                &PhOpticalFlowNode::setQuality)
      .meta(PhMeta::Description, "Fast, Balanced or Fine.")
      .property("resolution", &PhOpticalFlowNode::getResolution,
                &PhOpticalFlowNode::setResolution)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The shorter side of the picture the flow is found at, in "
            "pixels; 0 is the picture's own.")
      .property("maxMotion", &PhOpticalFlowNode::getMaxMotion,
                &PhOpticalFlowNode::setMaxMotion)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Description,
            "The motion `image` draws in full colour, in the picture's "
            "widths. 0 is the largest in each.")
      .property("colours", &PhOpticalFlowNode::getColours,
                &PhOpticalFlowNode::setColours)
      .meta(PhMeta::Description, kColoursText);

  PhType<PhFlowColorizeNode>("FlowColorizeNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Flow Colorize"))
      .property("maxMotion", &PhFlowColorizeNode::getMaxMotion,
                &PhFlowColorizeNode::setMaxMotion)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Description,
            "The motion in full colour, in the picture's widths. 0 is the "
            "largest in each.")
      .property("colours", &PhFlowColorizeNode::getColours,
                &PhFlowColorizeNode::setColours)
      .meta(PhMeta::Description, kColoursText);

  PhType<PhFlowStatsNode>("FlowStatsNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Flow Stats"))
      .property("regionX", &PhFlowStatsNode::getRegionX,
                &PhFlowStatsNode::setRegionX)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "Where the region starts, a share of the picture from its left.")
      .property("regionY", &PhFlowStatsNode::getRegionY,
                &PhFlowStatsNode::setRegionY)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "Where the region starts, a share of the picture from its top.")
      .property("regionWidth", &PhFlowStatsNode::getRegionWidth,
                &PhFlowStatsNode::setRegionWidth)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .property("regionHeight", &PhFlowStatsNode::getRegionHeight,
                &PhFlowStatsNode::setRegionHeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .property("threshold", &PhFlowStatsNode::getThreshold,
                &PhFlowStatsNode::setThreshold)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Description,
            "Faster than this a pixel moves, in the picture's widths a "
            "frame (0.002 is a pixel and a bit of 640): what counts as "
            "moving. Below it is the camera's noise.")
      .property("trigger", &PhFlowStatsNode::getTrigger,
                &PhFlowStatsNode::setTrigger)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "The share of the region moving at which `moving` turns on (and "
            "`started` pulses); it turns off under half of it.")
      .property("columns", &PhFlowStatsNode::getColumns,
                &PhFlowStatsNode::setColumns)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The grid's columns: `grid` is a row a cell, from the top left -- "
            "dx, dy, speed, activity. 0 gives no grid.")
      .property("rows", &PhFlowStatsNode::getRows, &PhFlowStatsNode::setRows)
      .meta(PhMeta::Min, 0);

  PhType<PhTrackPointsNode>("TrackPointsNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Track Points"))
      .method("methodChoices", &PhTrackPointsNode::methodChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("modelChoices", &PhTrackPointsNode::modelChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "method", [](const PhTrackPointsNode &n) { return n.getMethod(); },
          [](PhTrackPointsNode &n, const std::string &v) { n.setMethod(v); })
      .meta(PhMeta::ProviderKind, "opticalFlow")
      .meta("options_method", "methodChoices")
      .meta(PhMeta::Description,
            "How the points are followed: OpenCV Lucas-Kanade (each point by "
            "the picture around it), or any way that finds a flow (each "
            "where the flow takes it). Default: the first points way.")
      .readonly_property("methodNeedsModel",
                         &PhTrackPointsNode::methodNeedsModel)
      .meta(PhMeta::EditorVisible, false)
      .property("model", &PhTrackPointsNode::getModel,
                &PhTrackPointsNode::setModel)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "modelChoices")
      .meta(PhMeta::EditorVisibleWhen, "methodNeedsModel")
      .meta(PhMeta::Description, kModelText)
      .property("quality", &PhTrackPointsNode::getQuality,
                &PhTrackPointsNode::setQuality)
      .meta(PhMeta::Description, "Fast, Balanced or Fine.")
      .property("window", &PhTrackPointsNode::getWindow,
                &PhTrackPointsNode::setWindow)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The pixels a side of what each point is matched by; 0 is the "
            "way's own (21). Larger follows faster motion, less finely.")
      .property("levels", &PhTrackPointsNode::getLevels,
                &PhTrackPointsNode::setLevels)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The pyramid's levels; 0 is the way's own. Each doubles how far "
            "a point may move between frames.")
      .property("maxError", &PhTrackPointsNode::getMaxError,
                &PhTrackPointsNode::setMaxError)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "A point followed forward and back that lands further than this "
            "(pixels) from where it started is lost: it was on something "
            "that went behind something else. 0 does not check (half the "
            "time).")
      .property("minPoints", &PhTrackPointsNode::getMinPoints,
                &PhTrackPointsNode::setMinPoints)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "When fewer than this are still found, the next picture is "
            "seeded from `points` anew. 0 seeds only on `seed`.");
}
