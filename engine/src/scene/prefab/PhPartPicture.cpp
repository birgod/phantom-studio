#include "PhEngine.hpp"
#include "core/PhImage.hpp"
#include "core/PhObjectLeases.hpp"
#include "gpu/PhGpuServer.hpp"
#include "math/PhRect.hpp"
#include "os/PhFilePath.hpp"
#include "resource/PhResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/PhScene3dPreview.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhPartHolder.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerRenderTarget.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/PhSceneCompositeArchive.hpp"
#include "scene/composite/PhSceneCompositeRenderer.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/prefab/PhPartLibrary.hpp"
#include "scene/prefab/PhPrefabUse.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <set>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr float kMostPixels = 4096.0f;
constexpr std::chrono::seconds kLoadWait(3);
constexpr int kFrames = 2;
constexpr float kFilled = 0.95f; // of the picture

// Holds all that some nodes show, loaded: a picture has no second frame for a
// font or a texture that comes later.
class Shown {
public:
  explicit Shown(PhSceneNode &node) { add(node); }

private:
  void add(PhSceneNode &node) {
    for (PhComponent *component : node.nodeComponents()) {
      if (PhPrefabUse *use = PhPrefabUse::of(*component))
        use->prepare();
      if (auto *part = dynamic_cast<PhPartHolder *>(component))
        part->preparePart();
      hold(*component);
    }
    for (PhSceneNode *child : node.childNodes())
      add(*child);
  }
  void hold(PhObject &user) {
    auto leases = std::make_unique<PhObjectLeases>(user);
    leases->setActive(true);
    for (const auto &used : leases->leased())
      if (auto *resource = dynamic_cast<PhResource *>(used.get());
          resource && _seen.insert(resource).second) {
        resource->waitLoaded(left());
        // Its picture goes to the GPU on another thread.
        if (auto *texture = dynamic_cast<PhTextureResource *>(resource))
          while (!texture->gpuTexture() && left().count() > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        hold(*resource); // a material's textures
      }
    _all.push_back(std::move(leases));
  }

  // For all of it together: a camera may never have a picture.
  std::chrono::milliseconds left() const {
    return std::max(std::chrono::duration_cast<std::chrono::milliseconds>(
                        _until - std::chrono::steady_clock::now()),
                    std::chrono::milliseconds(0));
  }

  std::chrono::steady_clock::time_point _until =
      std::chrono::steady_clock::now() + kLoadWait;
  std::set<PhResource *> _seen;
  std::vector<std::unique_ptr<PhObjectLeases>> _all;
};

// The part of the picture there is something in; empty for none.
PhRectf covered(const PhImage &image) {
  int left = image.width(), top = image.height(), right = -1, bottom = -1;
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x)
      if (image.getPixel(x, y).a > 0.0f) {
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
  if (right < left)
    return {};
  return PhRectf(static_cast<float>(left), static_cast<float>(top),
                 static_cast<float>(right - left + 1),
                 static_cast<float>(bottom - top + 1));
}

const PhImage *drawFrames(PhSceneComposite &scene, const PhLayer &canvas,
                          PhSceneCompositeRenderer &renderer, int size) {
  const float extent = std::max({canvas.size().x(), canvas.size().y(), 1.0f});
  scene.setViewportSize(size, size);
  scene.setViewZoom(static_cast<float>(size) / extent * kFilled);
  scene.setViewOffset(0.0f, 0.0f);
  std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
  renderer.setSize(size, size);
  renderer.setClearColor(PhColor::Transparent);
  // What the first frames hand to the GPU is seen in those after them.
  for (int frame = 0; frame < kFrames; ++frame) {
    scene.beginRenderEpoch();
    scene.advanceContent(0.0);
    if (!renderer.render(scene))
      return nullptr;
  }
  const PhImage *drawn = renderer.image();
  return drawn && drawn->isValid() ? drawn : nullptr;
}

} // namespace

std::shared_ptr<PhImage> phDrawPrefab(const std::string &path, int size) {
  const std::string file = PhFilePath::resolveString(path);
  const auto held =
      PhArchiveFile::read(file, PhSceneNodeArchive::fileFormat(file));
  if (!held)
    return nullptr;
  // Nothing is drawn, and no texture ever comes, without a GPU.
  const auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gpu || !gpu->device())
    return nullptr;
  if (held->value("__type", "") != "Layer") {
    auto nodes = PhScene3dArchive::instantiatePrefab(file);
    if (!nodes)
      return nullptr;
    const Shown shown(*nodes);
    PhScene3dPreview preview;
    return preview.openNodes(std::move(nodes)) ? preview.render(size) : nullptr;
  }
  auto made = PhSceneCompositeArchive::instantiatePrefab(file);
  if (!made)
    return nullptr;

  const Shown shown(*made);
  // As one that is used, with what its expressions come to.
  PhPrefabUse::mark(*made, true);

  PhSceneComposite scene;
  scene.load();
  PhSceneCompositeRenderer renderer;
  PhLayer *canvas = made->getComponent<PhCanvasLayerComponent>()
                        ? scene.rootLayer()->addChild(std::move(made))
                        : nullptr;
  if (!canvas) {
    canvas = scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    auto component = std::make_shared<PhCanvasLayerComponent>();
    component->setBackgroundColor(PhColor::Transparent);
    canvas->addComponent(component);
    PhLayer *layer = canvas->addChild(std::move(made));
    layer->setPosition({0.0f, 0.0f});
    // A text is as large as what it says, once that is laid out.
    {
      std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
      scene.advanceContent(0.0);
    }
    std::vector<PhLayer *> drawn;
    phCollectDrawLayers(canvas, drawn);
    PhRectf all;
    for (const PhLayer *each : drawn)
      if (const PhRectf own = each->shownBounds(); !own.isEmpty())
        all = all.isEmpty() ? own : all.merged(own);
    if (all.isEmpty())
      return nullptr;
    const auto show = [&](const PhRectf &part) {
      canvas->setSize({std::min(std::ceil(part.width()), kMostPixels),
                       std::min(std::ceil(part.height()), kMostPixels)});
      canvas->setPosition({0.0f, 0.0f});
      const PhVector2f at = layer->position();
      layer->setPosition({at.x() - (part.x() + part.width() * 0.5f),
                          at.y() - (part.y() + part.height() * 0.5f)});
    };
    show(all);
    // Many a layer only holds others, and is larger than they are: what is seen
    // is what the picture is of.
    const PhImage *whole = drawFrames(scene, *canvas, renderer, size);
    const PhRectf seen = whole ? covered(*whole) : PhRectf();
    if (seen.isEmpty())
      return nullptr;
    const float unit = std::max(canvas->size().x(), canvas->size().y()) /
                       (static_cast<float>(size) * kFilled);
    const float half = static_cast<float>(size) * 0.5f;
    show({(seen.x() - half) * unit, (half - seen.y() - seen.height()) * unit,
          seen.width() * unit, seen.height() * unit});
  } else {
    canvas->setPosition({0.0f, 0.0f});
  }

  const PhImage *frame = drawFrames(scene, *canvas, renderer, size);
  if (!frame)
    return nullptr;
  auto out = std::make_shared<PhImage>(frame->width(), frame->height(),
                                       frame->format());
  std::memcpy(out->data(), frame->data(), frame->totalBytes());
  return out;
}
