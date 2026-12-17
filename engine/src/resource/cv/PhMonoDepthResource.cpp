#include "resource/cv/PhMonoDepthResource.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "ml/PhMlBackend.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/ml/PhModelResource.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <numbers>

struct PhMonoDepthResource::Impl {
  PhMonoDepthResource *owner = nullptr;
  std::shared_ptr<PhDepthSensor> depth =
      std::make_shared<PhDepthSensor>("Depth");

  mutable std::mutex mutex;
  PhRef<PhSensorSourceResource> source;
  std::string sensor;
  PhRef<PhModelResource> model;
  PhMonoDepthValues values = PhMonoDepthValues::Relative;
  int inputSize = 0;
  float nearDepth = 0.5f;
  float farDepth = 5.0f;
  float fieldOfView = 60.0f;
  float trainedFieldOfView = 60.0f;
  std::atomic<float> rate{0.0f};

  void run(std::stop_token stop);
};

void PhMonoDepthResource::Impl::run(std::stop_token stop) {
  std::unique_ptr<PhMonoDepth> estimator;
  std::string loadedPath;
  std::shared_ptr<PhCameraSensor> from;
  uint64_t seen = 0;
  while (!stop.stop_requested()) {
    std::shared_ptr<PhCameraSensor> camera;
    std::shared_ptr<PhModelResource> modelNow;
    PhMonoDepthValues valuesNow;
    int inputSizeNow;
    float nearNow, farNow, fovNow, trainedNow;
    {
      std::lock_guard lock(mutex);
      if (auto *device = source.get())
        camera = device->find<PhCameraSensor>(sensor);
      modelNow = model.shared();
      valuesNow = values;
      inputSizeNow = inputSize;
      nearNow = nearDepth;
      farNow = farDepth;
      fovNow = fieldOfView;
      trainedNow = trainedFieldOfView;
    }
    if (camera != from) {
      from = camera;
      seen = 0;
    }
    if (!camera) {
      owner->statusReporter().report(PhDiagnostic::info("Choose a camera."));
      owner->setStreaming(false);
      owner->waitWorker(stop, std::chrono::milliseconds(100));
      continue;
    }
    const std::string path = modelNow ? modelNow->path() : std::string();
    if (path != loadedPath) {
      loadedPath = path;
      estimator.reset();
      if (!path.empty())
        if (auto session = modelNow->openWorkerSession())
          estimator = std::make_unique<PhMonoDepth>(std::move(session));
    }
    if (!estimator || !estimator->isValid()) {
      owner->statusReporter().report(
          path.empty()
              ? PhDiagnostic::info(
                    "Choose a depth model (.onnx: Depth Anything V2).")
              : PhDiagnostic::error(
                    estimator ? estimator->problem()
                              : "The model does not load (an ML backend such "
                                "as ONNX Runtime may be off)."));
      owner->setStreaming(false);
      owner->waitWorker(stop, std::chrono::milliseconds(200));
      continue;
    }
    const uint64_t count = camera->frameCount();
    const auto frame = camera->latest();
    if (count == seen || !frame || !frame->image) {
      owner->waitWorker(stop, std::chrono::milliseconds(2));
      continue;
    }
    seen = count;

    const auto began = std::chrono::steady_clock::now();
    estimator->setInputSize(inputSizeNow);
    auto raw = estimator->estimate(*frame->image);
    if (!raw) {
      owner->statusReporter().report(
          PhDiagnostic::error("The model gave nothing."));
      continue;
    }
    PhDepthFrame out;
    out.stamp = frame->stamp;
    out.intrinsics = frame->intrinsics.isValid()
                         ? frame->intrinsics
                         : PhCameraIntrinsics::fromFovY(
                               raw->width(), raw->height(),
                               fovNow * std::numbers::pi_v<float> / 180.0f);
    if (valuesNow == PhMonoDepthValues::Metres)
      phDepthForLens(*raw, out.intrinsics, trainedNow);
    out.depth = valuesNow == PhMonoDepthValues::Metres
                    ? std::shared_ptr<const PhImage>(raw)
                    : phDepthFromRelative(*raw, nearNow, farNow);
    out.color = frame->image->format() == PhPixelFormat::RGB8
                    ? frame->image
                    : PhImageOps::convert(*frame->image, PhPixelFormat::RGB8);
    if (valuesNow == PhMonoDepthValues::Relative) {
      out.minRange = nearNow;
      out.maxRange = farNow;
    }
    depth->setToDevice(camera->toDevice());
    depth->publish(std::move(out));

    const float seconds =
        std::chrono::duration<float>(std::chrono::steady_clock::now() - began)
            .count();
    if (seconds > 0.0f) {
      const float before = rate.load();
      rate.store(before > 0.0f ? 0.9f * before + 0.1f / seconds
                               : 1.0f / seconds);
    }
    owner->setStreaming(true);
    owner->statusReporter().report(PhDiagnostic::ok("Estimating depth."));
  }
  owner->setStreaming(false);
}

PhMonoDepthResource::PhMonoDepthResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->depth});
}

PhMonoDepthResource::~PhMonoDepthResource() { stopWorker(); }

void PhMonoDepthResource::onEnable() {
  startWorker(
      "Monocular Depth", [this](std::stop_token stop) { _impl->run(stop); },
      PhThread::Priority::Normal);
}

void PhMonoDepthResource::onDisable() { stopWorker(); }

PhRef<PhSensorSourceResource> PhMonoDepthResource::source() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->source.shared();
}

void PhMonoDepthResource::setSource(PhRef<PhSensorSourceResource> source) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->source = source.get() == this ? nullptr : source.shared();
  }
  notifyPropertyChanged("source");
}

const std::string &PhMonoDepthResource::sensor() const { return _impl->sensor; }

void PhMonoDepthResource::setSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->sensor = name;
  }
  notifyPropertyChanged("sensor");
}

std::string PhMonoDepthResource::sensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = _impl->source.get();
  return device ? device->getSensorListStr(PhCameraFrame::kKind)
                : std::string();
}

PhRef<PhModelResource> PhMonoDepthResource::model() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->model.shared();
}

void PhMonoDepthResource::setModel(PhRef<PhModelResource> model) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->model = model.shared();
  }
  notifyPropertyChanged("model");
}

float PhMonoDepthResource::rate() const { return _impl->rate.load(); }

#define PH_MONO_VALUE(Type, Name, member, property, value)                     \
  Type PhMonoDepthResource::member() const {                                   \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhMonoDepthResource::set##Name(Type given) {                            \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = value;                                                   \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }
PH_MONO_VALUE(PhMonoDepthValues, Values, values, "values", given)
PH_MONO_VALUE(int, InputSize, inputSize, "inputSize",
              std::clamp(given, 0, 2048))
PH_MONO_VALUE(float, NearDepth, nearDepth, "near", std::max(given, 0.01f))
PH_MONO_VALUE(float, FarDepth, farDepth, "far", std::max(given, 0.02f))
PH_MONO_VALUE(float, FieldOfView, fieldOfView, "fieldOfView",
              std::clamp(given, 1.0f, 179.0f))
PH_MONO_VALUE(float, TrainedFieldOfView, trainedFieldOfView,
              "trainedFieldOfView", std::clamp(given, 0.0f, 179.0f))
#undef PH_MONO_VALUE

#define PH_MONO_PROPERTY(name, Name)                                           \
  property(#name, &PhMonoDepthResource::name, &PhMonoDepthResource::set##Name)

PH_REGISTRATION {
  PhEnum<PhMonoDepthValues>("MonoDepthValues")
      .module("Resource")
      .value("Relative", PhMonoDepthValues::Relative)
      .value("Metres", PhMonoDepthValues::Metres);

  PhType<PhMonoDepthResource>("MonoDepthResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcessorResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "camera")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Monocular Depth"))
      .type_meta(PhMeta::Description,
                 "An ordinary camera as a depth camera: depth from each "
                 "picture by a model (Depth Anything V2), published as a "
                 "depth camera's.")
      .method("sensorListStr", &PhMonoDepthResource::sensorListStr)
      .PH_MONO_PROPERTY(source, Source)
      .meta(PhMeta::Description, "The camera whose pictures are looked at.")
      .property(
          "sensor", [](const PhMonoDepthResource &r) { return r.sensor(); },
          [](PhMonoDepthResource &r, const std::string &v) { r.setSensor(v); })
      .meta("options_method", "sensorListStr")
      .meta(PhMeta::Description,
            "Which of the source's cameras, by name. Empty is its first.")
      .PH_MONO_PROPERTY(model, Model)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The depth model (.onnx): Depth Anything V2, relative or metric, "
            "as Hugging Face exports it.")
      .PH_MONO_PROPERTY(values, Values)
      .meta(PhMeta::Description,
            "What the model gives. Relative: nearer and farther only "
            "(Depth Anything V2), spread from Near to Far. Metres: depth as "
            "it is (Depth Anything V2 Metric).")
      .PH_MONO_PROPERTY(inputSize, InputSize)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2048)
      .meta(PhMeta::Description,
            "The side the picture is fitted to for a model of a free size "
            "(0: 518, what it was trained at). Larger is finer and slower.")
      .property("near", &PhMonoDepthResource::nearDepth,
                &PhMonoDepthResource::setNearDepth)
      .meta(PhMeta::Min, 0.01f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description,
            "Relative: where the nearest of the picture is put, metres.")
      .property("far", &PhMonoDepthResource::farDepth,
                &PhMonoDepthResource::setFarDepth)
      .meta(PhMeta::Min, 0.02f)
      .meta(PhMeta::Step, 0.5f)
      .meta(PhMeta::Description,
            "Relative: where the farthest of the picture is put, metres.")
      .PH_MONO_PROPERTY(fieldOfView, FieldOfView)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::Max, 179.0f)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "For a camera that does not say its lens: how many degrees it "
            "sees up and down.")
      .PH_MONO_PROPERTY(trainedFieldOfView, TrainedFieldOfView)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 179.0f)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Metres: how many degrees across the model's training pictures "
            "saw (about 60 for the indoor models), so its depth is scaled "
            "for this camera: a wider lens otherwise reads as farther. 0 "
            "takes the depth as it is.")
      .readonly_property("rate", &PhMonoDepthResource::rate)
      .meta(PhMeta::Description, "Pictures made depth a second.");
}
