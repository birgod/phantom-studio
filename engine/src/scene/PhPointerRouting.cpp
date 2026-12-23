#include "scene/PhPointerRouting.hpp"

#include "PhEngine.hpp"
#include "input/PhInputServer.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"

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

PhPointerAffine PhPointerAffine::after(const PhPointerAffine &first) const {
  const float *a = m, *b = first.m;
  PhPointerAffine out;
  out.m[0] = a[0] * b[0] + a[1] * b[3];
  out.m[1] = a[0] * b[1] + a[1] * b[4];
  out.m[2] = a[0] * b[2] + a[1] * b[5] + a[2];
  out.m[3] = a[3] * b[0] + a[4] * b[3];
  out.m[4] = a[3] * b[1] + a[4] * b[4];
  out.m[5] = a[3] * b[2] + a[4] * b[5] + a[5];
  return out;
}

PhPointerAffine PhPointerPicture::layerToTexture() const {
  // Per axis: across the letterbox, flipped, into the crop.
  const auto axis = [](float at, float span, bool flip, float from, float width,
                       float &scale, float &offset) {
    const float s = span > 0.0f ? 1.0f / span : 1.0f;
    // t = (u - at) s, flipped t' = 1 - t, then from + width t'.
    if (flip) {
      scale = -width * s;
      offset = from + width + width * at * s;
    } else {
      scale = width * s;
      offset = from - width * at * s;
    }
  };
  PhPointerAffine out;
  axis(content.x(), content.width(), flipHorizontal, source.x(), source.width(),
       out.m[0], out.m[2]);
  axis(content.y(), content.height(), flipVertical, source.y(), source.height(),
       out.m[4], out.m[5]);
  out.m[1] = 0.0f;
  out.m[3] = 0.0f;
  return out;
}

bool PhPointerPicture::shows(const PhVector2f &uv) const {
  return uv.x() >= content.x() && uv.x() <= content.x() + content.width() &&
         uv.y() >= content.y() && uv.y() <= content.y() + content.height();
}

PhVector2f PhPointerRoute::pictureUv(float x, float y) const {
  const PhVector2f layer = toLayer.apply(x, y);
  return picture.layerToTexture().apply(layer.x(), layer.y());
}

bool PhPointerRoute::contains(float x, float y) const {
  if (!picture.shows(toLayer.apply(x, y)))
    return false;
  for (const auto &clip : clips)
    if (!clip.picture.shows(clip.toLayer.apply(x, y)))
      return false;
  return true;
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

// --- Router ------------------------------------------------------------------

struct PhPointerRouter::Impl {
  // Where a device's pointer goes: a camera's scene through a composite's
  // canvas, or a scene its editor view is of.
  struct Target {
    std::string sceneId;
    std::string compositeId;
    std::string canvasId;
    std::string cameraId;
    std::string layerId;
    bool operator==(const Target &) const = default;
    bool empty() const { return sceneId.empty(); }
  };
  struct Device {
    Target over;
    Target pressed;
    // The route it was pressed through, if through a canvas: it is read the
    // same way until the release, wherever the pointer goes.
    std::optional<PhPointerRoute> pressedRoute;
    // Where it last was: a wheel turn may not say.
    bool placed = false;
    float x = 0.0f;
    float y = 0.0f;
  };

  bool started = false;
  uint64_t cursor = 0;
  std::unordered_map<uint16_t, Device> devices;

  static void post(const Target &target, PhScenePointer event) {
    auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    auto runtime =
        scenes ? scenes->findRuntimeForSceneId(target.sceneId) : nullptr;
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
    event.layerId = target.layerId;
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
      event.phase = PhScenePointer::Phase::Scroll;
      event.scroll = {record.dx, record.dy};
      break;
    }
    event.pointer = record.device;
    event.button = static_cast<int>(record.button);
    Device &device = devices[record.device];
    const bool held = !device.pressed.empty();
    if (record.hasPosition) {
      device.placed = true;
      device.x = record.x;
      device.y = record.y;
    }
    const bool placed = device.placed;
    const float x = device.x;
    const float y = device.y;

    Target target;
    std::optional<PhPointerRoute> route;
    const auto slash = surface.find('/');
    if (slash != std::string::npos) {
      // An output window: through the composite's canvas to a camera.
      const std::string composite = surface.substr(0, slash);
      const std::string canvas = surface.substr(slash + 1);
      if (held && device.pressed.compositeId == composite &&
          device.pressed.canvasId == canvas)
        route = device.pressedRoute;
      else if (placed)
        route = PhPointerRoutes::resolve(composite, canvas, x, y);
      if (route) {
        target = {route->sceneId, composite, canvas, route->cameraId,
                  route->layerId};
        event.cameraId = route->cameraId;
        event.layerId = route->layerId;
        event.uv = route->pictureUv(x, y);
        event.aspect = route->aspect;
      }
    } else if (!surface.empty() && placed) {
      // An editor view that took the input: its scene, in its pixels.
      target = {surface, {}, {}, {}, {}};
      event.viewPixel = true;
      event.pixel = {x, y};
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
    if (event.phase == PhScenePointer::Phase::Press) {
      if (!held) {
        device.pressed = target;
        device.pressedRoute = route;
      }
    } else if (event.phase == PhScenePointer::Phase::Release) {
      device.pressed = {};
      device.pressedRoute.reset();
    }
    post(target, std::move(event));
  }
};

PhPointerRouter::PhPointerRouter() : _impl(std::make_unique<Impl>()) {}
PhPointerRouter::~PhPointerRouter() = default;

void PhPointerRouter::update() {
  auto *input = PhEngine::instance().findSubsystem<PhInputServer>();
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
