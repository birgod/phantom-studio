#include "PhPointerRouting.hpp"
#include "PhEngine.hpp"
#include "PhInputServer.hpp"
#include "PhScene.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"
#include <algorithm>
#include <map>
#include <mutex>
#include <unordered_map>

namespace {

struct RouteTable {
  std::mutex mutex;
  // (scene, canvas) -> routes, topmost first.
  std::map<std::pair<std::string, std::string>, std::vector<PhPointerRoute>>
      canvases;
};

// Never destroyed: a runtime forgets its routes from its destructor, which
// can come after statics are torn down at exit (as PhCameraFeed's).
RouteTable &table() {
  static RouteTable *instance = new RouteTable;
  return *instance;
}

} // namespace

PhVector2f PhPointerRoute::pictureUv(float x, float y) const {
  const float u = m[0] * x + m[1] * y + m[2];
  const float v = m[3] * x + m[4] * y + m[5];
  const float w = content.width() > 0.0f ? content.width() : 1.0f;
  const float h = content.height() > 0.0f ? content.height() : 1.0f;
  return {(u - content.x()) / w, (v - content.y()) / h};
}

bool PhPointerRoute::contains(float x, float y) const {
  const PhVector2f uv = pictureUv(x, y);
  return uv.x() >= 0.0f && uv.x() <= 1.0f && uv.y() >= 0.0f && uv.y() <= 1.0f;
}

void PhPointerRoutes::publish(const std::string &sceneId,
                              const std::string &canvasId,
                              std::vector<PhPointerRoute> routes) {
  auto &t = table();
  std::lock_guard lock(t.mutex);
  if (routes.empty())
    t.canvases.erase({sceneId, canvasId});
  else
    t.canvases[{sceneId, canvasId}] = std::move(routes);
}

void PhPointerRoutes::forgetScene(const std::string &sceneId) {
  auto &t = table();
  std::lock_guard lock(t.mutex);
  std::erase_if(t.canvases, [&](const auto &entry) {
    return entry.first.first == sceneId;
  });
}

std::optional<PhPointerRoute>
PhPointerRoutes::resolve(const std::string &sceneId,
                         const std::string &canvasId, float x, float y) {
  auto &t = table();
  std::lock_guard lock(t.mutex);
  const auto it = t.canvases.find({sceneId, canvasId});
  if (it == t.canvases.end())
    return std::nullopt;
  for (const auto &route : it->second)
    if (route.contains(x, y))
      return route;
  return std::nullopt;
}

std::optional<PhPointerRoute>
PhPointerRoutes::routeTo(const std::string &sceneId,
                         const std::string &canvasId,
                         const std::string &cameraId) {
  auto &t = table();
  std::lock_guard lock(t.mutex);
  const auto it = t.canvases.find({sceneId, canvasId});
  if (it == t.canvases.end())
    return std::nullopt;
  for (const auto &route : it->second)
    if (route.cameraId == cameraId)
      return route;
  return std::nullopt;
}

// --- Router ------------------------------------------------------------------

struct PhPointerRouter::Impl {
  // Where a device's pointer goes: a camera's scene through a composite's
  // canvas, or a scene its editor view is of.
  struct Target {
    std::string sceneId;
    std::string compositeId;
    std::string canvasId;
    std::string cameraId;
    bool operator==(const Target &) const = default;
    bool empty() const { return sceneId.empty(); }
  };
  struct Device {
    Target over;
    Target pressed;
  };

  bool started = false;
  uint64_t cursor = 0;
  std::unordered_map<uint16_t, Device> devices;

  static void post(const Target &target, PhScenePointer event) {
    auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
    auto runtime =
        scenes ? scenes->getRuntimeForSceneId(target.sceneId) : nullptr;
    if (!runtime)
      return;
    runtime->postTask(
        [event = std::move(event)](PhScene &scene) { scene.pointer(event); });
  }

  static void cancel(const Target &target, uint16_t device) {
    if (target.empty())
      return;
    PhScenePointer event;
    event.phase = PhScenePointer::Phase::Cancel;
    event.pointer = device;
    event.cameraId = target.cameraId;
    post(target, std::move(event));
  }

  void route(const PhPointerRecord &record, const std::string &surface) {
    PhScenePointer event;
    switch (record.kind) {
    case PhPointerRecord::Kind::Move:
      event.phase = PhScenePointer::Phase::Move;
      break;
    case PhPointerRecord::Kind::Press:
      event.phase = PhScenePointer::Phase::Press;
      break;
    case PhPointerRecord::Kind::Release:
      event.phase = PhScenePointer::Phase::Release;
      break;
    case PhPointerRecord::Kind::Wheel:
      return;
    }
    event.pointer = record.device;
    event.button = static_cast<int>(record.button);
    Device &device = devices[record.device];
    const bool held = !device.pressed.empty();

    Target target;
    const auto slash = surface.find('/');
    if (slash != std::string::npos) {
      // An output window: through the composite's canvas to a camera.
      const std::string composite = surface.substr(0, slash);
      const std::string canvas = surface.substr(slash + 1);
      std::optional<PhPointerRoute> route;
      if (held && device.pressed.compositeId == composite &&
          device.pressed.canvasId == canvas)
        route = PhPointerRoutes::routeTo(composite, canvas,
                                         device.pressed.cameraId);
      else if (record.hasPosition)
        route = PhPointerRoutes::resolve(composite, canvas, record.x, record.y);
      if (route) {
        target = {route->sceneId, composite, canvas, route->cameraId};
        event.cameraId = route->cameraId;
        event.uv = route->pictureUv(record.x, record.y);
        event.aspect = route->aspect;
      }
    } else if (!surface.empty() && record.hasPosition) {
      // An editor view that took the input: its scene, in its pixels.
      target = {surface, {}, {}, {}};
      event.viewPixel = true;
      event.pixel = {record.x, record.y};
    }

    // A held pointer belongs to what it pressed.
    if (held && !(target == device.pressed))
      target = device.pressed;
    if (!(target == device.over) && !held) {
      cancel(device.over, record.device);
      device.over = target;
    }
    if (target.empty())
      return;
    if (event.phase == PhScenePointer::Phase::Press)
      device.pressed = target;
    else if (event.phase == PhScenePointer::Phase::Release)
      device.pressed = {};
    post(target, std::move(event));
  }
};

PhPointerRouter::PhPointerRouter() : _impl(std::make_unique<Impl>()) {}
PhPointerRouter::~PhPointerRouter() = default;

void PhPointerRouter::update() {
  auto *input = PhEngine::getInstance().getSubsystem<PhInputServer>();
  if (!input)
    return;
  // What happened before the router was there is not replayed.
  if (!_impl->started) {
    _impl->started = true;
    _impl->cursor = input->pointerCursor();
    return;
  }
  const auto records = input->pointerRecordsSince(_impl->cursor);
  const uint8_t view = phInputScopeBit(PhInputScope::View);
  for (const auto &record : records) {
    _impl->cursor = std::max(_impl->cursor, record.sequence);
    if (!(record.scopes & view))
      continue;
    _impl->route(record, input->getInputSurfaceName(record.surface));
  }
}
