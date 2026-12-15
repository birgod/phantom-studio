#include "PhPcapRecorderNode.hpp"

#include <reflection/PhReflection.hpp>
#include <reflection/PhVariant.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include "PhPcapDeviceList.hpp"
#include "PhPcapGraph.hpp"
#include "PhPcapRecorder.hpp"
#include "PhPcapWriter.hpp"

#include <algorithm>
#include <chrono>

namespace {
// The status holds running counts: the panel need not be told of every packet.
constexpr auto kStatusInterval = std::chrono::milliseconds(250);
constexpr int kMegabyte = 1024 * 1024;
constexpr int kMostBufferMegabytes = 2047; // libpcap's size is an int of bytes
} // namespace

struct PhPcapRecorderNode::Impl {
  PhPcapRecorder recorder;
  PhPcapDeviceList devices;
  PhPcapRecorder::Settings settings;
  PhPcapRecordSource source = PhPcapRecordSource::Interface;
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
    settings.source = source == PhPcapRecordSource::Interface
                          ? PhPcapRecorder::Source::Interface
                          : PhPcapRecorder::Source::EngineUdp;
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

PhPcapRecordSource PhPcapRecorderNode::source() const { return _impl->source; }
void PhPcapRecorderNode::setSource(PhPcapRecordSource source) {
  if (_impl->source == source)
    return;
  _impl->source = source;
  if (source == PhPcapRecordSource::Interface)
    _impl->devices.refresh();
  notifyPropertyChanged("source");
}

std::string PhPcapRecorderNode::ports() const { return _impl->settings.ports; }
void PhPcapRecorderNode::setPorts(const std::string &ports) {
  if (_impl->settings.ports == ports)
    return;
  _impl->settings.ports = ports;
  notifyPropertyChanged("ports");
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

// Nothing is asked of Npcap for a node that is not going to use it.
std::string PhPcapRecorderNode::deviceChoices() const {
  return _impl->source == PhPcapRecordSource::Interface
             ? _impl->devices.choices(_impl->settings.device)
             : std::string("\tChoose an interface");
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
void PhPcapRecorderNode::onLoad() {
  if (_impl->source == PhPcapRecordSource::Interface)
    _impl->devices.refresh();
}
void PhPcapRecorderNode::onUnload() { _impl->recorder.close(); }

void PhPcapRecorderNode::onStart() {
  if (_impl->recordOnStart)
    setRecording(true);
}

void PhPcapRecorderNode::onStop() { setRecording(false); }

void PhPcapRecorderNode::process() {
  Impl &impl = *_impl;
  // In that order, so a stop and a record pulsed together end up recording.
  if (phPcapPulsed(*this, "stop", impl.lastStop))
    setRecording(false);
  if (phPcapPulsed(*this, "record", impl.lastRecord))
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
  // Stored in projects by name, so new values are appended, never inserted.
  PhEnum<PhPcapRecordSource>("PcapRecordSource")
      .module("Pcap")
      .value("Interface", PhPcapRecordSource::Interface)
      .value("Engine", PhPcapRecordSource::Engine);

  constexpr int kInterface = static_cast<int>(PhPcapRecordSource::Interface);
  constexpr int kEngine = static_cast<int>(PhPcapRecordSource::Engine);

  PhType<PhPcapRecorderNode>("PcapRecorderNode")
      .module("Pcap")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::LiveOnly, true)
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
      .property("source", &PhPcapRecorderNode::source,
                &PhPcapRecorderNode::setSource)
      .meta(PhMeta::Description,
            "Interface records what crosses a network interface, which takes "
            "Npcap on Windows. Engine records the UDP this program receives on "
            "the ports named, and takes nothing: but not what a device's own "
            "SDK receives for itself.")
      .property(
          "ports", [](const PhPcapRecorderNode &n) { return n.ports(); },
          [](PhPcapRecorderNode &n, const std::string &v) { n.setPorts(v); })
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, kEngine)
      .meta(
          PhMeta::Description,
          "The UDP ports to record: \"9000, 6454\". Listeners in this program "
          "go on hearing them. Any other socket on the same port is another "
          "matter: whichever opened it first gets the datagrams, so record a "
          "device whose SDK has a socket of its own from an interface instead.")
      .property(
          "interface", [](const PhPcapRecorderNode &n) { return n.device(); },
          [](PhPcapRecorderNode &n, const std::string &v) { n.setDevice(v); })
      .meta("options_method", "deviceChoices")
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, kInterface)
      .meta(PhMeta::Description,
            "The network interface to record from. A capture holds whatever "
            "crosses it, passwords and all: keep the filter narrow, and such "
            "files private.")
      .property(
          "filter", [](const PhPcapRecorderNode &n) { return n.filter(); },
          [](PhPcapRecorderNode &n, const std::string &v) { n.setFilter(v); })
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, kInterface)
      .meta(PhMeta::Description,
            "What to keep, as a capture filter: \"udp port 2368\". Empty "
            "keeps everything.")
      .property(
          "snapLength",
          [](const PhPcapRecorderNode &n) { return n.snapLength(); },
          [](PhPcapRecorderNode &n, int v) { n.setSnapLength(v); })
      .meta(PhMeta::Min, 64)
      .meta(PhMeta::Max, PhPcapWriter::kMaxSnapLength)
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, kInterface)
      .meta(PhMeta::Description,
            "How much of each frame to keep, in bytes. A datagram cut short "
            "cannot be played back.")
      .property(
          "promiscuous",
          [](const PhPcapRecorderNode &n) { return n.promiscuous(); },
          [](PhPcapRecorderNode &n, bool v) { n.setPromiscuous(v); })
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, kInterface)
      .meta(PhMeta::Description,
            "Also take frames addressed to other computers, where the network "
            "lets them reach this one.")
      .property(
          "bufferMegabytes",
          [](const PhPcapRecorderNode &n) { return n.bufferMegabytes(); },
          [](PhPcapRecorderNode &n, int v) { n.setBufferMegabytes(v); })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kMostBufferMegabytes)
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, kInterface)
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
