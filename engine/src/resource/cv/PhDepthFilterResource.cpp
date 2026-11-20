#include "resource/cv/PhDepthFilterResource.hpp"

#include "cv/PhDepthFilter.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <chrono>
#include <mutex>

struct PhDepthFilterResource::Impl {
  PhDepthFilterResource *owner = nullptr;
  std::shared_ptr<PhDepthSensor> depth =
      std::make_shared<PhDepthSensor>("Depth");

  mutable std::mutex mutex;
  PhRef<PhSensorSourceResource> source;
  std::string sensor;
  PhDepthFilterOptions options;

  void run(std::stop_token stop);
};

void PhDepthFilterResource::Impl::run(std::stop_token stop) {
  PhDepthFilter filter;
  std::shared_ptr<PhDepthSensor> from;
  uint64_t seen = 0;
  while (!stop.stop_requested()) {
    std::shared_ptr<PhDepthSensor> input;
    PhDepthFilterOptions settings;
    {
      std::lock_guard lock(mutex);
      if (auto *device = source.get())
        input = device->find<PhDepthSensor>(sensor);
      settings = options;
    }
    if (input != from) {
      // Another camera: its frames have nothing to do with the held ones.
      from = input;
      filter.reset();
      seen = 0;
    }
    if (!input) {
      owner->status().report(PhDiagnostic::info("Choose a depth camera."));
      owner->setStreaming(false);
      owner->waitWorker(stop, std::chrono::milliseconds(100));
      continue;
    }
    const uint64_t count = input->frameCount();
    const auto frame = input->latest();
    if (count == seen || !frame || !frame->depth) {
      owner->waitWorker(stop, std::chrono::milliseconds(2));
      continue;
    }
    seen = count;
    PhDepthFrame filtered = *frame;
    filtered.depth = filter.filter(*frame->depth, settings);
    if (!filtered.depth) {
      owner->status().report(
          PhDiagnostic::error("The depth is not R32F metres."));
      continue;
    }
    depth->setToDevice(input->toDevice());
    depth->publish(std::move(filtered));
    owner->setStreaming(true);
    owner->status().report(PhDiagnostic::ok("Filtering."));
  }
  owner->setStreaming(false);
}

PhDepthFilterResource::PhDepthFilterResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->depth});
}

PhDepthFilterResource::~PhDepthFilterResource() { stopWorker(); }

void PhDepthFilterResource::onEnable() {
  startWorker(
      "Depth Filter", [this](std::stop_token stop) { _impl->run(stop); },
      PhThread::Priority::Normal);
}

void PhDepthFilterResource::onDisable() { stopWorker(); }

PhRef<PhSensorSourceResource> PhDepthFilterResource::getSource() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->source.shared();
}

void PhDepthFilterResource::setSource(PhRef<PhSensorSourceResource> source) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->source = source.get() == this ? nullptr : source.shared();
  }
  notifyPropertyChanged("source");
}

const std::string &PhDepthFilterResource::getSensor() const {
  return _impl->sensor;
}

void PhDepthFilterResource::setSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->sensor = name;
  }
  notifyPropertyChanged("sensor");
}

std::string PhDepthFilterResource::getSensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = _impl->source.get();
  return device ? device->getSensorListStr(PhDepthFrame::kKind) : std::string();
}

#define PH_DEPTH_FILTER_VALUE(Type, Name, member, property, value)             \
  Type PhDepthFilterResource::get##Name() const {                              \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->options.member;                                              \
  }                                                                            \
  void PhDepthFilterResource::set##Name(Type given) {                          \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->options.member = value;                                           \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }

PH_DEPTH_FILTER_VALUE(int, MinSupport, minSupport, "minSupport",
                      std::clamp(given, 0, 8))
PH_DEPTH_FILTER_VALUE(float, EdgeTolerance, edgeTolerance, "edgeTolerance",
                      std::max(given, 0.0f))
PH_DEPTH_FILTER_VALUE(float, Smoothing, smoothing, "smoothing",
                      std::clamp(given, 0.01f, 1.0f))
PH_DEPTH_FILTER_VALUE(float, MotionTolerance, motionTolerance,
                      "motionTolerance", std::max(given, 0.0f))
PH_DEPTH_FILTER_VALUE(int, HoldFrames, holdFrames, "holdFrames",
                      std::clamp(given, 0, 255))
#undef PH_DEPTH_FILTER_VALUE

#define PH_DEPTH_FILTER_PROPERTY(name, Name)                                   \
  property(name, &PhDepthFilterResource::get##Name,                            \
           &PhDepthFilterResource::set##Name)

PH_REGISTRATION {
  PhType<PhDepthFilterResource>("DepthFilterResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcessorResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "filter")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Depth Filter"))
      .type_meta(PhMeta::Description,
                 "A depth camera's depth cleaned so its points hold still: "
                 "readings hanging between surfaces dropped, the rest "
                 "smoothed over time, dropouts held for a few frames.")
      .method("getSensorListStr", &PhDepthFilterResource::getSensorListStr)
      .PH_DEPTH_FILTER_PROPERTY("source", Source)
      .meta(PhMeta::Description, "The depth camera whose depth is cleaned.")
      .property(
          "sensor",
          [](const PhDepthFilterResource &r) { return r.getSensor(); },
          [](PhDepthFilterResource &r, const std::string &v) {
            r.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description,
            "Which of the source's depth sensors, by name. Empty is its "
            "first.")
      .PH_DEPTH_FILTER_PROPERTY("minSupport", MinSupport)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 8)
      .meta(PhMeta::Description,
            "How many of a reading's 8 neighbours must be near it for it to "
            "stay. Readings between a near and a far surface agree with "
            "neither and go. 0 keeps every reading.")
      .PH_DEPTH_FILTER_PROPERTY("edgeTolerance", EdgeTolerance)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.005f)
      .meta(PhMeta::Description,
            "How near a neighbour must be to count, as a fraction of the "
            "depth: 0.03 is 3 cm at a metre.")
      .PH_DEPTH_FILTER_PROPERTY("smoothing", Smoothing)
      .meta(PhMeta::Min, 0.01f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::Step, 0.05f)
      .meta(PhMeta::Description,
            "How much of each new reading is taken: 1 is the reading as it "
            "is, smaller is steadier.")
      .PH_DEPTH_FILTER_PROPERTY("motionTolerance", MotionTolerance)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.005f)
      .meta(PhMeta::Description,
            "A reading further than this from the held one, as a fraction of "
            "the depth, is something that moved and is taken at once.")
      .PH_DEPTH_FILTER_PROPERTY("holdFrames", HoldFrames)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 30)
      .meta(PhMeta::Description,
            "For how many frames a pixel that loses its reading keeps the "
            "last one. 0 shows a dropout at once.");
}
