#include "PhOpticalFlowResource.hpp"
#include "PhAiModelResource.hpp"
#include "PhAssetServer.hpp"
#include "PhEngine.hpp"
#include "PhFrameStamp.hpp"
#include "PhImage.hpp"
#include "PhLog.hpp"
#include "PhMediaPlayback.hpp"
#include "PhModelResource.hpp"
#include "PhOpticalFlow.hpp"
#include "PhOpticalFlowServer.hpp"
#include "PhReflection.hpp"
#include "PhSensors.hpp"
#include "PhThread.hpp"
#include "PhVideoFrame.hpp"
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <thread>

namespace {

// What a step is made of: another of these is another step.
struct StepKey {
  std::string method;
  std::string modelFile;
  PhFlowStepOptions options;
  bool operator==(const StepKey &) const = default;
};

} // namespace

struct PhOpticalFlowResource::Impl {
  PhOpticalFlowResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> picture =
      std::make_shared<PhCameraSensor>("Picture");
  std::shared_ptr<PhCameraSensor> flow =
      std::make_shared<PhCameraSensor>("Flow");

  mutable std::mutex mutex;
  PhMediaPlayback playback;
  std::string method;
  PhRef<PhResource> model;
  PhFlowStepOptions options;
  int resolution = 240;
  float maxMotion = 0.02f;
  PhFlowColours colours = PhFlowColours::Wheel;

  std::jthread worker;
  std::atomic<float> rate{0.0f};

  mutable std::mutex statusMutex;
  std::string status = "Not in use.";
  void report(std::string text) {
    std::lock_guard lock(statusMutex);
    status = std::move(text);
  }

  void start() {
    stop();
    worker = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  void stop() {
    if (worker.joinable()) {
      worker.request_stop();
      worker.join();
    }
    rate = 0.0f;
    owner->setStreaming(false);
  }

  void run(std::stop_token stop);
};

void PhOpticalFlowResource::Impl::run(std::stop_token stop) {
  PhThread::setCurrentThreadName("Optical Flow");
  PhThread::setCurrentThreadPriority(PhThread::Priority::Low);

  // The step is made here and lives here: it is a plugin's object, and goes
  // with this thread.
  std::unique_ptr<PhFlowSequence> sequence;
  std::optional<StepKey> made;
  std::string makeError;
  std::string methodName;
  int lastResolution = -1;
  const PhResource *lastSource = nullptr;
  uint64_t seen = 0;
  int64_t windowStart = PhFrameStamp::now();
  int found = 0;
  bool streaming = false;

  while (!stop.stop_requested()) {
    PhVideoFrame frame;
    uint64_t count = 0;
    const PhResource *from = nullptr;
    StepKey key;
    int frameResolution = 0;
    float frameMaxMotion = 0.0f;
    PhFlowColours frameColours = PhFlowColours::Wheel;
    {
      std::lock_guard lock(mutex);
      from = playback.getSource().get();
      if (from) {
        frame = playback.acquire();
        count = playback.frameCount();
      }
      key.method = method;
      key.modelFile = modelFileOf(model.get());
      key.options = options;
      frameResolution = resolution;
      frameMaxMotion = maxMotion;
      frameColours = colours;
    }
    const auto idle = [&](std::string why) {
      report(std::move(why));
      if (streaming) {
        streaming = false;
        owner->setStreaming(false);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    };
    if (!from) {
      idle("Choose a source: a camera (a webcam, a depth camera's Color), a "
           "movie, a stream or a capture card.");
      continue;
    }

    auto *server = PhEngine::getInstance().getSubsystem<PhOpticalFlowServer>();
    if (key.method.empty() && server)
      key.method = server->defaultMethod(PhFlowKind::Dense);
    if (!made || *made != key) {
      made = key;
      sequence.reset();
      makeError.clear();
      methodName = key.method;
      if (!server)
        makeError = "There is no optical flow server.";
      else if (key.method.empty())
        makeError = "No way of finding optical flow needs no model: enable "
                    "the OpenCV plugin, or choose ONNX Model and a model.";
      else if (auto step = server->createDense(key.method, key.modelFile,
                                               key.options, makeError))
        sequence = std::make_unique<PhFlowSequence>(std::move(step));
    }
    if (!sequence) {
      idle(makeError);
      continue;
    }
    if (from != lastSource || frameResolution != lastResolution) {
      sequence->reset();
      lastSource = from;
      lastResolution = frameResolution;
      seen = 0;
    }
    if (count == seen || !frame.image) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      continue;
    }
    seen = count;

    const int64_t start = PhFrameStamp::now();
    std::shared_ptr<PhImage> result;
    std::string error;
    if (!sequence->push(frame.image, frameResolution, result, error)) {
      if (!error.empty())
        idle(error);
      continue;
    }
    PhCameraFrame flowFrame;
    flowFrame.stamp.hostTimeNs = frame.captureTimeNs;
    flowFrame.image = result;
    PhCameraFrame shown;
    shown.stamp = flowFrame.stamp;
    shown.image = phColorizeFlow(
        *result, frameMaxMotion * static_cast<float>(result->width()),
        frameColours);
    flow->publish(std::move(flowFrame));
    picture->publish(std::move(shown));

    const int64_t now = PhFrameStamp::now();
    ++found;
    if (now - windowStart >= 1'000'000'000) {
      rate = static_cast<float>(found) * 1e9f /
             static_cast<float>(now - windowStart);
      found = 0;
      windowStart = now;
    }
    if (!streaming) {
      streaming = true;
      owner->setStreaming(true);
    }
    report(std::format("{} at {}x{} ({:.0f} flows a second; {:.0f} ms a "
                       "frame, the way {:.0f}).",
                       methodName, result->width(), result->height(),
                       rate.load(), static_cast<float>(now - start) * 1e-6f,
                       sequence->milliseconds()));
  }
}

PhOpticalFlowResource::PhOpticalFlowResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  _impl->playback.setLoop(true);
  _impl->playback.setAutoPlay(true);
  _impl->playback.setMute(true);
  setSensors({_impl->picture, _impl->flow});
}

// The step is a plugin's object: it goes with the worker, before the asset
// server -- and so before any plugin -- is done.
PhOpticalFlowResource::~PhOpticalFlowResource() { _impl->stop(); }

PhRef<PhResource> PhOpticalFlowResource::getSource() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->playback.getSource();
}
void PhOpticalFlowResource::setSource(PhRef<PhResource> source) {
  // Its own picture would hold itself enabled, and is not a picture of
  // anything that moves.
  if (source.get() == this) {
    PH_LOG_WARN("Optical Flow: '{}' cannot follow its own picture", getName());
    return;
  }
  bool changed;
  {
    std::lock_guard lock(_impl->mutex);
    changed = _impl->playback.setSource(std::move(source));
  }
  if (changed)
    notifyPropertyChanged("source");
}

std::string PhOpticalFlowResource::getSensor() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->playback.sensor();
}
void PhOpticalFlowResource::setSensor(const std::string &name) {
  bool changed;
  {
    std::lock_guard lock(_impl->mutex);
    changed = _impl->playback.setSensor(name);
  }
  if (changed)
    notifyPropertyChanged("sensor");
}
bool PhOpticalFlowResource::hasDeviceSource() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->playback.isDeviceSource();
}
std::string PhOpticalFlowResource::sourceChoices() const {
  std::string choices;
  const std::string all = PhMediaPlayback::sourceChoices();
  const std::string own = getId() + '\t';
  size_t start = 0;
  while (start < all.size()) {
    size_t end = all.find('\n', start);
    if (end == std::string::npos)
      end = all.size();
    const std::string line = all.substr(start, end - start);
    if (!line.starts_with(own))
      choices += (choices.empty() ? "" : "\n") + line;
    start = end + 1;
  }
  return choices;
}
std::string PhOpticalFlowResource::sensorChoices() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->playback.sensorChoices();
}

std::string PhOpticalFlowResource::getMethod() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->method;
}
void PhOpticalFlowResource::setMethod(const std::string &method) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->method == method)
      return;
    _impl->method = method;
  }
  notifyPropertyChanged("method");
}
PhRef<PhResource> PhOpticalFlowResource::getModel() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->model;
}
void PhOpticalFlowResource::setModel(PhRef<PhResource> model) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->model.shared() == model.shared())
      return;
    _impl->model = std::move(model);
  }
  notifyPropertyChanged("model");
}
bool PhOpticalFlowResource::methodNeedsModel() const {
  auto *server = PhEngine::getInstance().getSubsystem<PhOpticalFlowServer>();
  const auto found = server ? server->findMethod(getMethod()) : std::nullopt;
  return found && found->needsModel;
}
std::string PhOpticalFlowResource::methodChoices() const {
  return methodChoicesOf(false);
}
std::string PhOpticalFlowResource::modelChoices() const {
  return modelChoicesOf(getMethod());
}

#define PH_FLOW_SETTING(Type, Getter, Setter, member, name, ...)               \
  Type PhOpticalFlowResource::Getter() const {                                 \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhOpticalFlowResource::Setter(Type value) {                             \
    __VA_ARGS__;                                                               \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->member == value)                                              \
        return;                                                                \
      _impl->member = value;                                                   \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }
PH_FLOW_SETTING(PhFlowQuality, getQuality, setQuality, options.quality,
                "quality", )
PH_FLOW_SETTING(PhFlowModelValues, getModelValues, setModelValues,
                options.modelValues, "modelValues", )
PH_FLOW_SETTING(int, getResolution, setResolution, resolution, "resolution",
                value = std::max(0, value))
PH_FLOW_SETTING(float, getMaxMotion, setMaxMotion, maxMotion, "maxMotion",
                value = std::max(0.0f, value))
PH_FLOW_SETTING(PhFlowColours, getColours, setColours, colours, "colours", )
#undef PH_FLOW_SETTING

std::string PhOpticalFlowResource::getStatus() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->status;
}
float PhOpticalFlowResource::getRate() const { return _impl->rate; }

std::string PhOpticalFlowResource::methodChoicesOf(bool points) {
  auto *server = PhEngine::getInstance().getSubsystem<PhOpticalFlowServer>();
  const auto methods =
      server ? server->getMethods() : std::vector<PhFlowMethod>{};
  std::string fallback;
  if (server) {
    if (points)
      fallback = server->defaultMethod(PhFlowKind::Points);
    if (fallback.empty())
      fallback = server->defaultMethod(PhFlowKind::Dense);
  }
  std::string choices =
      "\tDefault" + (fallback.empty() ? std::string() : " (" + fallback + ")");
  for (const PhFlowMethod &method : methods)
    if (points || method.kind == PhFlowKind::Dense)
      choices += "\n" + method.name + "\t" + method.name;
  return choices;
}

std::string PhOpticalFlowResource::modelChoicesOf(const std::string &method) {
  auto *server = PhEngine::getInstance().getSubsystem<PhOpticalFlowServer>();
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  const auto found = server ? server->findMethod(method) : std::nullopt;
  std::string choices = "\tNone";
  if (!assets || !found || found->modelType.empty())
    return choices;
  for (const std::string &path : assets->assetPathsOfType(found->modelType))
    if (const PhAsset *asset = assets->getByPath(path))
      choices +=
          "\n" + asset->id + "\t" + std::filesystem::path(path).stem().string();
  return choices;
}

std::string PhOpticalFlowResource::modelFileOf(const PhResource *model) {
  if (const auto *file = dynamic_cast<const PhAiModelResource *>(model))
    return file->filePath();
  if (const auto *network = dynamic_cast<const PhModelResource *>(model))
    return network->path();
  return {};
}

void PhOpticalFlowResource::onEnable() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->playback.setActive(true);
  }
  _impl->start();
}

void PhOpticalFlowResource::onDisable() {
  _impl->stop();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->playback.setActive(false);
  }
  _impl->report("Not in use.");
}

PH_REGISTRATION {
  PhType<PhOpticalFlowResource>("OpticalFlowResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcessorResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "arrows-move")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Optical Flow"))
      .method("sourceChoices", &PhOpticalFlowResource::sourceChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("sensorChoices", &PhOpticalFlowResource::sensorChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("methodChoices", &PhOpticalFlowResource::methodChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("modelChoices", &PhOpticalFlowResource::modelChoices)
      .meta(PhMeta::ReadOnly, true)
      .property("source", &PhOpticalFlowResource::getSource,
                &PhOpticalFlowResource::setSource)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "sourceChoices")
      .meta(PhMeta::Description,
            "What moves: a device with a picture (a webcam, a depth camera's "
            "Color), a movie (played looped and silent), a stream or a "
            "capture card.")
      .readonly_property("hasDeviceSource",
                         &PhOpticalFlowResource::hasDeviceSource)
      .meta(PhMeta::EditorVisible, false)
      .property(
          "sensor",
          [](const PhOpticalFlowResource &r) { return r.getSensor(); },
          [](PhOpticalFlowResource &r, const std::string &v) {
            r.setSensor(v);
          })
      .meta("options_method", "sensorChoices")
      .meta(PhMeta::EditorVisibleWhen, "hasDeviceSource")
      .meta(PhMeta::Description,
            "Which of the device's sensors. Empty is the first with a "
            "picture.")
      .property(
          "method",
          [](const PhOpticalFlowResource &r) { return r.getMethod(); },
          [](PhOpticalFlowResource &r, const std::string &v) {
            r.setMethod(v);
          })
      .meta("options_method", "methodChoices")
      .meta(PhMeta::Description,
            "How the flow is found: OpenCV DIS (quick, for live video), OpenCV "
            "Farneback (smoother, slower), ONNX Model (a network such as "
            "RAFT: the finest, a GPU's work). Default: the first that needs "
            "no model.")
      .readonly_property("methodNeedsModel",
                         &PhOpticalFlowResource::methodNeedsModel)
      .meta(PhMeta::EditorVisible, false)
      .property("model", &PhOpticalFlowResource::getModel,
                &PhOpticalFlowResource::setModel)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "modelChoices")
      .meta(PhMeta::EditorVisibleWhen, "methodNeedsModel")
      .meta(PhMeta::Description,
            "The network (.onnx) for ONNX Model: two pictures in, the flow "
            "out.")
      .property("modelValues", &PhOpticalFlowResource::getModelValues,
                &PhOpticalFlowResource::setModelValues)
      .meta(PhMeta::EditorVisibleWhen, "methodNeedsModel")
      .meta(PhMeta::Description,
            "How the network wants the pictures' values: Byte (0..255, as "
            "RAFT; Auto), Unit (0..1) or Centered (-1..1).")
      .property("quality", &PhOpticalFlowResource::getQuality,
                &PhOpticalFlowResource::setQuality)
      .meta(PhMeta::Description,
            "How much each frame is worth: Fast, Balanced or Fine (a way "
            "that has no choice ignores it).")
      .property("resolution", &PhOpticalFlowResource::getResolution,
                &PhOpticalFlowResource::setResolution)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The shorter side of the picture the flow is found at, in "
            "pixels: less is quicker and coarser. 0 is the picture's own.")
      .property("maxMotion", &PhOpticalFlowResource::getMaxMotion,
                &PhOpticalFlowResource::setMaxMotion)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Description,
            "The motion Picture draws in full colour, in the picture's "
            "widths a frame. 0 is the largest in each frame.")
      .property("colours", &PhOpticalFlowResource::getColours,
                &PhOpticalFlowResource::setColours)
      .meta(PhMeta::Description,
            "How Picture draws the flow: Wheel (the Middlebury colours, "
            "still is white) or Dark (hue the direction, brightness the "
            "speed, still is black -- nothing where nothing moves, as on a "
            "projector).")
      .readonly_property("status", &PhOpticalFlowResource::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("rate", &PhOpticalFlowResource::getRate)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Flows found per second.");
}
