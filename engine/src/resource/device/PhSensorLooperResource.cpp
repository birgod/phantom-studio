#include "resource/device/PhSensorLooperResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhLease.hpp"
#include "core/PhObjectMeta.hpp"
#include "device/sensor/PhSensorRecording.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorPlaybackResource.hpp"
#include "resource/device/PhSensorRecorderResource.hpp"

#include <atomic>
#include <format>
#include <mutex>
#include <thread>
#include <utility>

struct PhSensorLooperResource::Impl {
  enum class State { Live, Recording, Playing };

  PhSensorLooperResource *owner = nullptr;
  PhSensorRecorderResource recorder;
  std::shared_ptr<PhSensorPlaybackResource> playback =
      std::make_shared<PhSensorPlaybackResource>();
  std::atomic<State> state{State::Live};

  mutable std::mutex mutex; // what the driver reads as well
  std::shared_ptr<PhSensorSourceResource> device;
  PhDiagnostic note; // why it is live, when something else was asked for

  // Touched only where the asset is edited.
  std::string take;
  PhSignal<PhPropertyChangeEvent>::ConnectionId deviceChanges = 0;
  bool inUse = false;
  PhLease<PhSensorPlaybackResource> playing;

  std::shared_ptr<PhSensorSourceResource> source() const {
    std::lock_guard lock(mutex);
    return device;
  }

  void setNote(PhDiagnostic diagnostic) {
    std::lock_guard lock(mutex);
    note = std::move(diagnostic);
  }

  PhDiagnostic status() const {
    if (state == State::Recording)
      return recorder.status();
    if (state == State::Playing)
      return playback->status();
    std::lock_guard lock(mutex);
    if (!note.message.empty())
      return note;
    if (!device)
      return PhDiagnostic::info("Choose a device.");
    if (PhDiagnostic its = device->status();
        its.severity == PhSeverity::Warning ||
        its.severity == PhSeverity::Error)
      return its;
    return PhDiagnostic::ok("Live: record to loop it.");
  }

  // What is offered is that of the state.
  void offer() {
    const bool plays = state == State::Playing;
    const auto live = source();
    if (plays)
      owner->setSensors(playback->sensors());
    else
      owner->setSensors(live ? live->sensors()
                             : std::vector<std::shared_ptr<PhSensor>>());
    if (plays && inUse && !playing)
      playing = PhLease(playback);
    else if (!plays || !inUse)
      playing.reset();
    owner->statusReporter().report(status());
  }

  void change(State to) {
    const State from = state.exchange(to);
    // Whoever follows the take is told of who is there now by the device; one
    // that never said anything says that nobody is.
    if (from == State::Playing && to != State::Playing)
      if (const auto live = source())
        for (const auto &sensor : live->sensors())
          if (const auto codec = phSensorRecordingCodec(sensor->kind());
              codec && sensor->frameCount() == 0)
            codec->rest(*sensor);
    offer();
    if ((from == State::Recording) != (to == State::Recording))
      owner->notifyPropertyChanged("recording");
    if ((from == State::Playing) != (to == State::Playing))
      owner->notifyPropertyChanged("playing");
  }

  // False when there is nothing in it.
  bool finishRecording() {
    recorder.stopRecording();
    take = recorder.lastTake();
    playback->setPath(take);
    owner->notifyPropertyChanged("take");
    owner->notifyPropertyChanged("duration");
    const bool any = playback->duration() > 0.0f;
    if (!any)
      setNote(PhDiagnostic::warning(
          "Nothing was recorded: the device sent nothing meanwhile."));
    return any;
  }
};

namespace {

// Nothing is opened: it says how that which is handed on is doing.
class LooperDriver final : public PhSensorSourceResource::Driver {
public:
  LooperDriver(const PhSensorLooperResource::Impl &impl, PhStatus &status)
      : _impl(impl), _status(status) {}

  bool streams() const override {
    if (_impl.state == PhSensorLooperResource::Impl::State::Playing)
      return _impl.playback->isStreaming();
    const auto device = _impl.source();
    return device && device->isStreaming();
  }

  bool pump(std::chrono::milliseconds) override {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    _status.report(_impl.status());
    return true;
  }

private:
  const PhSensorLooperResource::Impl &_impl;
  PhStatus &_status;
};

} // namespace

PhSensorLooperResource::PhSensorLooperResource()
    : _impl(std::make_unique<Impl>()) {
  _impl->owner = this;
  // Not the ids the device has now: a finger down as the take ends is not the
  // one at its start.
  _impl->playback->setFirstRound(1);
  statusReporter().report(_impl->status());
}

PhSensorLooperResource::~PhSensorLooperResource() {
  if (const auto device = _impl->source())
    device->propertyChanged().disconnect(_impl->deviceChanges);
  _impl->recorder.stopRecording();
  stopDriver();
  _impl->playing.reset();
}

PhRef<PhSensorSourceResource> PhSensorLooperResource::device() const {
  return _impl->source();
}
void PhSensorLooperResource::setDevice(PhRef<PhSensorSourceResource> device) {
  const auto before = _impl->source();
  const auto after = device.shared();
  if (before == after || after.get() == this)
    return;
  play(); // a take is of one device
  if (before)
    before->propertyChanged().disconnect(_impl->deviceChanges);
  {
    std::lock_guard lock(_impl->mutex);
    _impl->device = after;
    _impl->note = {};
  }
  _impl->deviceChanges =
      after ? after->propertyChanged().connect(
                  [this](const PhPropertyChangeEvent &event) {
                    if (event.propertyPath == "sensorNames" && !isPlaying())
                      _impl->offer();
                  })
            : 0;
  _impl->recorder.setDevice(after);
  _impl->offer();
  notifyPropertyChanged("device");
}

const std::string &PhSensorLooperResource::path() const {
  return _impl->recorder.path();
}
void PhSensorLooperResource::setPath(const std::string &path) {
  _impl->recorder.setPath(path);
  notifyPropertyChanged("path");
}

const std::string &PhSensorLooperResource::take() const { return _impl->take; }
void PhSensorLooperResource::setTake(const std::string &take) {
  if (_impl->take == take || isRecording())
    return;
  _impl->take = take;
  _impl->playback->setPath(take);
  if (take.empty())
    goLive();
  else
    _impl->offer();
  notifyPropertyChanged("take");
  notifyPropertyChanged("duration");
}

float PhSensorLooperResource::rate() const { return _impl->playback->rate(); }
void PhSensorLooperResource::setRate(float rate) {
  _impl->playback->setRate(rate);
  notifyPropertyChanged("rate");
}

bool PhSensorLooperResource::isRecording() const {
  return _impl->state == Impl::State::Recording;
}
void PhSensorLooperResource::setRecording(bool recording) {
  if (recording)
    record();
  else if (isRecording())
    play();
}
bool PhSensorLooperResource::isPlaying() const {
  return _impl->state == Impl::State::Playing;
}
void PhSensorLooperResource::setPlaying(bool playing) {
  if (playing && !isPlaying()) {
    play();
    if (!isPlaying() && !_impl->take.empty())
      _impl->change(Impl::State::Playing);
  } else if (!playing && isPlaying()) {
    goLive();
  }
}

void PhSensorLooperResource::press() { isRecording() ? play() : record(); }

void PhSensorLooperResource::record() {
  if (isRecording())
    return;
  const Impl::State before = _impl->state;
  _impl->setNote({});
  // The file may be the one that is played: let go of before it is written.
  _impl->change(Impl::State::Live);
  _impl->playback->setPath({});
  _impl->recorder.startRecording();
  if (_impl->recorder.isRecording()) {
    enable(); // to say how it is getting on, whether or not anybody reads it
    _impl->change(Impl::State::Recording);
    return;
  }
  _impl->playback->setPath(_impl->take);
  _impl->setNote(_impl->recorder.status());
  _impl->change(before);
}

void PhSensorLooperResource::play() {
  if (isRecording()) {
    _impl->setNote({});
    const bool any = _impl->finishRecording();
    _impl->change(any ? Impl::State::Playing : Impl::State::Live);
    disable();
    statusReporter().report(_impl->status()); // rather than "Not in use."
  } else if (!_impl->take.empty() && !isPlaying()) {
    _impl->setNote({});
    _impl->change(Impl::State::Playing);
  }
}

void PhSensorLooperResource::goLive() {
  _impl->setNote({});
  const bool recorded = isRecording();
  if (recorded)
    _impl->finishRecording();
  _impl->change(Impl::State::Live);
  if (recorded)
    disable();
}

float PhSensorLooperResource::duration() const {
  return _impl->playback->duration();
}
float PhSensorLooperResource::position() const {
  return _impl->playback->position();
}

std::unique_ptr<PhSensorSourceResource::Driver>
PhSensorLooperResource::openDriver(std::string &) {
  return std::make_unique<LooperDriver>(*_impl, statusReporter());
}

void PhSensorLooperResource::onEnable() {
  _impl->inUse = true;
  _impl->offer();
  PhProcessorResource::onEnable();
}

void PhSensorLooperResource::onDisable() {
  PhProcessorResource::onDisable();
  _impl->inUse = false;
  _impl->playing.reset();
}

PH_REGISTRATION {
  using L = PhSensorLooperResource;
  PhType<L>("SensorLooperResource")
      .module("Resource")
      .constructor<>()
      .base<PhProcessorResource>()
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::AssetIcon, "repeat")
      .typeMeta(PhMeta::Label, "Sensor Looper")
      .typeMeta(PhMeta::Description,
                "Hands a device on, and plays what was recorded of it round "
                "and round in its place: choose it wherever the device would "
                "be.")
      .property("device", &L::device, &L::setDevice)
      .meta(PhMeta::Description,
            "What is recorded: fingers, people, a Graph Values, a scanner.")
      .property("path", &L::path, &L::setPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "MCAP (*.mcap)")
      .meta(PhMeta::Description,
            "The file to record to (project:// works); it is overwritten. "
            "Empty names a new one in the project's recordings folder each "
            "time.")
      .property("take", &L::take, &L::setTake)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "MCAP (*.mcap)")
      .meta(PhMeta::Description,
            "The recording that is played: the last one made, or another.")
      .property("playing", &L::isPlaying, &L::setPlaying)
      .meta(PhMeta::Description,
            "On plays the take, off is the device itself. Saved on, the take "
            "plays as soon as it is used.")
      .property("rate", &L::rate, &L::setRate)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "How fast it plays: 1 is as recorded.")
      .property("recording", &L::isRecording, &L::setRecording)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "On starts a take; off plays it.")
      .method("press", &L::press)
      .meta(PhMeta::Description,
            "A looper's one pedal: records, then plays what was recorded, "
            "then records anew.")
      .method("record", &L::record)
      .meta(PhMeta::AssetAction, "Record")
      .method("play", &L::play)
      .meta(PhMeta::AssetAction, "Play")
      .method("goLive", &L::goLive)
      .meta(PhMeta::AssetAction, "Live")
      .readOnlyProperty("duration", &L::duration)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Seconds the take lasts.")
      .readOnlyProperty("position", &L::position)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false);
}
