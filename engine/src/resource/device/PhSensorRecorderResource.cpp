#include "resource/device/PhSensorRecorderResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhDateTime.hpp"
#include "core/PhLease.hpp"
#include "core/PhObjectMeta.hpp"
#include "device/sensor/PhSensorRecording.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"

#include <chrono>
#include <format>
#include <mutex>
#include <set>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kBetweenLooks = std::chrono::milliseconds(2);
constexpr auto kBetweenReports = std::chrono::milliseconds(500);

std::string sizeText(uint64_t bytes) {
  if (bytes >= 1024 * 1024)
    return std::format("{:.1f} MB", static_cast<double>(bytes) / (1024 * 1024));
  return std::format("{:.0f} KB", static_cast<double>(bytes) / 1024);
}

std::string fileNameOf(std::string name) {
  for (char &c : name)
    if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' ||
        c == '<' || c == '>' || c == '|')
      c = '_';
  return name.empty() ? std::string("Device") : name;
}

} // namespace

struct PhSensorRecorderResource::Impl {
  PhSensorRecorderResource *owner = nullptr;

  mutable std::mutex mutex;
  std::shared_ptr<PhSensorSourceResource> device;
  std::string path;
  std::string lastTake;
  PhStatus status;

  // Touched only where the resource is edited.
  PhLease<PhSensorSourceResource> use;
  std::jthread worker;

  void say(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }

  void run(std::stop_token stop,
           std::shared_ptr<PhSensorSourceResource> recorded,
           std::filesystem::path file,
           std::unique_ptr<PhSensorRecordingWriter> taken) {
    PhThread::setCurrentThreadName("SensorRecorder");
    PhSensorRecordingWriter &writer = *taken;
    std::set<std::string> left;
    auto lastReport = Clock::now() - kBetweenReports;
    int recording = 0;
    while (!stop.stop_requested()) {
      recording = 0;
      for (const auto &sensor : recorded->sensors()) {
        if (writer.record(*sensor))
          ++recording;
        else
          left.insert(sensor->kind());
      }
      if (Clock::now() - lastReport >= kBetweenReports) {
        lastReport = Clock::now();
        say(PhDiagnostic::ok(report(writer, recording, left, false)));
      }
      std::this_thread::sleep_for(kBetweenLooks);
    }
    // What came since it last looked: a finger let go of, at the very end.
    for (const auto &sensor : recorded->sensors())
      writer.record(*sensor);
    writer.endTake();
    writer.close();
    {
      std::lock_guard lock(mutex);
      lastTake = PhFilePath::shorten(PhFilePath::toUtf8(file));
    }
    owner->notifyPropertyChanged("lastTake");
    say(PhDiagnostic::ok(std::format("Wrote {}. {}",
                                     PhFilePath::toUtf8(file.filename()),
                                     report(writer, recording, left, true))));
  }

  static std::string report(const PhSensorRecordingWriter &writer,
                            int recording, const std::set<std::string> &left,
                            bool done) {
    const auto counts = writer.counts();
    std::string text;
    if (!done && recording == 0)
      text = "Nothing the device has can be recorded.";
    else if (!done && counts.messages == 0)
      text = "Recording: waiting for the device.";
    else
      text =
          std::format("{}{:.1f} s, {} samples, {}.", done ? "" : "Recording: ",
                      static_cast<double>(counts.lastNs - counts.firstNs) / 1e9,
                      counts.messages, sizeText(counts.written));
    if (counts.lost)
      text += std::format(" {} samples came too fast and were missed.",
                          counts.lost);
    if (!left.empty()) {
      std::string kinds;
      for (const std::string &kind : left)
        kinds += (kinds.empty() ? "" : ", ") + kind;
      text += std::format(" Not recorded: {} (no format for it).", kinds);
    }
    return text;
  }
};

PhSensorRecorderResource::PhSensorRecorderResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->status.setOwner(this);
  _impl->status.info("Choose a device, then record.");
  _impl->owner = this;
}

PhSensorRecorderResource::~PhSensorRecorderResource() { stopRecording(); }

PhRef<PhSensorSourceResource> PhSensorRecorderResource::device() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->device;
}
void PhSensorRecorderResource::setDevice(PhRef<PhSensorSourceResource> device) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->device == device.shared())
      return;
    _impl->device = device.shared();
  }
  // A take is of one device.
  stopRecording();
  notifyPropertyChanged("device");
}

const std::string &PhSensorRecorderResource::path() const {
  return _impl->path;
}
void PhSensorRecorderResource::setPath(const std::string &path) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->path = path;
  }
  notifyPropertyChanged("path");
}

bool PhSensorRecorderResource::isRecording() const {
  return _impl->worker.joinable();
}
void PhSensorRecorderResource::setRecording(bool recording) {
  recording ? startRecording() : stopRecording();
}

void PhSensorRecorderResource::startRecording() {
  if (isRecording())
    return;
  std::shared_ptr<PhSensorSourceResource> device;
  std::string path;
  {
    std::lock_guard lock(_impl->mutex);
    device = _impl->device;
    path = _impl->path;
  }
  if (!device) {
    _impl->say(PhDiagnostic::info("Choose the device to record."));
    return;
  }
  if (path.empty()) {
    // PhDateTime, not std::chrono's time zones: Apple's libc++ has none.
    const PhDateTime now = PhDateTime::now();
    path = std::format(
        "project://recordings/{} {:04}-{:02}-{:02} {:02}-{:02}-{:02}.mcap",
        fileNameOf(device->name()), now.year(), now.month(), now.day(),
        now.hour(), now.minute(), now.second());
  }
  const std::filesystem::path file = PhFilePath::resolve(path);
  auto writer = std::make_unique<PhSensorRecordingWriter>();
  std::string error;
  const PhTypeInfo *type = device->typeInfo();
  if (!writer->open(file, type ? type->name() : std::string(), device->name(),
                    error)) {
    _impl->say(PhDiagnostic::error(error));
    return;
  }
  _impl->use = PhLease(device);
  // The take starts now, not when its thread first looks: what the sensors
  // publish from here on is in it.
  for (const auto &sensor : device->sensors())
    writer->record(*sensor);
  _impl->say(PhDiagnostic::ok("Recording: starting."));
  _impl->worker =
      std::jthread([impl = _impl, device, file,
                    taken = std::move(writer)](std::stop_token stop) mutable {
        impl->run(stop, device, file, std::move(taken));
      });
  notifyPropertyChanged("recording");
}

void PhSensorRecorderResource::stopRecording() {
  if (!_impl->worker.joinable())
    return;
  _impl->worker.request_stop();
  _impl->worker.join();
  _impl->worker = {};
  _impl->use.reset();
  notifyPropertyChanged("recording");
}

std::string PhSensorRecorderResource::lastTake() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lastTake;
}

PhDiagnostic PhSensorRecorderResource::status() const {
  return _impl->status.get();
}

PH_REGISTRATION {
  PhType<PhSensorRecorderResource>("SensorRecorderResource")
      .module("Resource")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "player-record")
      .typeMeta(PhMeta::Label, "Sensor Recorder")
      .property("device", &PhSensorRecorderResource::device,
                &PhSensorRecorderResource::setDevice)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::Description,
            "The device to record. It runs while recording, whether or not "
            "anything else uses it.")
      .property("path", &PhSensorRecorderResource::path,
                &PhSensorRecorderResource::setPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "MCAP (*.mcap)")
      .meta(PhMeta::Description,
            "The file to write (project:// works); it is overwritten. Empty "
            "names a new one in the project's recordings folder each time.")
      .property("recording", &PhSensorRecorderResource::isRecording,
                &PhSensorRecorderResource::setRecording)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "On starts a take; off writes it.")
      .method("startRecording", &PhSensorRecorderResource::startRecording)
      .meta(PhMeta::AssetAction, "Record")
      .method("stopRecording", &PhSensorRecorderResource::stopRecording)
      .meta(PhMeta::AssetAction, "Stop Recording")
      .readOnlyProperty("lastTake", &PhSensorRecorderResource::lastTake)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The take last written: what a Sensor Playback plays.")
      .readOnlyProperty("status", &PhSensorRecorderResource::status)
      .meta(PhMeta::Transient);
}
