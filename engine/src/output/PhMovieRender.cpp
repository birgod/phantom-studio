#include "output/PhMovieRender.hpp"

#include "PhEngine.hpp"
#include "animation/PhTimelinePlayer.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "core/PhProviderServer.hpp"
#include "core/PhShowClock.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "os/PhFilePath.hpp"
#include "output/PhNamedValue.hpp"
#include "output/PhPictureCanvas.hpp"
#include "output/PhThingBoxes.hpp"
#include "output/PhThingShares.hpp"
#include "render/PhOutputCompositor.hpp"
#include "render/PhPictureSample.hpp"
#include "render/PhScreenPasses.hpp"
#include "render/PhShotRenderer.hpp"
#include "render/PhViewPasses.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "scene/2d/PhScene2d.hpp"
#include "scene/2d/components/PhCameraComponent2d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhSceneShots3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhSceneDirector.hpp"
#include "scene/PhSceneProgram.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/graph/PhSceneFlow.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <map>
#include <memory>
#include <numeric>
#include <span>
#include <system_error>
#include <utility>

namespace {
// Blocks no longer than a device's, so that what starts within the mix starts
// as it does in real time.
constexpr int kSoundBlock = 512;

// How many of `perSecond` have gone by in `frames` frames. Counted from the
// start each time, so that no rate gathers an error.
int64_t elapsed(int64_t frames, const PhFrameRatio &rate, int64_t perSecond) {
  const int64_t whole = frames / rate.numerator;
  const int64_t rest = frames % rate.numerator;
  return whole * rate.denominator * perSecond +
         rest * rate.denominator * perSecond / rate.numerator;
}

int64_t framesIn(double seconds, const PhFrameRatio &rate) {
  return std::llround(std::max(0.0, seconds) * rate.toFps());
}

// The canvas or camera whose picture is taken, and that picture.
class View {
public:
  // Whether the scene has it.
  bool find(PhScene &scene, const std::string &wanted) {
    if (auto *composite = dynamic_cast<PhSceneComposite *>(&scene)) {
      for (PhLayer *node : composite->canvases())
        if (wanted.empty() || node->id() == wanted || node->name() == wanted) {
          _composite = composite;
          _canvas = node->getComponent<PhCanvasLayerComponent>();
          _width = static_cast<int>(std::lround(node->size().x()));
          _height = static_cast<int>(std::lround(node->size().y()));
          return true;
        }
      return false;
    }
    std::string main;
    auto *scene3d = dynamic_cast<PhScene3d *>(&scene);
    if (scene3d)
      if (const auto *camera = scene3d->runtimeCamera())
        main = camera->id();
    const auto cameras = PhCameraFeed::availableCameras();
    const PhCameraFeedSource *found = nullptr;
    for (const auto &camera : cameras) {
      if (camera.sceneId != scene.id())
        continue;
      const bool named = camera.cameraId == wanted || camera.nodeId == wanted ||
                         camera.label == wanted ||
                         camera.label.ends_with(" / " + wanted);
      if (wanted.empty() ? !found || camera.cameraId == main : named)
        found = &camera;
    }
    if (!found)
      return false;
    _is3d = scene3d != nullptr;
    _scene2d = dynamic_cast<PhScene2d *>(&scene);
    _sceneId = scene.id();
    _cameraId = found->cameraId;
    _width = found->width;
    _height = found->height;
    return true;
  }

  int width() const { return _width; }
  int height() const { return _height; }

  // From here on, drawn at this size: a camera has none of its own. The scene
  // draws a feed in its step.
  void open(const PhMovieFormat &format, bool passes) {
    if (_canvas)
      return;
    PhCameraFeedPicture picture;
    picture.background = !format.alpha;
    picture.light = _is3d && format.color.transfer != PhColorTransfer::Sdr;
    picture.passes = _is3d && passes;
    _feed = PhCameraFeed::acquire(_sceneId, _cameraId, format.width,
                                  format.height, picture);
  }

  // Whether it has passes(), or else covers.
  bool is3d() const { return _is3d; }
  // Of the last step; null without.
  PhViewPasses *passes() const { return _feed ? _feed->passes() : nullptr; }

  // What names there are to draw covers of. Of the last step, after picture()
  // and under the GPU lock as well.
  std::vector<std::string> coverNames() const {
    return _canvas    ? _canvas->coverNames()
           : _scene2d ? _scene2d->coverNames()
                      : std::vector<std::string>{};
  }
  // How much of each point of the movie's picture, as large as `into`, three
  // of them are seen at, from the `first` on: in red, green and blue.
  bool drawCovers(PhGpuCommandBuffer &commands, size_t first,
                  PhGpuTexture &into) {
    if (_scene2d) {
      const auto *camera = dynamic_cast<PhCameraComponent2d *>(
          _scene2d->findObjectById(_cameraId));
      return camera && _scene2d->renderCovers(commands, *camera, first, into);
    }
    PhGpuTexture *covers =
        _canvas ? _canvas->renderCovers(commands, first) : nullptr;
    if (!covers)
      return false;
    PhOutputFeed feed;
    feed.texture = covers;
    const auto place = PhOutputCompositor::placement(
        feed, static_cast<float>(covers->width()),
        static_cast<float>(covers->height()), static_cast<float>(into.width()),
        static_cast<float>(into.height()));
    if (!place)
      return false;
    const auto whole = [](float value) {
      return static_cast<int>(std::lround(value));
    };
    commands.blitTexture(*covers, into, whole(place->x), whole(place->y),
                         whole(place->w), whole(place->h), into.clearColor());
    return true;
  }

  // A 2D scene blends onto its background, which scales the colour.
  bool isPremultiplied() const { return !_is3d; }

  // As the last step left it. Under the GPU lock.
  PhGpuTexture *picture(PhGpuDevice &device) {
    if (_feed)
      return _feed->hasFrame() ? _feed->texture().gpuTexture() : nullptr;
    if (!_canvas)
      return nullptr;
    // The canvases this one shows are drawn first.
    if (auto cb = device.acquireCommandBuffer()) {
      _composite->renderCanvases(*cb);
      cb->submit(/*waitForIdle=*/false);
    }
    int width = 0, height = 0;
    _drawn = _canvas->renderToTexture(width, height);
    return _drawn.get();
  }

private:
  PhSceneComposite *_composite = nullptr;
  PhCanvasLayerComponent *_canvas = nullptr;
  PhScene2d *_scene2d = nullptr;
  std::shared_ptr<PhGpuTexture> _drawn;
  bool _is3d = false;
  std::string _sceneId;
  std::string _cameraId;
  std::shared_ptr<PhCameraFeed> _feed;
  int _width = 0;
  int _height = 0;
};

// Adds pictures up to the mean of them, in linear light.
class Mean {
public:
  std::string open(PhGpuDevice &device, const PhMovieFormat &format,
                   const PhGpuTexture &signal) {
    _color = format.color;
    _alpha = format.alpha;
    _width = format.width;
    _height = format.height;
    _pass = signal.format() == PhGpuTextureFormat::RGB10A2   ? Ten
            : signal.format() == PhGpuTextureFormat::RGBA16F ? Light
                                                             : Eight;
    for (auto &sum : _sums) {
      sum = device.newTexture();
      sum->setFormat(PhGpuTextureFormat::RGBA32F);
      sum->setSize(signal.width(), signal.height());
      sum->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
      if (!sum->create())
        return "no GPU memory for the mean of several pictures";
    }
    return passes().prepare() ? "" : "the pictures cannot be added up";
  }
  bool add(PhGpuCommandBuffer &commands, PhGpuTexture &signal, int index,
           int count) {
    std::swap(_sums[0], _sums[1]);
    return passes().draw(commands, Add, {_sums[1].get(), &signal},
                         {_sums[0].get()}, _width, _height,
                         block(index == 0, 1.0f / static_cast<float>(count)));
  }
  bool write(PhGpuCommandBuffer &commands, PhGpuTexture &into) {
    return passes().draw(commands, _pass, {_sums[0].get()}, {&into}, _width,
                         _height, block(false, 1.0f));
  }

private:
  enum Pass { Add, Eight, Ten, Light };
  static PhScreenPasses &passes() {
    static PhScreenPasses all(
        "PhMovieRender", {{"movie_add", 2, {PhGpuTextureFormat::RGBA32F}},
                          {"movie_mean", 1, {PhGpuTextureFormat::RGBA8}},
                          {"movie_mean", 1, {PhGpuTextureFormat::RGB10A2}},
                          {"movie_mean", 1, {PhGpuTextureFormat::RGBA16F}}});
    return all;
  }
  PhByteArray block(bool isFirst, float share) const {
    // Must match movie_samples.frag.hlsl's.
    struct {
      int32_t color[4];
      float shares[4];
    } values{{static_cast<int32_t>(_color.transfer),
              static_cast<int32_t>(_color.primaries), _alpha ? 1 : 0,
              isFirst ? 1 : 0},
             {share, _pass == Eight ? 1.0f : 0.0f, 0.0f, 0.0f}};
    return PhByteArray(reinterpret_cast<const uint8_t *>(&values),
                       sizeof(values));
  }

  std::unique_ptr<PhGpuTexture> _sums[2];
  PhColorSpace _color;
  bool _alpha = false;
  int _width = 0;
  int _height = 0;
  Pass _pass = Eight;
};

// Draws the cameras' pictures anew with a renderer of another kind.
class OtherRenderer {
public:
  // Why there is none; empty when there is.
  std::string open(const std::string &name, const PhShotQuality &quality) {
    const auto &providers =
        PhEngine::instance().getSubsystem<PhProviderServer>();
    _lease = providers.lease<PhShotRendererProvider>(name);
    if (!_lease || _lease->name() != name) {
      std::string known;
      for (const auto &each : providers.all<PhShotRendererProvider>())
        known += (known.empty() ? "" : ", ") + each->name();
      return std::format("there is no renderer '{}' (there is {}) -- the "
                         "plugin for it may be turned off (Settings > Plugins)",
                         name, known.empty() ? "none but the engine's" : known);
    }
    _quality = quality;
    _quality.rays = std::clamp(quality.rays, 1, PhShotQuality::MostRays);
    std::string error;
    _renderer = _lease->create(error);
    return _renderer ? "" : name + " does not run here: " + error;
  }
  explicit operator bool() const { return _renderer != nullptr; }

  // What every scene shows now. Why not; empty when it is drawn.
  std::string draw(const std::vector<std::shared_ptr<PhSceneRuntime>> &scenes) {
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    ++_quality.seed;
    _leftOut.clear();
    for (const auto &runtime : scenes)
      if (auto *scene = dynamic_cast<PhScene3d *>(runtime->scene())) {
        std::string error;
        if (!scene->drawFeedsWith(*_renderer, _quality, _shots, _leftOut, error,
                                  _lease.going()))
          return _lease->name() + ": " + error;
      }
    // The most there was of each at once.
    for (const auto &[what, count] : _leftOut)
      _mostLeftOut[what] = std::max(_mostLeftOut[what], count);
    return {};
  }
  // What it did not show as it is, for a person to read.
  std::string leftOut() const {
    std::string text;
    for (const auto &[what, count] : _mostLeftOut)
      text += (text.empty() ? "" : "; ") + what +
              (count > 1 ? std::format(" ({})", count) : "");
    return text;
  }

private:
  PhProviderServer::Lease<PhShotRendererProvider> _lease;
  std::unique_ptr<PhShotRenderer> _renderer;
  PhSceneShots3d _shots;
  PhShotQuality _quality;
  std::map<std::string, int> _leftOut, _mostLeftOut;
};

// While a frame is drawn as several pictures; the scenes are as ever after it.
struct SampleScope {
  ~SampleScope() { PhPictureSample::set(std::nullopt); }
};

// The picture in memory, fitted into the movie's size.
class Reader {
public:
  std::string open(PhGpuDevice &device, const PhMovieFormat &format,
                   bool ofSeveral) {
    _color = format.color;
    _alpha = format.alpha;
    _surface = device.newTexture();
    _pixelBytes = static_cast<size_t>(phMovieBytesPerPixel(format));
    _surface->setFormat(_pixelBytes == 8 ? PhGpuTextureFormat::RGBA16F
                        : _color.isHdr() ? PhGpuTextureFormat::RGB10A2
                                         : PhGpuTextureFormat::RGBA8);
    _surface->setSize(static_cast<uint32_t>(format.width),
                      static_cast<uint32_t>(format.height));
    _surface->setUsage(PhGpuTextureUsage::ColorTarget |
                       PhGpuTextureUsage::Sampler);
    if (!_surface->create())
      return "no GPU memory for the picture";
    _pixels.resize(static_cast<size_t>(format.width) *
                   static_cast<size_t>(format.height) * _pixelBytes);
    if (ofSeveral)
      return _mean.open(device, format, *_surface);
    return {};
  }

  // The `index`th of the `count` pictures a frame is the mean of; with the last
  // the frame is in pixels(). False when it could not be drawn.
  bool take(PhGpuDevice &device, View &view, int index, int count) {
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    PhGpuTexture *picture = view.picture(device);
    auto cb = device.acquireCommandBuffer();
    if (!picture || !cb)
      return false;
    PhOutputFeed feed;
    feed.texture = picture;
    feed.premultiplied = view.isPremultiplied();
    const PhColor nothing(0.0f, 0.0f, 0.0f, _alpha ? 0.0f : 1.0f);
    if (!_compositor.render(*cb, *_surface, {feed}, nothing, _color))
      return false;
    if (count > 1) {
      if (!_mean.add(*cb, *_surface, index, count))
        return false;
      if (index + 1 < count)
        return cb->submit(/*waitForIdle=*/false);
      if (!_mean.write(*cb, *_surface))
        return false;
    }
    return _surface->download(*cb, _pixels.data());
  }

  const uint8_t *pixels() const { return _pixels.data(); }

  // The same picture as any screen shows it, over black. Null when it could
  // not be drawn.
  std::shared_ptr<PhImage> still(PhGpuDevice &device, View &view) {
    const int width = static_cast<int>(_surface->width());
    const int height = static_cast<int>(_surface->height());
    auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
    if (_pixelBytes == 4 && !_color.isHdr() && !_alpha) {
      std::ranges::copy(_pixels, image->data());
      return image;
    }
    // Of several pictures a frame is the mean of, the last.
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    const auto surface = device.newTexture();
    surface->setFormat(PhGpuTextureFormat::RGBA8);
    surface->setSize(_surface->width(), _surface->height());
    surface->setUsage(PhGpuTextureUsage::ColorTarget |
                      PhGpuTextureUsage::Sampler);
    PhGpuTexture *picture = surface->create() ? view.picture(device) : nullptr;
    const auto cb = picture ? device.acquireCommandBuffer() : nullptr;
    PhOutputFeed feed;
    feed.texture = picture;
    feed.premultiplied = view.isPremultiplied();
    PhOutputCompositor compositor;
    if (!cb ||
        !compositor.render(*cb, *surface, {feed},
                           PhColor(0.0f, 0.0f, 0.0f, 1.0f), PhColorSpace{}) ||
        !surface->download(*cb, image->data()))
      return nullptr;
    return image;
  }

  // What the picture drawn last holds besides, the movement as over
  // `seconds`: how long a frame is.
  bool takePasses(PhGpuDevice &device, PhViewPasses *passes, double seconds) {
    if (!passes || !passes->distances() || !passes->normals())
      return false;
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    _distances.resize(_pixels.size() / _pixelBytes * 4);
    _normals.resize(_distances.size());
    auto distances = device.acquireCommandBuffer();
    if (!distances ||
        !passes->distances()->download(*distances, _distances.data()))
      return false;
    auto normals = device.acquireCommandBuffer();
    if (!normals || !passes->normals()->download(*normals, _normals.data()))
      return false;
    const float longer = passes->seconds() > 0.0
                             ? static_cast<float>(seconds / passes->seconds())
                             : 0.0f;
    for (size_t i = 0; i < _distances.size(); i += 4) {
      if (_distances[i + 3] <= 0.0f)
        _distances[i] = PhMoviePasses::Far;
      // No finer than anyone can tell: the last digits of what stands still
      // are noise, which no file packs.
      constexpr float kSteps = 1024.0f; // to a pixel
      for (const size_t way : {i + 1, i + 2})
        _distances[way] =
            std::round(_distances[way] * longer * kSteps) / kSteps;
    }
    return true;
  }
  // Which things are where in the `index`th of the `count` pictures.
  bool takeThings(PhGpuDevice &device, const PhViewPasses *passes, int index,
                  int count) {
    if (!passes || !passes->marks())
      return false;
    const size_t points = _pixels.size() / _pixelBytes;
    _marks.resize(points * 4);
    {
      std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
      auto marks = device.acquireCommandBuffer();
      if (!marks || !passes->marks()->download(*marks, _marks.data()))
        return false;
    }
    if (index == 0)
      _things.begin(points);
    _things.add(_marks.data(), passes->names());
    if (index + 1 == count)
      _things.end();
    _samples = count;
    return true;
  }
  // The same of a view that is flat, where one thing may be seen through
  // another.
  bool takeCovers(PhGpuDevice &device, View &view, int index, int count) {
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    const size_t points = _pixels.size() / _pixelBytes;
    _marks.resize(points * 4);
    if (!_covers) {
      _covers = device.newTexture();
      _covers->setFormat(PhGpuTextureFormat::RGBA8);
      _covers->setSize(_surface->width(), _surface->height());
      _covers->setUsage(PhGpuTextureUsage::ColorTarget |
                        PhGpuTextureUsage::Sampler);
      _covers->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
      if (!_covers->create())
        return false;
    }
    if (index == 0)
      _things.begin(points);
    const std::vector<std::string> names = view.coverNames();
    constexpr size_t kAtOnce = 3;
    for (size_t first = 0; first < names.size(); first += kAtOnce) {
      auto commands = device.acquireCommandBuffer();
      if (!commands || !view.drawCovers(*commands, first, *_covers) ||
          !_covers->download(*commands, _marks.data()))
        return false;
      _things.addCovers(_marks.data(),
                        std::span(names).subspan(
                            first, std::min(kAtOnce, names.size() - first)));
    }
    if (index + 1 == count)
      _things.end();
    _samples = count * PhThingShares::PartsOfOne;
    return true;
  }
  PhMoviePasses passes() const {
    return {_distances.empty() ? nullptr : _distances.data(),
            _normals.empty() ? nullptr : _normals.data(),
            _things.shares().data(), &_things.names(), _samples};
  }

  // Whether anything in the picture read last is see-through.
  bool isSeeThrough() const {
    if (_pixelBytes == 4) {
      for (size_t i = 3; i < _pixels.size(); i += _pixelBytes)
        if (_pixels[i] != 255)
          return true;
      return false;
    }
    constexpr uint8_t kOne = 0x3c; // the high byte of a half's 1.0
    for (size_t i = 7; i < _pixels.size(); i += _pixelBytes)
      if (_pixels[i] < kOne)
        return true;
    return false;
  }

private:
  std::unique_ptr<PhGpuTexture> _surface;
  PhOutputCompositor _compositor;
  Mean _mean;
  PhColorSpace _color;
  bool _alpha = false;
  size_t _pixelBytes = 4;
  std::vector<uint8_t> _pixels;
  std::vector<float> _distances;
  std::vector<uint16_t> _normals;
  std::vector<uint8_t> _marks;
  std::unique_ptr<PhGpuTexture> _covers;
  PhThingShares _things;
  int _samples = 1;
};

// What brings in a world that does not wait for a frame.
std::vector<std::string> liveInputs(PhResourceServer &resources) {
  std::vector<std::string> names;
  for (const auto &id : resources.createdIds())
    if (const auto device = std::dynamic_pointer_cast<PhSensorSourceResource>(
            resources.findById(id));
        device && device->isStreaming())
      names.push_back(device->name());
  std::ranges::sort(names);
  return names;
}

std::string joined(std::vector<std::string> names) {
  std::ranges::sort(names);
  const auto [first, last] = std::ranges::unique(names);
  names.erase(first, last);
  std::string text;
  for (const auto &name : names)
    text += (text.empty() ? "" : ", ") + name;
  return text;
}

// One step of everything at the moment the clock says, and again if it asked
// for something that had to be read first.
void stepOnce(PhEngine &engine, PhResourceServer &resources) {
  engine.update();
  while (!resources.waitForLoads(std::chrono::milliseconds(0))) {
    if (!PhShowClock::waitUntil("what the scenes load", [&] {
          return resources.waitForLoads(std::chrono::milliseconds(0));
        }))
      return;
    engine.update();
  }
}

// How many states the flows have gone through.
uint64_t statesEntered(const PhSceneDirector &director) {
  uint64_t count = 0;
  for (const PhSceneFlowInfo &flow : director.flows())
    count += flow.entered;
  return count;
}

// That, and while a Scene Flow makes a state ready, again and again at this
// moment until it is on. One in a frame: two that lead to each other at once
// would never come to an end.
void step(PhEngine &engine, PhResourceServer &resources) {
  const auto &director = engine.getSubsystem<PhSceneDirector>();
  const uint64_t before = statesEntered(director);
  stepOnce(engine, resources);
  const auto isSettled = [&] {
    return !director.isPreparing() || statesEntered(director) != before;
  };
  if (!isSettled())
    PhShowClock::waitUntil("the next state of a Scene Flow", [&] {
      stepOnce(engine, resources);
      return isSettled();
    });
}

bool isFlow(const std::shared_ptr<PhSceneRuntime> &runtime) {
  return dynamic_cast<const PhSceneFlow *>(runtime->scene()) != nullptr;
}

// The canvas of a scene that a flow is shown on; empty for none.
std::string programCanvas(PhScene &scene) {
  if (const auto *composite = dynamic_cast<PhSceneComposite *>(&scene))
    for (const PhLayer *canvas : composite->canvases())
      if (canvas->findNodeComponentInChildren("ProgramLayerComponent"))
        return canvas->id();
  return {};
}
} // namespace

PhDiagnostic phRenderMovie(
    const PhMovieRenderSettings &settings,
    const std::function<bool(const PhMovieRenderProgress &)> &progress) {
  auto &engine = PhEngine::instance();
  auto &scenes = engine.getSubsystem<PhSceneServer>();
  auto &resources = engine.getSubsystem<PhResourceServer>();
  auto &audio = engine.getSubsystem<PhAudioServer>();
  auto *device = engine.getSubsystem<PhGpuServer>().device();
  const auto failed = [](const std::string &why) {
    return PhDiagnostic::error("Cannot render: " + why +
                               (why.ends_with('.') ? "" : "."));
  };
  if (scenes.threadsScenes())
    return failed("the scenes run on threads of their own");
  if (audio.isOpened())
    return failed("something is playing already");
  if (!device)
    return failed("this machine has no GPU to draw with");
  if (settings.scenes.empty())
    return failed("no scene was named");

  const auto path = PhFilePath::resolve(settings.file);
  const std::string extension = PhFilePath::toUtf8(path.extension());
  const PhMovieCodecInterface *codec = PhMovieCodecFor(extension);
  if (!codec) {
    std::string known;
    for (const auto &each : PhCodecExtensions("MovieCodecInterface"))
      known += (known.empty() ? "." : ", .") + each;
    return failed(std::format(
        "nothing here writes '{}' files (there is {}) -- the plugin for them "
        "may be turned off (Settings > Plugins)",
        extension, known.empty() ? "none" : known));
  }

  PhShowClock::setPatience(settings.patience);
  PhShowClock::drive(0);

  // Opened and read in at the show's beginning, before anything starts.
  if (!scenes.preloadScenesAndWait(settings.scenes, settings.patience))
    PH_LOG_WARN("Rendering starts before all the scenes use has loaded");
  std::vector<std::shared_ptr<PhSceneRuntime>> runtimes;
  for (const auto &asset : settings.scenes) {
    auto runtime = scenes.findRuntimeForSceneId(scenes.openSceneAsset(asset));
    if (!runtime)
      return failed("the scene '" + asset + "' did not open");
    runtimes.push_back(std::move(runtime));
  }
  // What one scene shows of another it asks for in one step, has in the next,
  // and the order they go in is known after that.
  for (int i = 0; i < 3; ++i)
    step(engine, resources);

  PhNamedValues values;
  for (const std::string &line : settings.values) {
    const auto value = PhNamedValue::from(line);
    if (!value)
      return failed(std::format(
          "'{}' is not understood: a value is set as Lamp.intensity=3", line));
    std::vector<PhScene *> opened;
    for (const auto &runtime : runtimes)
      opened.push_back(runtime->scene());
    if (const std::string why = values.set(opened, *value); !why.empty())
      return failed(why);
  }
  if (!settings.values.empty())
    step(engine, resources);

  // What there is to see of a Scene Flow comes only as it plays. Of the first,
  // if there are several.
  auto &director = engine.getSubsystem<PhSceneDirector>();
  std::string wantedView = settings.view;
  auto candidates = runtimes;
  std::erase_if(candidates, isFlow);
  const auto flow = std::ranges::find_if(runtimes, isFlow);
  const bool hasFlow = flow != runtimes.end();
  if (hasFlow) {
    for (const auto &runtime : runtimes)
      if (isFlow(runtime))
        runtime->start();
    // Its first state is on before the first frame, which is as long for what
    // is in it as for any other scene. ⚠️ A graph does nothing in no time.
    PhShowClock::drive(1);
    step(engine, resources);
    const PhScene &its = *(*flow)->scene();
    const auto info = director.find(its.id()).value_or(PhSceneFlowInfo{});
    if (info.stateId.empty())
      return failed("the Scene Flow '" + its.name() + "' has no state on" +
                    (info.problem.empty() ? "" : ": " + info.problem));
    for (const PhSceneInfo &open : scenes.sceneInfos())
      if (auto runtime = director.isPlayedByFlow(open.id)
                             ? scenes.findRuntimeForSceneId(open.id)
                             : nullptr;
          runtime && std::ranges::find(candidates, runtime) == candidates.end())
        candidates.push_back(std::move(runtime));
    for (const auto &runtime : candidates)
      if (wantedView.empty())
        wantedView = programCanvas(*runtime->scene());
    if (wantedView.empty()) {
      const PhScenePicture on =
          PhSceneProgram::find(its.id()).value_or(PhProgram{}).on;
      if (on.isEmpty())
        return failed("the state '" + info.state +
                      "' has no canvas and no camera to begin with");
      const auto made =
          PhPictureCanvas::make(scenes, "Movie of a flow", on, true);
      wantedView = made.canvasId;
      candidates.push_back(scenes.findRuntimeForSceneId(made.sceneId));
      // It asks for the picture, is given it, and shows it.
      for (int i = 0; i < 3; ++i)
        step(engine, resources);
    }
  }

  // A canvas is where a show comes together: looked for before the cameras.
  std::ranges::stable_partition(candidates, [](const auto &runtime) {
    return dynamic_cast<const PhSceneComposite *>(runtime->scene()) != nullptr;
  });
  View view;
  const auto found = std::ranges::find_if(candidates, [&](const auto &runtime) {
    return view.find(*runtime->scene(), wantedView);
  });
  if (found == candidates.end())
    return failed("there is no canvas or camera" +
                  (settings.view.empty() ? "" : " '" + settings.view + "'"));
  PhSceneRuntime &shown = **found;
  // It is looked at to the end, whatever becomes of the state it is of.
  scenes.holdScene(shown.scene()->id(), "movie");

  PhMovieFormat format;
  format.width = settings.width > 0 ? settings.width : view.width();
  format.height = settings.height > 0 ? settings.height : view.height();
  format.frameRate = settings.frameRate.value_or(shown.targetFrameRatio());
  format.bitrate = settings.bitrate;
  format.color = phOutputColorSpace(settings.color);
  format.alpha = settings.alpha;
  if (format.width <= 0 || format.height <= 0)
    return failed("the picture has no size");
  if (format.frameRate.numerator <= 0 || format.frameRate.denominator <= 0)
    return failed("the frame rate is not one");
  const int64_t first = framesIn(settings.start, format.frameRate);
  const int64_t frames = framesIn(settings.duration, format.frameRate);
  if (frames <= 0)
    return failed("there is nothing to render: give it a duration");
  format.firstFrame = first;
  if (std::string why; !codec->accept(path, format, why))
    return failed(why);
  format.passes = settings.passes;
  if (format.passes && !codec->takesPasses(path))
    return failed("only an .exr holds depth, normals, motion and masks");
  // Drawn for either; what of it the file holds is up to the format.
  const bool passes = settings.passes || settings.boxes;
  PhThingBoxes boxes;

  const int samples =
      std::clamp(settings.samples, 1, PhMovieRenderSettings::MostSamples);
  const double open = std::clamp(settings.shutterAngle, 0.0, 360.0) / 360.0;
  Reader reader;
  if (const std::string why = reader.open(*device, format, samples > 1);
      !why.empty())
    return failed(why);

  OtherRenderer other;
  if (!settings.renderer.empty())
    if (const std::string why = other.open(settings.renderer, settings.quality);
        !why.empty())
      return failed(why);

  // A scene that a timeline plays is started by that.
  std::vector<std::string> played;
  for (const auto &runtime : runtimes)
    std::ranges::move(PhTimelinePlayer::scenesPlayedIn(*runtime->scene()),
                      std::back_inserter(played));
  for (const auto &runtime : runtimes) {
    const std::string &id = runtime->scene()->id();
    // Or by a flow; and one that waits for its turn there waits.
    if (!isFlow(runtime) && !director.isPlayedByFlow(id) &&
        !director.isOffAir(id) && std::ranges::find(played, id) == played.end())
      runtime->start();
  }
  // Those of a flow come and go.
  const auto openScenes = [&] {
    if (!hasFlow)
      return runtimes;
    std::vector<std::shared_ptr<PhSceneRuntime>> open;
    for (const PhSceneInfo &each : scenes.sceneInfos())
      if (auto runtime = scenes.findRuntimeForSceneId(each.id))
        open.push_back(std::move(runtime));
    return open;
  };

  std::unique_ptr<PhMovieWriter> writer;
  std::vector<float> sound;
  std::vector<std::string> live;
  std::string error;
  int64_t written = 0;
  bool stopped = false;
  bool seeThrough = false;
  const SampleScope sampled;
  for (int64_t frame = 0; frame < first + frames && !stopped; ++frame) {
    // The first step is a frame long too, as it is in real time.
    const int64_t moment = elapsed(frame + 1, format.frameRate, 1'000'000'000);
    const auto length = static_cast<double>(
        elapsed(frame + 2, format.frameRate, 1'000'000'000) - moment);
    const bool wanted = frame >= first;
    // Movement is told by the frame before, so that is looked at as well.
    if (frame == first || (passes && frame + 1 == first))
      view.open(format, passes);
    bool drawn = true;
    bool hasPasses = true;
    for (int i = 0; i < samples && drawn; ++i) {
      PhShowClock::drive(moment + std::llround(length * open * i / samples));
      if (samples > 1)
        PhPictureSample::set(PhPictureSample{
            PhPictureSample::offsetOf(static_cast<uint32_t>(i),
                                      static_cast<uint32_t>(samples)),
            open > 0.0});
      step(engine, resources);
      if (wanted && other)
        if (error = other.draw(openScenes()); !error.empty())
          break;
      if (wanted)
        drawn = reader.take(*device, view, i, samples);
      // Of one picture, not of all: the mean of a near thing and one behind it
      // is at neither.
      if (wanted && passes && !view.is3d())
        hasPasses =
            hasPasses && drawn && reader.takeCovers(*device, view, i, samples);
      if (wanted && passes && view.is3d() && i == samples / 2)
        hasPasses = reader.takePasses(*device, view.passes(),
                                      1.0 / format.frameRate.toFps());
      if (wanted && passes && view.is3d() && hasPasses)
        hasPasses = reader.takeThings(*device, view.passes(), i, samples);
    }

    if (!error.empty())
      break;
    if (wanted) {
      if (!writer) {
        // Opened by the first frame: the mix has its format by then.
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        format.sampleRate = audio.sampleRate();
        format.channels = audio.format().channels;
        writer = codec->create(path, format, error);
        if (!writer)
          return failed(error);
        live = liveInputs(resources);
      }
      if (!drawn) {
        error = "the picture could not be drawn";
        break;
      }
      if (!hasPasses) {
        error = view.is3d()
                    ? "there is no depth of what this camera sees; one whose "
                      "lens bends its picture has none, nor one with both eyes "
                      "in it"
                    : "the masks could not be drawn";
        break;
      }
      if (format.passes)
        writer->givePasses(reader.passes());
      if (settings.boxes) {
        PhMovieFormat at = format;
        at.firstFrame = first + written;
        boxes.add(PhFilePath::toUtf8(codec->firstFile(path, at).filename()),
                  first + written, format.width, format.height,
                  reader.passes());
      }
      if (!settings.still.empty() && written == frames / 2) {
        const auto still = reader.still(*device, view);
        if (!still || !PhWriteImage(settings.still, *still))
          PH_LOG_WARN("No still of it could be written to {}", settings.still);
      }
      seeThrough = seeThrough || (format.alpha && reader.isSeeThrough());
      if (!writer->writeFrame(reader.pixels())) {
        error = writer->error();
        break;
      }
    }

    // What is heard while the frame is shown.
    const int rate = audio.sampleRate();
    const int channels = audio.format().channels;
    int64_t left = elapsed(frame + 1, format.frameRate, rate) -
                   elapsed(frame, format.frameRate, rate);
    while (left > 0) {
      const int block = static_cast<int>(std::min<int64_t>(left, kSoundBlock));
      sound.assign(static_cast<size_t>(block) * channels, 0.0f);
      audio.renderMix(sound.data(), block, channels);
      if (wanted && !writer->writeSound(sound.data(), block)) {
        error = writer->error();
        break;
      }
      left -= block;
    }
    if (!error.empty())
      break;
    if (wanted)
      ++written;
    if (progress && !progress({written, frames}))
      stopped = true;
  }

  if (writer && !writer->finish() && error.empty())
    error = writer->error();
  if (writer && settings.boxes && error.empty())
    error = boxes.write(PhThingBoxes::fileFor(path));
  if (!error.empty())
    return PhDiagnostic::error(
        std::format("Stopped rendering after {} of {} frames: {}.", written,
                    frames, error));
  std::string text =
      std::format("Rendered {} frames, {}x{} at {:.2f} fps, to {}.", written,
                  format.width, format.height, format.frameRate.toFps(),
                  PhFilePath::shorten(PhFilePath::toUtf8(path)));
  if (stopped)
    text += std::format(" Stopped there, of {}.", frames);
  const auto late = PhShowClock::takeLate();
  if (!late.empty())
    text += " Not in it as they should be, for they did not get ready in "
            "time: " +
            joined(late) + ".";
  if (!live.empty())
    text += " What came from live inputs is not of the frames' moments: " +
            joined(live) + ".";
  const std::string leftOut = other ? other.leftOut() : std::string();
  if (!leftOut.empty())
    text += std::format(" {} did not draw as they are: {}.", settings.renderer,
                        leftOut);
  const bool opaque = format.alpha && !seeThrough;
  if (opaque)
    text += " Nothing in it is see-through: the background covers all of it.";
  return late.empty() && live.empty() && leftOut.empty() && !stopped && !opaque
             ? PhDiagnostic::ok(std::move(text))
             : PhDiagnostic::warning(std::move(text));
}
