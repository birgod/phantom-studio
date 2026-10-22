#include "PhSensorSourceNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhSensorServer.hpp"
#include <algorithm>
#include <atomic>
#include <mutex>

namespace {

PhVariant imageOf(const PhSensorFrameSet *frames, PhSensorStreamKind kind) {
  const PhSensorFrame *frame = frames ? frames->find(kind) : nullptr;
  if (!frame || !frame->image)
    return {};
  // PhVariant cannot hold a const shared_ptr (it erases the type through
  // void), so the const stops here -- see PhWebCamImageNode.
  return PhVariant(std::const_pointer_cast<PhImage>(frame->image));
}

} // namespace

struct PhSensorSourceNode::Impl {
  // The request, written from the editor and read on the graph thread.
  mutable std::mutex mutex;
  std::string deviceId;
  bool color = true;
  bool depth = true;
  bool infrared = false;
  bool motion = false;
  bool range = false;
  bool align = false;
  int width = 0;
  int height = 0;
  int fps = 0;
  // Set when the request changed under a running graph; process() applies it,
  // so subscriptions only ever change on the graph thread.
  std::atomic<bool> dirty{false};

  PhSensorServer *injected = nullptr;
  PhSensorServer *server = nullptr;
  PhSensorServer::Subscription subscription = 0;
  std::string subscribedId;

  PhSensorServer::FrameSetPtr frames;
  uint64_t lastSequence = 0;

  PhSensorConfig config() const {
    std::lock_guard<std::mutex> lock(mutex);
    PhSensorConfig config;
    auto add = [&](PhSensorStreamKind kind, bool image) {
      PhSensorStreamRequest request;
      request.kind = kind;
      if (image) {
        request.width = width;
        request.height = height;
        request.fps = fps;
      }
      config.streams.push_back(request);
    };
    if (color)
      add(PhSensorStreamKind::Color, true);
    if (depth)
      add(PhSensorStreamKind::Depth, true);
    if (infrared)
      add(PhSensorStreamKind::Infrared, true);
    if (motion) {
      add(PhSensorStreamKind::Accel, false);
      add(PhSensorStreamKind::Gyro, false);
    }
    if (range) {
      add(PhSensorStreamKind::Range, false);
      add(PhSensorStreamKind::Scan, false);
    }
    config.alignDepthToColor = align;
    return config;
  }

  std::string device() const {
    std::lock_guard<std::mutex> lock(mutex);
    return deviceId;
  }

  template <typename T> T get(const T &member) const {
    std::lock_guard<std::mutex> lock(mutex);
    return member;
  }

  // False when nothing changed, so a setter only notifies on a real edit.
  template <typename T> bool assign(T &member, T value) {
    std::lock_guard<std::mutex> lock(mutex);
    if (member == value)
      return false;
    member = value;
    return true;
  }
};

PhSensorSourceNode::PhSensorSourceNode() : _impl(std::make_unique<Impl>()) {
  setName("Sensor Source");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("frames", "sensorFrames");
  addOutput("color", "image");
  addOutput("depth", "image");
  addOutput("infrared", "image");
  addOutput("timestamp", "number");
  addOutput("streaming", "bool");
  addExecOutput("received");
}

PhSensorSourceNode::~PhSensorSourceNode() = default;

const std::string &PhSensorSourceNode::device() const {
  return _impl->deviceId;
}

void PhSensorSourceNode::setDevice(const std::string &deviceId) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->deviceId == deviceId)
      return;
    _impl->deviceId = deviceId;
  }
  requestChanged("device");
}

bool PhSensorSourceNode::color() const { return _impl->get(_impl->color); }
void PhSensorSourceNode::setColor(bool enabled) {
  if (_impl->assign(_impl->color, enabled))
    requestChanged("color");
}

bool PhSensorSourceNode::depth() const { return _impl->get(_impl->depth); }
void PhSensorSourceNode::setDepth(bool enabled) {
  if (_impl->assign(_impl->depth, enabled))
    requestChanged("depth");
}

bool PhSensorSourceNode::infrared() const {
  return _impl->get(_impl->infrared);
}
void PhSensorSourceNode::setInfrared(bool enabled) {
  if (_impl->assign(_impl->infrared, enabled))
    requestChanged("infrared");
}

bool PhSensorSourceNode::motion() const { return _impl->get(_impl->motion); }
void PhSensorSourceNode::setMotion(bool enabled) {
  if (_impl->assign(_impl->motion, enabled))
    requestChanged("motion");
}

bool PhSensorSourceNode::range() const { return _impl->get(_impl->range); }
void PhSensorSourceNode::setRange(bool enabled) {
  if (_impl->assign(_impl->range, enabled))
    requestChanged("range");
}

bool PhSensorSourceNode::alignDepthToColor() const {
  return _impl->get(_impl->align);
}
void PhSensorSourceNode::setAlignDepthToColor(bool align) {
  if (_impl->assign(_impl->align, align))
    requestChanged("alignDepthToColor");
}

int PhSensorSourceNode::width() const { return _impl->get(_impl->width); }
void PhSensorSourceNode::setWidth(int width) {
  if (_impl->assign(_impl->width, std::max(0, width)))
    requestChanged("width");
}

int PhSensorSourceNode::height() const { return _impl->get(_impl->height); }
void PhSensorSourceNode::setHeight(int height) {
  if (_impl->assign(_impl->height, std::max(0, height)))
    requestChanged("height");
}

int PhSensorSourceNode::fps() const { return _impl->get(_impl->fps); }
void PhSensorSourceNode::setFps(int fps) {
  if (_impl->assign(_impl->fps, std::max(0, fps)))
    requestChanged("fps");
}

void PhSensorSourceNode::setSensorServer(PhSensorServer *server) {
  _impl->injected = server;
}

void PhSensorSourceNode::requestChanged(const char *property) {
  _impl->dirty = true;
  notifyPropertyChanged(property);
}

void PhSensorSourceNode::onStart() {
  _impl->dirty = false;
  PhSensorServer *server =
      _impl->injected ? _impl->injected
                      : PhEngine::getInstance().getSubsystem<PhSensorServer>();
  // A node that cannot do its job says so. Silence here is what "I plugged the
  // camera in and nothing happened" looks like from the outside.
  if (!server) {
    PH_LOG_WARN("sensor: '{}' has no sensor server", getName());
    return;
  }
  const std::string deviceId = _impl->device();
  if (deviceId.empty()) {
    PH_LOG_WARN("sensor: '{}' has no device selected", getName());
    return;
  }
  _impl->server = server;
  _impl->subscribedId = deviceId;
  _impl->subscription = server->subscribe(deviceId, _impl->config());
  if (_impl->subscription == 0) {
    PH_LOG_WARN("sensor: '{}' could not open device '{}'", getName(),
                deviceId);
    _impl->server = nullptr;
    _impl->subscribedId.clear();
  }
}

void PhSensorSourceNode::onStop() {
  PhSensorServer *server = _impl->server;
  const PhSensorServer::Subscription subscription = _impl->subscription;
  _impl->server = nullptr;
  _impl->subscription = 0;
  _impl->subscribedId.clear();
  _impl->frames.reset();
  _impl->lastSequence = 0;
  if (server && subscription)
    server->unsubscribe(subscription);
}

void PhSensorSourceNode::process() {
  if (!_impl->dirty.exchange(false)) {
    // Nothing edited.
  } else if (_impl->server && _impl->device() == _impl->subscribedId) {
    // Same device, other streams: reconfigured in place, which restarts the
    // device once rather than closing and reopening it (seconds, on a real
    // camera).
    _impl->server->reconfigure(_impl->subscription, _impl->config());
  } else {
    // Another device, or none open yet. New subscription first, old one
    // after, so a device both name is never closed in between.
    PhSensorServer *previousServer = _impl->server;
    const PhSensorServer::Subscription previous = _impl->subscription;
    _impl->server = nullptr;
    _impl->subscription = 0;
    PhSensorServer *server =
        _impl->injected
            ? _impl->injected
            : PhEngine::getInstance().getSubsystem<PhSensorServer>();
    const std::string deviceId = _impl->device();
    if (server && !deviceId.empty()) {
      _impl->subscription = server->subscribe(deviceId, _impl->config());
      if (_impl->subscription != 0) {
        _impl->server = server;
        if (deviceId != _impl->subscribedId) {
          _impl->frames.reset();
          _impl->lastSequence = 0;
        }
        _impl->subscribedId = deviceId;
      } else {
        PH_LOG_WARN("sensor: '{}' could not open device '{}'", getName(),
                    deviceId);
      }
    }
    if (previousServer && previous)
      previousServer->unsubscribe(previous);
  }

  bool received = false;
  bool streaming = false;
  if (_impl->server) {
    streaming = _impl->server->isStreaming(_impl->subscribedId);
    if (auto latest = _impl->server->latestFrames(_impl->subscribedId);
        latest && latest->sequence != _impl->lastSequence) {
      _impl->frames = std::move(latest);
      _impl->lastSequence = _impl->frames->sequence;
      received = true;
    }
  }

  const PhSensorFrameSet *frames = _impl->frames.get();
  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(frames ? PhVariant(std::const_pointer_cast<
                                         PhSensorFrameSet>(_impl->frames))
                             : PhVariant());
  if (outs.size() > 1)
    outs[1]->setValue(imageOf(frames, PhSensorStreamKind::Color));
  if (outs.size() > 2)
    outs[2]->setValue(imageOf(frames, PhSensorStreamKind::Depth));
  if (outs.size() > 3)
    outs[3]->setValue(imageOf(frames, PhSensorStreamKind::Infrared));
  if (outs.size() > 4)
    outs[4]->setValue(
        frames ? static_cast<double>(frames->hostTimeNs) * 1e-9 : 0.0);
  if (outs.size() > 5)
    outs[5]->setValue(PhVariant(streaming));

  // Fired here rather than from a callback: the pins belong to the graph
  // thread, and this is the step the frames above became visible on.
  if (received)
    trigger("received");
}

PH_REGISTRATION {
  PhType<PhSensorSourceNode>("SensorSourceNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Sensor")
      .property(
          "device", [](const PhSensorSourceNode &n) { return n.device(); },
          [](PhSensorSourceNode &n, const std::string &v) { n.setDevice(v); })
      .meta(PhMeta::Widget, "sensorDevice")
      .property("color", &PhSensorSourceNode::color,
                &PhSensorSourceNode::setColor)
      .property("depth", &PhSensorSourceNode::depth,
                &PhSensorSourceNode::setDepth)
      .property("infrared", &PhSensorSourceNode::infrared,
                &PhSensorSourceNode::setInfrared)
      .property("motion", &PhSensorSourceNode::motion,
                &PhSensorSourceNode::setMotion)
      .property("range", &PhSensorSourceNode::range,
                &PhSensorSourceNode::setRange)
      .property("alignDepthToColor", &PhSensorSourceNode::alignDepthToColor,
                &PhSensorSourceNode::setAlignDepthToColor)
      .property("width", &PhSensorSourceNode::width,
                &PhSensorSourceNode::setWidth)
      .property("height", &PhSensorSourceNode::height,
                &PhSensorSourceNode::setHeight)
      .property("fps", &PhSensorSourceNode::fps, &PhSensorSourceNode::setFps);
}
