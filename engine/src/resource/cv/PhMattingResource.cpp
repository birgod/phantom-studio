#include "PhMattingResource.hpp"
#include "PhFrameStamp.hpp"
#include "PhImage.hpp"
#include "PhImageOps.hpp"
#include "PhLog.hpp"
#include "PhMediaPlayback.hpp"
#include "PhMlBackend.hpp"
#include "PhModelResource.hpp"
#include "PhReflection.hpp"
#include "PhSensors.hpp"
#include "PhThread.hpp"
#include "PhVideoFrame.hpp"
#include <algorithm>
#include <atomic>
#include <format>
#include <mutex>
#include <thread>

struct PhMattingResource::Impl {
  PhMattingResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> cutout =
      std::make_shared<PhCameraSensor>("Cutout");
  std::shared_ptr<PhCameraSensor> matte =
      std::make_shared<PhCameraSensor>("Matte");

  // Settings, read by the worker each frame.
  mutable std::mutex mutex;
  // What a Media Player would show. Its calls are made under the mutex: the
  // settings come from the editor, the frames are taken on the worker.
  PhMediaPlayback playback;
  PhRef<PhModelResource> model;
  PhMattingSettings settings;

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

void PhMattingResource::Impl::run(std::stop_token stop) {
  PhThread::setCurrentThreadName("Matting");
  // Matting finishes when it does; the scene's steps have deadlines.
  PhThread::setCurrentThreadPriority(PhThread::Priority::Low);

  std::unique_ptr<PhMatting> matting;
  std::string modelPath;
  std::string modelError;
  const PhResource *lastSource = nullptr;
  uint64_t seen = 0;
  int64_t windowStart = PhFrameStamp::now();
  int matted = 0;
  float frameMs = 0.0f;
  bool streaming = false;

  while (!stop.stop_requested()) {
    PhVideoFrame frame;
    uint64_t count = 0;
    const PhResource *from = nullptr;
    PhRef<PhModelResource> modelRef;
    PhMattingSettings frameSettings;
    {
      std::lock_guard lock(mutex);
      from = playback.getSource().get();
      if (from) {
        // Acquire first, then compare (PhMediaPlayback::acquire).
        frame = playback.acquire();
        count = playback.frameCount();
      }
      modelRef = model;
      frameSettings = settings;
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
      idle("Choose a source: a camera (a webcam, a still camera's Live View, "
           "a depth camera's Color), a movie, a stream or a capture card.");
      continue;
    }

    // The model, loaded here: the session is this thread's.
    const PhModelResource *modelResource = modelRef.get();
    const std::string path = modelResource ? modelResource->path() : "";
    if (path != modelPath) {
      modelPath = path;
      matting.reset();
      modelError.clear();
      if (auto session = openSession(modelResource, modelError))
        matting = std::make_unique<PhMatting>(std::move(session));
      if (matting && !matting->model().valid())
        modelError = matting->model().error;
    }
    if (!modelError.empty() || !matting) {
      idle(modelError.empty() ? "Choose a matting model." : modelError);
      continue;
    }

    // Another source: what was remembered of the last one is not of it.
    if (from != lastSource) {
      matting->reset();
      lastSource = from;
      seen = 0;
    }
    if (count == seen || !frame.image) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      continue;
    }
    seen = count;
    // Read as RGB once (a movie's frames are YUV; a device's RGBA).
    std::shared_ptr<const PhImage> image = frame.image;
    if (image->format() != PhPixelFormat::RGB8)
      image = PhImageOps::convert(*image, PhPixelFormat::RGB8);
    if (!image) {
      idle("The source's pictures cannot be read.");
      continue;
    }

    const int64_t start = PhFrameStamp::now();
    PhMatte result;
    std::string error;
    if (!matting->run(*image, frameSettings, result, error)) {
      idle(error);
      continue;
    }
    auto picture = phCutout(*image, result);
    if (!picture) {
      idle("The picture cannot be cut out.");
      continue;
    }
    PhCameraFrame cut;
    cut.stamp.hostTimeNs = frame.captureTimeNs;
    cut.image = std::move(picture);
    PhCameraFrame alpha;
    alpha.stamp = cut.stamp;
    alpha.image = result.alpha;
    cutout->publish(std::move(cut));
    matte->publish(std::move(alpha));

    const int64_t now = PhFrameStamp::now();
    const float took = static_cast<float>(now - start) * 1e-6f;
    frameMs = frameMs > 0.0f ? frameMs + 0.1f * (took - frameMs) : took;
    ++matted;
    if (now - windowStart >= 1'000'000'000) {
      rate = static_cast<float>(matted) * 1e9f /
             static_cast<float>(now - windowStart);
      matted = 0;
      windowStart = now;
    }
    if (!streaming) {
      streaming = true;
      owner->setStreaming(true);
    }
    report(std::format("Matting with {} ({:.0f} frames a second; {:.0f} ms a "
                       "frame, the model {:.0f}).",
                       matting->model().describe(), rate.load(), frameMs,
                       matting->modelMilliseconds()));
  }
}

PhMattingResource::PhMattingResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  // A movie plays on its own, round and round, and is not heard.
  _impl->playback.setLoop(true);
  _impl->playback.setAutoPlay(true);
  _impl->playback.setMute(true);
  setSensors({_impl->cutout, _impl->matte});
}

// The session is the ML backend's (a plugin's) object: it goes with the
// worker, before the asset server -- and so before any plugin -- is done.
PhMattingResource::~PhMattingResource() { _impl->stop(); }

std::unique_ptr<PhMlSession>
PhMattingResource::openSession(const PhModelResource *model,
                               std::string &error) {
  if (!model || model->path().empty()) {
    error = "Choose a matting model.";
    return nullptr;
  }
  auto session = model->openWorkerSession();
  if (!session) {
    PH_LOG_WARN("Matting: the model '{}' does not load", model->path());
    error = "The model does not load (an ML backend such as ONNX Runtime may "
            "be off).";
  }
  return session;
}

PhRef<PhResource> PhMattingResource::getSource() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->playback.getSource();
}
void PhMattingResource::setSource(PhRef<PhResource> source) {
  // Its own picture would hold itself enabled, and is not a picture of anyone.
  if (source.get() == this) {
    PH_LOG_WARN("Matting: '{}' cannot cut out its own picture", getName());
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

std::string PhMattingResource::getSensor() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->playback.sensor();
}
void PhMattingResource::setSensor(const std::string &name) {
  bool changed;
  {
    std::lock_guard lock(_impl->mutex);
    changed = _impl->playback.setSensor(name);
  }
  if (changed)
    notifyPropertyChanged("sensor");
}
bool PhMattingResource::hasDeviceSource() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->playback.isDeviceSource();
}
std::string PhMattingResource::sourceChoices() const {
  // Every source but this one (setSource refuses it).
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
std::string PhMattingResource::sensorChoices() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->playback.sensorChoices();
}

PhRef<PhModelResource> PhMattingResource::getModel() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->model;
}
void PhMattingResource::setModel(PhRef<PhModelResource> model) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->model.shared() == model.shared())
      return;
    _impl->model = std::move(model);
  }
  notifyPropertyChanged("model");
}

#define PH_MATTING_SETTING(Type, Getter, Setter, member, name, ...)            \
  Type PhMattingResource::Getter() const {                                     \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->settings.member;                                             \
  }                                                                            \
  void PhMattingResource::Setter(Type value) {                                 \
    __VA_ARGS__;                                                               \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->settings.member == value)                                     \
        return;                                                                \
      _impl->settings.member = value;                                          \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }
PH_MATTING_SETTING(int, getResolution, setResolution, resolution, "resolution",
                   value = std::max(0, value))
PH_MATTING_SETTING(PhMattingValues, getValues, setValues, values, "values", )
PH_MATTING_SETTING(float, getClipBlack, setClipBlack, clipBlack, "clipBlack",
                   value = std::clamp(value, 0.0f, 1.0f))
PH_MATTING_SETTING(float, getClipWhite, setClipWhite, clipWhite, "clipWhite",
                   value = std::clamp(value, 0.0f, 1.0f))
PH_MATTING_SETTING(bool, getDecontaminate, setDecontaminate, decontaminate,
                   "decontaminate", )
#undef PH_MATTING_SETTING

std::string PhMattingResource::getStatus() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->status;
}
float PhMattingResource::getRate() const { return _impl->rate; }

void PhMattingResource::onEnable() {
  {
    // What starts a live input, and opens a movie's playhead.
    std::lock_guard lock(_impl->mutex);
    _impl->playback.setActive(true);
  }
  _impl->start();
}

void PhMattingResource::onDisable() {
  _impl->stop();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->playback.setActive(false);
  }
  _impl->report("Not in use.");
}

PH_REGISTRATION {
  PhType<PhMattingResource>("MattingResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcessorResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "scissors")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Matting"))
      .method("sourceChoices", &PhMattingResource::sourceChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("sensorChoices", &PhMattingResource::sensorChoices)
      .meta(PhMeta::ReadOnly, true)
      .property("source", &PhMattingResource::getSource,
                &PhMattingResource::setSource)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "sourceChoices")
      .meta(PhMeta::Description,
            "What is cut out: a device with a picture (a webcam, a still "
            "camera's Live View, a depth camera's Color), a movie (played "
            "looped and silent), a stream or a capture card.")
      .readonly_property("hasDeviceSource", &PhMattingResource::hasDeviceSource)
      .meta(PhMeta::EditorVisible, false)
      .property(
          "sensor", [](const PhMattingResource &r) { return r.getSensor(); },
          [](PhMattingResource &r, const std::string &v) { r.setSensor(v); })
      .meta("options_method", "sensorChoices")
      .meta(PhMeta::EditorVisibleWhen, "hasDeviceSource")
      .meta(PhMeta::Description,
            "Which of the device's sensors. Empty is the first with a "
            "picture.")
      .property("model", &PhMattingResource::getModel,
                &PhMattingResource::setModel)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The matting model (.onnx): Robust Video Matting "
            "(rvm_mobilenetv3_fp32.onnx; for live video), MODNet, BiRefNet "
            "(the finest edges, seconds a frame on a CPU), or MediaPipe's "
            "selfie segmenter.")
      .property("resolution", &PhMattingResource::getResolution,
                &PhMattingResource::setResolution)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The shorter side of the picture the model looks at, in pixels: "
            "more is finer and slower. 0 is the model's own (Robust Video "
            "Matting 288, others 512); a model of a fixed size takes that.")
      .property("values", &PhMattingResource::getValues,
                &PhMattingResource::setValues)
      .meta(PhMeta::Description,
            "How the model wants the picture's values. Auto reads it off the "
            "model; set it for a model it reads wrong.")
      .property("clipBlack", &PhMattingResource::getClipBlack,
                &PhMattingResource::setClipBlack)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "Alpha below this is none: clears a faint haze over the "
            "background.")
      .property("clipWhite", &PhMattingResource::getClipWhite,
                &PhMattingResource::setClipWhite)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "Alpha above this is whole: fills a person the model was unsure "
            "of.")
      .property("decontaminate", &PhMattingResource::getDecontaminate,
                &PhMattingResource::setDecontaminate)
      .meta(PhMeta::Description,
            "Take the background's colour out of the edges (hair, motion "
            "blur). Robust Video Matting gives the colour itself.")
      .readonly_property("status", &PhMattingResource::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("rate", &PhMattingResource::getRate)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Frames matted per second.");
}
