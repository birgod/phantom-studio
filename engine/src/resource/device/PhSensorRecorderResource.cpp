#include "resource/device/PhSensorRecorderResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhDateTime.hpp"
#include "core/PhLease.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhString.hpp"
#include "device/sensor/PhSensorRecording.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <mutex>
#include <set>
#include <string_view>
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
  std::string only;
  std::string lastTake;
  PhStatus status;

  double keeps = 0.0;
  double keepsAtMost = 512.0;
  PhSensorRecordingMemory memory;

  // Touched only where the resource is edited.
  PhLease<PhSensorSourceResource> use;
  std::jthread worker;
  PhLease<PhSensorSourceResource> keeperUse;
  std::jthread keeper;
  std::jthread capturer;
  std::atomic<bool> isCapturing{false};

  std::atomic<bool> isTaking{false}; // a recording is told of before all else
  std::string wrote;                 // the last capture, said before the rest

  void say(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }

  // The file for a take of `device`, named after the time.
  static std::string nameFor(const PhSensorSourceResource &device) {
    // PhDateTime, not std::chrono's time zones: Apple's libc++ has none.
    const PhDateTime now = PhDateTime::now();
    return std::format(
        "project://recordings/{} {:04}-{:02}-{:02} {:02}-{:02}-{:02}.mcap",
        fileNameOf(device.name()), now.year(), now.month(), now.day(),
        now.hour(), now.minute(), now.second());
  }

  // The sensors of `of` that are to be recorded.
  std::vector<std::shared_ptr<PhSensor>>
  wanted(const PhSensorSourceResource &of) const {
    std::string names;
    {
      std::lock_guard lock(mutex);
      names = only;
    }
    auto sensors = of.sensors();
    const auto wants = PhString::split(names, ',');
    if (std::ranges::all_of(wants, [](std::string_view name) {
          return PhString::trim(name).empty();
        }))
      return sensors;
    std::erase_if(sensors, [&](const std::shared_ptr<PhSensor> &sensor) {
      return std::ranges::none_of(wants, [&](std::string_view name) {
        return PhString::toLower(PhString::trim(name)) ==
               PhString::toLower(sensor->name());
      });
    });
    return sensors;
  }

  void wroteTake(const std::filesystem::path &file) {
    {
      std::lock_guard lock(mutex);
      lastTake = PhFilePath::shorten(PhFilePath::toUtf8(file));
    }
    owner->notifyPropertyChanged("lastTake");
  }

  void keep(std::stop_token stop, std::shared_ptr<PhSensorSourceResource> of) {
    PhThread::setCurrentThreadName("SensorMemory");
    auto lastReport = Clock::now() - kBetweenReports;
    while (!stop.stop_requested()) {
      for (const auto &sensor : wanted(*of))
        memory.record(*sensor);
      if (Clock::now() - lastReport >= kBetweenReports) {
        lastReport = Clock::now();
        sayKept();
      }
      std::this_thread::sleep_for(kBetweenLooks);
    }
  }

  // Said before what is remembered, until there is something else to say.
  void note(std::string text) {
    {
      std::lock_guard lock(mutex);
      wrote = std::move(text);
    }
    sayKept();
  }

  // Where the resource is edited: from now on, when it is asked to.
  void startKeeping();
  void stopKeeping();

  void sayKept() {
    if (isTaking)
      return;
    const auto counts = memory.counts();
    std::string text;
    {
      std::lock_guard lock(mutex);
      text = wrote;
    }
    if (counts.messages == 0)
      text += "Remembering: waiting for the device.";
    else
      text +=
          std::format("Remembering the last {:.0f} s: {} samples, {}.",
                      counts.seconds, counts.messages, sizeText(counts.bytes));
    if (counts.isCut)
      text += " There is no room for more: raise keepsAtMost to go further "
              "back.";
    say(PhDiagnostic::ok(text));
  }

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
      for (const auto &sensor : wanted(*recorded)) {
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
    for (const auto &sensor : wanted(*recorded))
      writer.record(*sensor);
    writer.endTake();
    writer.close();
    wroteTake(file);
    const std::string text =
        std::format("Wrote {}. {}", PhFilePath::toUtf8(file.filename()),
                    report(writer, recording, left, true));
    {
      std::lock_guard lock(mutex);
      wrote = text + " ";
    }
    say(PhDiagnostic::ok(text));
  }

  static std::string report(const PhSensorRecordingWriter &writer,
                            int recording, const std::set<std::string> &left,
                            bool done) {
    const auto counts = writer.counts();
    std::string text;
    if (!done && recording == 0 && left.empty())
      text = "Recording: the device has no such sensor.";
    else if (!done && recording == 0)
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

void PhSensorRecorderResource::Impl::startKeeping() {
  std::shared_ptr<PhSensorSourceResource> of;
  {
    std::lock_guard lock(mutex);
    memory.setLimits(keeps, static_cast<uint64_t>(keepsAtMost * 1024 * 1024));
    if (keeps > 0.0)
      of = device;
  }
  if (!of || keeper.joinable())
    return;
  keeperUse = PhLease(of);
  keeper = std::jthread([this, of](std::stop_token stop) { keep(stop, of); });
}

void PhSensorRecorderResource::Impl::stopKeeping() {
  if (!keeper.joinable())
    return;
  keeper.request_stop();
  keeper.join();
  keeper = {};
  keeperUse.reset();
  memory.clear();
  {
    std::lock_guard lock(mutex);
    wrote.clear();
  }
  if (!isTaking)
    say(PhDiagnostic::info("Choose a device, then record."));
}

PhSensorRecorderResource::PhSensorRecorderResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->status.setOwner(this);
  _impl->status.info("Choose a device, then record.");
  _impl->owner = this;
}

PhSensorRecorderResource::~PhSensorRecorderResource() {
  stopRecording();
  _impl->stopKeeping();
  if (_impl->capturer.joinable())
    _impl->capturer.join();
}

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
  _impl->stopKeeping();
  _impl->startKeeping();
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

const std::string &PhSensorRecorderResource::only() const {
  return _impl->only;
}
void PhSensorRecorderResource::setOnly(const std::string &names) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->only == names)
      return;
    _impl->only = names;
  }
  notifyPropertyChanged("only");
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
  // It may be writing to the same file.
  if (_impl->capturer.joinable())
    _impl->capturer.join();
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
  if (path.empty())
    path = Impl::nameFor(*device);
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
  for (const auto &sensor : _impl->wanted(*device))
    writer->record(*sensor);
  _impl->isTaking = true;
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
  _impl->isTaking = false;
  _impl->use.reset();
  notifyPropertyChanged("recording");
}

double PhSensorRecorderResource::keeps() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->keeps;
}
void PhSensorRecorderResource::setKeeps(double seconds) {
  seconds = std::isfinite(seconds) ? std::clamp(seconds, 0.0, 3600.0) : 0.0;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->keeps == seconds)
      return;
    _impl->keeps = seconds;
  }
  if (seconds == 0.0)
    _impl->stopKeeping();
  _impl->startKeeping();
  notifyPropertyChanged("keeps");
}

double PhSensorRecorderResource::keepsAtMost() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->keepsAtMost;
}
void PhSensorRecorderResource::setKeepsAtMost(double megabytes) {
  if (!std::isfinite(megabytes))
    return;
  megabytes = std::clamp(megabytes, 1.0, 65536.0);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->keepsAtMost == megabytes)
      return;
    _impl->keepsAtMost = megabytes;
  }
  _impl->startKeeping();
  notifyPropertyChanged("keepsAtMost");
}

void PhSensorRecorderResource::capture() {
  const auto device = _impl->keeperUse.shared();
  if (!device) {
    _impl->say(PhDiagnostic::info(
        "Nothing is remembered: choose a device, and how many seconds of it "
        "to keep."));
    return;
  }
  if (_impl->isCapturing) {
    _impl->note("The last capture is still being written. ");
    return;
  }
  // What came since the thread last looked is in it too.
  for (const auto &sensor : _impl->wanted(*device))
    _impl->memory.record(*sensor);
  auto take = _impl->memory.take();
  if (!take) {
    _impl->note("Nothing came to capture. ");
    return;
  }
  // Not over the one that is being recorded.
  const bool isNamedHere = path().empty() || isRecording();
  std::filesystem::path file =
      PhFilePath::resolve(isNamedHere ? Impl::nameFor(*device) : path());
  // Two within a second, or one beside a recording begun in it.
  if (isNamedHere) {
    const std::string stem = PhFilePath::toUtf8(file.stem());
    std::error_code ignored;
    for (int n = 2; std::filesystem::exists(file, ignored); ++n)
      file.replace_filename(
          PhFilePath::fromUtf8(std::format("{} {}.mcap", stem, n)));
  }
  const PhTypeInfo *type = device->typeInfo();
  if (_impl->capturer.joinable())
    _impl->capturer.join();
  _impl->isCapturing = true;
  _impl->capturer = std::jthread(
      [impl = _impl.get(), take = std::move(take), file,
       typeName = type ? type->name() : std::string(), name = device->name()] {
        PhThread::setCurrentThreadName("SensorCapture");
        std::string error;
        if (take->write(file, typeName, name, error)) {
          const auto counts = take->counts();
          impl->note(std::format("Wrote {}: {:.1f} s, {} samples. ",
                                 PhFilePath::toUtf8(file.filename()),
                                 counts.seconds, counts.messages));
          impl->isCapturing = false;
          impl->wroteTake(file);
        } else {
          PH_LOG_ERROR("Sensor Recorder: {}", error);
          impl->note(error + " ");
          impl->isCapturing = false;
        }
      });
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
      .property("only", &PhSensorRecorderResource::only,
                &PhSensorRecorderResource::setOnly)
      .meta(PhMeta::Description,
            "The sensors to record, by name and separated by commas, such as "
            "\"Color, Imu\". Empty records all the device has: pictures make "
            "a take large.")
      .property("recording", &PhSensorRecorderResource::isRecording,
                &PhSensorRecorderResource::setRecording)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "On starts a take; off writes it.")
      .method("startRecording", &PhSensorRecorderResource::startRecording)
      .meta(PhMeta::AssetAction, "Record")
      .method("stopRecording", &PhSensorRecorderResource::stopRecording)
      .meta(PhMeta::AssetAction, "Stop Recording")
      .property("keeps", &PhSensorRecorderResource::keeps,
                &PhSensorRecorderResource::setKeeps)
      .meta(PhMeta::Description,
            "Seconds of what the device says that are remembered, for capture "
            "to write though nobody was recording. The device runs all the "
            "while. 0 remembers nothing.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 3600.0)
      .meta(PhMeta::Step, 1.0)
      .property("keepsAtMost", &PhSensorRecorderResource::keepsAtMost,
                &PhSensorRecorderResource::setKeepsAtMost)
      .meta(PhMeta::Description,
            "How much memory that may take: pictures and clouds of points fill "
            "it long before the seconds are over. The status says so.")
      .meta(PhMeta::Unit, "MB")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 65536.0)
      .meta(PhMeta::Step, 64.0)
      .method("capture", &PhSensorRecorderResource::capture)
      .meta(PhMeta::AssetAction, "Capture What Came")
      .readOnlyProperty("lastTake", &PhSensorRecorderResource::lastTake)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The take last written: what a Sensor Playback plays.")
      .readOnlyProperty("status", &PhSensorRecorderResource::status)
      .meta(PhMeta::Transient);
}
