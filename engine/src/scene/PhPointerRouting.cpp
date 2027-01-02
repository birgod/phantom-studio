#include "scene/PhPointerRouting.hpp"

#include "PhEngine.hpp"
#include "input/PhInputServer.hpp"
#include "output/PhOutputServer.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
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

bool PhPointerRoute::takesTextAt(const PhVector2f &uv) const {
  return takesText && (textPlaces.empty() ||
                       std::ranges::any_of(textPlaces, [&](const auto &place) {
                         return place.contains(uv);
                       }));
}

PhVector2f PhPointerRoute::canvasPixel(float u, float v) const {
  const float *m = toLayer.m;
  const float det = m[0] * m[4] - m[1] * m[3];
  if (det == 0.0f)
    return {0.0f, 0.0f};
  const float x = u - m[2];
  const float y = v - m[5];
  return {(m[4] * x - m[1] * y) / det, (m[0] * y - m[3] * x) / det};
}

bool PhPointerRoute::contains(float x, float y) const {
  if (!anywhere && !picture.shows(toLayer.apply(x, y)))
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

std::vector<PhPointerRoute> PhPointerRoutes::of(const std::string &sceneId,
                                                const std::string &canvasId) {
  auto &t = table();
  std::lock_guard lock(t.mutex);
  const auto it = t.canvases.find({sceneId, canvasId});
  return it != t.canvases.end() ? it->second : std::vector<PhPointerRoute>{};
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
  std::unordered_map<int, Device> devices; // by the pointer scenes know

  // The text field that has the keyboard.
  struct Typing {
    Target target;
    PhPointerRoute route;
    uint32_t window = 0;
    // Held by the field, and by what is on its way there: gone, the field is.
    std::weak_ptr<PhTextSession> session;
  };
  std::optional<Typing> typing;

  // The number a scene knows the pointer by. Clear of the visitors' of a page,
  // which are just past the devices' 16 bits (PhCanvasPageNode).
  static int pointerOf(const PhPointerRecord &record) {
    return record.device | (static_cast<int>(record.finger) << 20);
  }

  static void post(const Target &target, PhScenePointer event) {
    auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    auto runtime =
        scenes ? scenes->findRuntimeForSceneId(target.sceneId) : nullptr;
    if (!runtime)
      return;
    runtime->postTask(
        [event = std::move(event)](PhScene &scene) { scene.pointer(event); });
  }

  // To the field; one that cannot take it any more -- it is switched off or
  // hidden, its scene has stopped -- has had enough.
  static void postText(const Target &target,
                       std::shared_ptr<PhTextSession> session,
                       std::function<void(PhLayerComponent &)> tell) {
    auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    if (const auto runtime =
            scenes ? scenes->findRuntimeForSceneId(target.sceneId) : nullptr)
      runtime->postTask([layer = target.layerId, session = std::move(session),
                         tell = std::move(tell)](PhScene &scene) {
        auto *node = dynamic_cast<PhLayer *>(scene.findObjectById(layer));
        const bool there = node && node->isShown() &&
                           scene.sceneState() == PhScene::SceneState::Running;
        if (node)
          for (auto *component : node->allComponents()) {
            if (!component || !component->takesText())
              continue;
            if (there && component->isEnabled()) {
              tell(*component);
              return;
            }
            component->endTyping(session);
          }
        session->end();
      });
  }

  void beginTyping(PhInputServer &input, const Target &target,
                   const PhPointerRoute &route, uint32_t window) {
    // It goes on, unless the field has just had enough of it.
    if (typing && typing->target == target && typing->window == window)
      if (const auto session = typing->session.lock();
          session && !session->told().ended)
        return;
    endTyping(input);
    input.startText(window);
    if (input.textWindow() != window)
      return;
    const auto session = std::make_shared<PhTextSession>();
    typing = Typing{target, route, window, session};
    postText(target, session, [session](PhLayerComponent &field) {
      field.beginTyping(session);
    });
  }

  // What was typed is kept.
  void endTyping(PhInputServer &input) {
    if (!typing)
      return;
    if (const auto session = typing->session.lock())
      postText(typing->target, session, [session](PhLayerComponent &field) {
        field.endTyping(session);
      });
    typing.reset();
    input.stopText();
  }

  void updateTyping(PhInputServer &input) {
    auto typed = input.takeText();
    if (!typing)
      return;
    const auto session = typing->session.lock();
    for (PhTextInput &each : typed) {
      if (!session)
        break;
      postText(typing->target, session,
               [each = std::move(each)](PhLayerComponent &field) {
                 field.onTextInput(each);
               });
    }
    if (session)
      if (const std::string copied = session->takeCopied(); !copied.empty())
        input.setClipboardText(copied);
    // The field has had enough, or is gone; or the window lost the keyboard.
    if (!session || session->told().ended ||
        input.textWindow() != typing->window) {
      endTyping(input);
      return;
    }
    const PhRectf caret = session->told().caret;
    const PhPointerRoute &route = typing->route;
    const auto *outputs = PhEngine::instance().findSubsystem<PhOutputServer>();
    const auto onWindow = [&](float u, float v) {
      const PhVector2f at = route.canvasPixel(u, v);
      return outputs ? outputs->locateCanvasPoint(
                           typing->window, typing->target.compositeId,
                           typing->target.canvasId, at.x(), at.y())
                     : std::nullopt;
    };
    const auto from = onWindow(caret.x(), caret.y());
    const auto to =
        onWindow(caret.x() + caret.width(), caret.y() + caret.height());
    if (from && to)
      input.setTextArea(
          std::min(from->x(), to->x()), std::min(from->y(), to->y()),
          std::abs(to->x() - from->x()), std::abs(to->y() - from->y()));
  }

  static void cancel(const Target &target, int pointer) {
    if (target.empty())
      return;
    PhScenePointer event;
    event.phase = PhScenePointer::Phase::Cancel;
    event.pointer = pointer;
    event.cameraId = target.cameraId;
    event.layerId = target.layerId;
    post(target, std::move(event));
  }

  void route(PhInputServer &input, const PhPointerRecord &record,
             const std::string &surface) {
    PhScenePointer event;
    switch (record.kind) {
    case PhPointerRecord::Kind::Move:
      event.phase = PhScenePointer::Phase::Move;
      break;
    case PhPointerRecord::Kind::Press:
      event.phase = PhScenePointer::Phase::Press;
      break;
    case PhPointerRecord::Kind::Release:
      event.phase = record.canceled ? PhScenePointer::Phase::Cancel
                                    : PhScenePointer::Phase::Release;
      break;
    case PhPointerRecord::Kind::Wheel:
      event.phase = PhScenePointer::Phase::Scroll;
      event.scroll = {record.dx, record.dy};
      break;
    }
    const int pointer = pointerOf(record);
    event.pointer = pointer;
    event.button = static_cast<int>(record.button);
    Device &device = devices[pointer];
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
      cancel(device.over, pointer);
      device.over = target;
    }
    if (event.phase == PhScenePointer::Phase::Press && record.window != 0) {
      if (route && event.button == 0 && route->takesTextAt(event.uv))
        beginTyping(input, target, *route, record.window);
      else if (target.empty())
        endTyping(input);
    }
    const bool lifted =
        record.finger != 0 && record.kind == PhPointerRecord::Kind::Release;
    if (target.empty()) {
      if (lifted)
        devices.erase(pointer);
      return;
    }
    if (event.phase == PhScenePointer::Phase::Press) {
      if (!held) {
        device.pressed = target;
        device.pressedRoute = route;
      }
    } else if (record.kind == PhPointerRecord::Kind::Release) {
      device.pressed = {};
      device.pressedRoute.reset();
    }
    const bool canceled = event.phase == PhScenePointer::Phase::Cancel;
    post(target, std::move(event));
    // It is over nothing any more.
    if (lifted) {
      if (!canceled)
        cancel(target, pointer);
      devices.erase(pointer);
    }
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
  // Before a press takes the keyboard away from what it was typed into.
  _impl->updateTyping(*input);
  const auto records = input->pointerRecordsSince(_impl->cursor);
  const uint8_t view = phInputScopeBit(PhInputScope::View);
  for (const auto &record : records) {
    _impl->cursor = std::max(_impl->cursor, record.sequence);
    if (!(record.scopes & view))
      continue;
    _impl->route(*input, record, input->getInputSurfaceName(record.surface));
  }
}
