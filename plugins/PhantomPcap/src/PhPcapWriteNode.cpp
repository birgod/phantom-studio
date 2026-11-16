#include "PhPcapWriteNode.hpp"

#include <reflection/PhReflection.hpp>
#include <reflection/PhVariant.hpp>
#include "PhPcapGraph.hpp"
#include "PhPcapRecorder.hpp"

#include <algorithm>
#include <chrono>
#include <format>

namespace {
// The status holds running counts: the panel need not be told of every message.
constexpr auto kStatusInterval = std::chrono::milliseconds(250);
} // namespace

struct PhPcapWriteNode::Impl {
  PhPcapRecorder recorder;
  std::string path;
  int channel = 9000;
  bool recordOnStart = false;
  bool wasActive = false;
  // Pulsed with no take running: a graph wired up and never started says so.
  uint64_t ignored = 0;

  uint64_t lastRecord = 0;
  uint64_t lastStop = 0;
  uint64_t lastWrite = 0;
  std::string lastStatus;
  std::chrono::steady_clock::time_point nextStatus{};
};

PhPcapWriteNode::PhPcapWriteNode() : _impl(std::make_unique<Impl>()) {
  setName("Pcap Write");
  // Every step rather than on each pulse, so what is reported stays current:
  // the executor hands such a node all its pulses as it runs.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("record");
  addExecInput("stop");
  addExecInput("write");
  addInput("data", "string");
  addOutput("recording", "bool");
  addOutput("messages", "number");
  addOutput("lost", "number");
}

PhPcapWriteNode::~PhPcapWriteNode() = default;

std::string PhPcapWriteNode::path() const { return _impl->path; }
void PhPcapWriteNode::setPath(const std::string &path) {
  if (_impl->path == path)
    return;
  _impl->path = path;
  notifyPropertyChanged("path");
}

int PhPcapWriteNode::channel() const { return _impl->channel; }
void PhPcapWriteNode::setChannel(int channel) {
  const int kept = std::clamp(channel, 1, 65535);
  if (_impl->channel == kept)
    return;
  _impl->channel = kept;
  notifyPropertyChanged("channel");
}

bool PhPcapWriteNode::recordOnStart() const { return _impl->recordOnStart; }
void PhPcapWriteNode::setRecordOnStart(bool recordOnStart) {
  if (_impl->recordOnStart == recordOnStart)
    return;
  _impl->recordOnStart = recordOnStart;
  notifyPropertyChanged("recordOnStart");
}

bool PhPcapWriteNode::recording() const { return _impl->recorder.isActive(); }
void PhPcapWriteNode::setRecording(bool recording) {
  if (_impl->recorder.isActive() == recording)
    return;
  if (recording) {
    PhPcapRecorder::Settings settings;
    settings.path = _impl->path;
    settings.source = PhPcapRecorder::Source::Messages;
    _impl->ignored = 0;
    _impl->recorder.start(settings);
  } else {
    _impl->recorder.stop();
  }
  notifyPropertyChanged("recording");
}

std::string PhPcapWriteNode::lastFile() const { return _impl->recorder.file(); }

std::string PhPcapWriteNode::status() const {
  std::string text = _impl->recorder.status();
  if (_impl->ignored > 0)
    text += std::format(" {} written while not recording, and not kept.",
                        _impl->ignored);
  return text;
}

void PhPcapWriteNode::onUnload() { _impl->recorder.close(); }

void PhPcapWriteNode::onStart() {
  if (_impl->recordOnStart)
    setRecording(true);
}

void PhPcapWriteNode::onStop() { setRecording(false); }

void PhPcapWriteNode::process() {
  Impl &impl = *_impl;
  const bool writing = phPcapPulsed(*this, "write", impl.lastWrite);
  const auto write = [&] {
    auto *input = findInput("data");
    if (!input || !input->value().isValid())
      return; // nothing to write is not a message lost
    const std::string data = input->value().toString();
    impl.recorder.writeMessage(static_cast<uint16_t>(impl.channel), data.data(),
                               data.size());
  };

  // A message pulsed along with `stop` is the last of that take, and one pulsed
  // along with `record` the first of the next.
  const bool intoThisTake = writing && recording();
  if (intoThisTake)
    write();
  if (phPcapPulsed(*this, "stop", impl.lastStop))
    setRecording(false);
  if (phPcapPulsed(*this, "record", impl.lastRecord))
    setRecording(true);
  if (writing && !intoThisTake) {
    if (recording())
      write();
    else
      ++impl.ignored;
  }

  const bool active = recording();
  if (auto *port = findOutput("recording"))
    port->setValue(PhVariant(active));
  if (auto *port = findOutput("messages"))
    port->setValue(PhVariant(double(impl.recorder.packets())));
  if (auto *port = findOutput("lost"))
    port->setValue(PhVariant(double(impl.recorder.dropped())));

  // It can end by itself: a full disk.
  if (active != impl.wasActive) {
    impl.wasActive = active;
    notifyPropertyChanged("recording");
  }

  const auto now = std::chrono::steady_clock::now();
  if (now < impl.nextStatus)
    return;
  impl.nextStatus = now + kStatusInterval;
  std::string text = status();
  if (text != impl.lastStatus) {
    impl.lastStatus = std::move(text);
    notifyPropertyChanged("status");
    notifyPropertyChanged("lastFile");
  }
}

PH_REGISTRATION {
  PhType<PhPcapWriteNode>("PcapWriteNode")
      .module("Pcap")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .property(
          "path", [](const PhPcapWriteNode &n) { return n.path(); },
          [](PhPcapWriteNode &n, const std::string &v) { n.setPath(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "Packet capture (*.pcap)")
      .meta(PhMeta::Description,
            "The file to write to (project:// works). A take already there is "
            "kept: the next gets a number after its name.")
      .property(
          "channel", [](const PhPcapWriteNode &n) { return n.channel(); },
          [](PhPcapWriteNode &n, int v) { n.setChannel(v); })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "The UDP port each message is recorded as going to, and so where a "
            "Pcap Player sends it.")
      .property(
          "recordOnStart",
          [](const PhPcapWriteNode &n) { return n.recordOnStart(); },
          [](PhPcapWriteNode &n, bool v) { n.setRecordOnStart(v); })
      .property(
          "recording", [](const PhPcapWriteNode &n) { return n.recording(); },
          [](PhPcapWriteNode &n, bool v) { n.setRecording(v); })
      .meta(PhMeta::Transient, true)
      .meta(
          PhMeta::Description,
          "On starts a take; off finishes it. A scene that stops ends it too.")
      .readonly_property("lastFile",
                         [](const PhPcapWriteNode &n) { return n.lastFile(); })
      .meta(PhMeta::Transient, true)
      .readonly_property("status",
                         [](const PhPcapWriteNode &n) { return n.status(); })
      .meta(PhMeta::Transient, true);
}
