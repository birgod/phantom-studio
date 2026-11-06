#include "PhPcapRecorderNode.hpp"
#include "PhPcapDeviceList.hpp"
#include "PhPcapRecorder.hpp"
#include "PhPcapWriter.hpp"
#include <PhGraphPort.hpp>
#include <PhReflection.hpp>
#include <PhVariant.hpp>
#include <algorithm>
#include <chrono>

namespace {
// The status holds running counts: the panel need not be told of every packet.
constexpr auto kStatusInterval = std::chrono::milliseconds(250);
constexpr int kMegabyte = 1024 * 1024;
constexpr int kMostBufferMegabytes = 2047; // libpcap's size is an int of bytes

// Whether the pin has pulsed since `last`.
bool pulsed(PhGraphNode &node, const char *name, uint64_t &last) {
  auto *port = node.findInput(name);
  if (!port)
    return false;
  const uint64_t revision = port->revision();
  if (revision == 0 || revision == last)
    return false;
  last = revision;
  return true;
}
} // namespace

struct PhPcapRecorderNode::Impl {
  PhPcapRecorder recorder;
  PhPcapDeviceList devices;
  PhPcapRecorder::Settings settings;
  int bufferMegabytes = 64;
  bool recordOnStart = false;
  bool wasActive = false;

  uint64_t lastRecord = 0;
  uint64_t lastStop = 0;
  uint64_t lastChoices = 0;
  std::string lastStatus;
  std::chrono::steady_clock::time_point nextStatus{};

  Impl() {
    settings.filter = "udp";
    settings.snapLength = PhPcapWriter::kMaxSnapLength;
  }

  void start() {
    settings.bufferBytes = bufferMegabytes * kMegabyte;
    recorder.start(settings);
  }
};

PhPcapRecorderNode::PhPcapRecorderNode() : _impl(std::make_unique<Impl>()) {
  setName("Pcap Recorder");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("record");
  addExecInput("stop");
  addOutput("recording", "bool");
  addOutput("packets", "number");
  addOutput("lost", "number");
}

PhPcapRecorderNode::~PhPcapRecorderNode() = default;

PhPcapRecorder &PhPcapRecorderNode::recorder() { return _impl->recorder; }

std::string PhPcapRecorderNode::path() const { return _impl->settings.path; }
void PhPcapRecorderNode::setPath(const std::string &path) {
  if (_impl->settings.path == path)
    return;
  _impl->settings.path = path;
  notifyPropertyChanged("path");
}

std::string PhPcapRecorderNode::device() const {
  return _impl->settings.device;
}
void PhPcapRecorderNode::setDevice(const std::string &device) {
  if (_impl->settings.device == device)
    return;
  _impl->settings.device = device;
  notifyPropertyChanged("interface");
}

std::string PhPcapRecorderNode::deviceChoices() const {
  return _impl->devices.choices(_impl->settings.device);
}

std::string PhPcapRecorderNode::filter() const {
  return _impl->settings.filter;
}
void PhPcapRecorderNode::setFilter(const std::string &filter) {
  if (_impl->settings.filter == filter)
    return;
  _impl->settings.filter = filter;
  notifyPropertyChanged("filter");
}

int PhPcapRecorderNode::snapLength() const {
  return _impl->settings.snapLength;
}
void PhPcapRecorderNode::setSnapLength(int bytes) {
  const int kept = std::clamp(bytes, 64, int(PhPcapWriter::kMaxSnapLength));
  if (_impl->settings.snapLength == kept)
    return;
  _impl->settings.snapLength = kept;
  notifyPropertyChanged("snapLength");
}

bool PhPcapRecorderNode::promiscuous() const {
  return _impl->settings.promiscuous;
}
void PhPcapRecorderNode::setPromiscuous(bool promiscuous) {
  if (_impl->settings.promiscuous == promiscuous)
    return;
  _impl->settings.promiscuous = promiscuous;
  notifyPropertyChanged("promiscuous");
}

int PhPcapRecorderNode::bufferMegabytes() const {
  return _impl->bufferMegabytes;
}
void PhPcapRecorderNode::setBufferMegabytes(int megabytes) {
  const int kept = std::clamp(megabytes, 1, kMostBufferMegabytes);
  if (_impl->bufferMegabytes == kept)
    return;
  _impl->bufferMegabytes = kept;
  notifyPropertyChanged("bufferMegabytes");
}

bool PhPcapRecorderNode::recordOnStart() const { return _impl->recordOnStart; }
void PhPcapRecorderNode::setRecordOnStart(bool recordOnStart) {
  if (_impl->recordOnStart == recordOnStart)
    return;
  _impl->recordOnStart = recordOnStart;
  notifyPropertyChanged("recordOnStart");
}

bool PhPcapRecorderNode::recording() const {
  return _impl->recorder.isActive();
}
void PhPcapRecorderNode::setRecording(bool recording) {
  if (_impl->recorder.isActive() == recording)
    return;
  if (recording)
    _impl->start();
  else
    _impl->recorder.stop();
  notifyPropertyChanged("recording");
}

std::string PhPcapRecorderNode::lastFile() const {
  return _impl->recorder.file();
}
std::string PhPcapRecorderNode::status() const {
  return _impl->recorder.status();
}

// So the choices are ready by the time a panel shows them.
void PhPcapRecorderNode::onLoad() { _impl->devices.refresh(); }
void PhPcapRecorderNode::onUnload() { _impl->recorder.close(); }

void PhPcapRecorderNode::onStart() {
  if (_impl->recordOnStart)
    setRecording(true);
}

void PhPcapRecorderNode::onStop() { setRecording(false); }

void PhPcapRecorderNode::process() {
  Impl &impl = *_impl;
  // In that order, so a stop and a record pulsed together end up recording.
  if (pulsed(*this, "stop", impl.lastStop))
    setRecording(false);
  if (pulsed(*this, "record", impl.lastRecord))
    setRecording(true);

  const bool active = impl.recorder.isActive();
  if (auto *port = findOutput("recording"))
    port->setValue(PhVariant(active));
  if (auto *port = findOutput("packets"))
    port->setValue(PhVariant(double(impl.recorder.packets())));
  if (auto *port = findOutput("lost"))
    port->setValue(PhVariant(double(impl.recorder.dropped())));

  // It can end by itself: a failure, a full disk.
  if (active != impl.wasActive) {
    impl.wasActive = active;
    notifyPropertyChanged("recording");
  }
  if (const uint64_t revision = impl.devices.revision();
      revision != impl.lastChoices) {
    impl.lastChoices = revision;
    notifyPropertyChanged("interface");
  }

  const auto now = std::chrono::steady_clock::now();
  if (now < impl.nextStatus)
    return;
  impl.nextStatus = now + kStatusInterval;
  std::string text = impl.recorder.status();
  if (text != impl.lastStatus) {
    impl.lastStatus = std::move(text);
    notifyPropertyChanged("status");
    notifyPropertyChanged("lastFile");
  }
}

PH_REGISTRATION {
  PhType<PhPcapRecorderNode>("PcapRecorderNode")
      .module("Pcap")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .method("deviceChoices", &PhPcapRecorderNode::deviceChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "path", [](const PhPcapRecorderNode &n) { return n.path(); },
          [](PhPcapRecorderNode &n, const std::string &v) { n.setPath(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "Packet capture (*.pcap)")
      .meta(PhMeta::Description,
            "The file to record to (project:// works). A take already there "
            "is kept: the next gets a number after its name.")
      .property(
          "interface", [](const PhPcapRecorderNode &n) { return n.device(); },
          [](PhPcapRecorderNode &n, const std::string &v) { n.setDevice(v); })
      .meta("options_method", "deviceChoices")
      .meta(PhMeta::Description,
            "The network interface to record from. A capture holds whatever "
            "crosses it, passwords and all: keep the filter narrow, and such "
            "files private.")
      .property(
          "filter", [](const PhPcapRecorderNode &n) { return n.filter(); },
          [](PhPcapRecorderNode &n, const std::string &v) { n.setFilter(v); })
      .meta(PhMeta::Description,
            "What to keep, as a capture filter: \"udp port 2368\". Empty "
            "keeps everything.")
      .property(
          "snapLength",
          [](const PhPcapRecorderNode &n) { return n.snapLength(); },
          [](PhPcapRecorderNode &n, int v) { n.setSnapLength(v); })
      .meta(PhMeta::Min, 64)
      .meta(PhMeta::Max, PhPcapWriter::kMaxSnapLength)
      .meta(PhMeta::Description,
            "How much of each frame to keep, in bytes. A datagram cut short "
            "cannot be played back.")
      .property(
          "promiscuous",
          [](const PhPcapRecorderNode &n) { return n.promiscuous(); },
          [](PhPcapRecorderNode &n, bool v) { n.setPromiscuous(v); })
      .meta(PhMeta::Description,
            "Also take frames addressed to other computers, where the network "
            "lets them reach this one.")
      .property(
          "bufferMegabytes",
          [](const PhPcapRecorderNode &n) { return n.bufferMegabytes(); },
          [](PhPcapRecorderNode &n, int v) { n.setBufferMegabytes(v); })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kMostBufferMegabytes)
      .meta(PhMeta::Description,
            "What the system holds while the recorder is busy. Raise it if "
            "packets are lost at high rates.")
      .property(
          "recordOnStart",
          [](const PhPcapRecorderNode &n) { return n.recordOnStart(); },
          [](PhPcapRecorderNode &n, bool v) { n.setRecordOnStart(v); })
      .property(
          "recording",
          [](const PhPcapRecorderNode &n) { return n.recording(); },
          [](PhPcapRecorderNode &n, bool v) { n.setRecording(v); })
      .meta(PhMeta::Transient, true)
      .meta(
          PhMeta::Description,
          "On starts a take; off finishes it. A scene that stops ends it too.")
      .readonly_property(
          "lastFile", [](const PhPcapRecorderNode &n) { return n.lastFile(); })
      .meta(PhMeta::Transient, true)
      .readonly_property("status",
                         [](const PhPcapRecorderNode &n) { return n.status(); })
      .meta(PhMeta::Transient, true);
}
