#include "graph/nodes/signal/PhSignalDeviceInputNode.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioInputBridge.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhMicrophoneResource.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>
#include <vector>

namespace {

class DeviceInputProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<PhAudioInputBridge> _bridge;
  std::vector<float> _staged; // interleaved, as the bridge gives it

public:
  explicit DeviceInputProcessor(std::shared_ptr<PhAudioInputBridge> bridge)
      : _bridge(std::move(bridge)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _staged.assign(static_cast<size_t>(std::max(1, setup.blockSize)) *
                       std::max(1, setup.outputChannels),
                   0.0f);
  }

  // The one that has been listening has the sound in hand.
  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<DeviceInputProcessor *>(&previous))
      _bridge.swap(from->_bridge);
  }

  void process(const PhAudioProcessBlock &block) override {
    const int channels = block.outputChannels;
    const int frames =
        channels > 0 ? std::min(block.frames,
                                static_cast<int>(_staged.size()) / channels)
                     : 0;
    const int given = _bridge->read(_staged.data(), frames, channels);
    for (int c = 0; c < channels; ++c)
      for (int f = 0; f < block.frames; ++f)
        block.output[c][f] = f < given ? _staged[f * channels + c] : 0.0f;
  }
};

} // namespace

struct PhSignalDeviceInputNode::Impl {
  // Held, not enabled: enabling it would start its own tap for the graph,
  // which nothing here reads.
  PhRef<PhMicrophoneResource> input;
  float latency = 0.02f;
  // What the processors listen with. ⚠️ Kept here so that it is closed on this
  // thread, and while the server is still there: a chain is let go of when the
  // audio thread is done with it.
  std::vector<std::shared_ptr<PhAudioInputBridge>> bridges;

  // Whether one is out of use, no processor having it any more.
  void prune() {
    std::erase_if(bridges, [](const auto &bridge) {
      if (bridge.use_count() > 1)
        return false;
      bridge->close();
      return true;
    });
  }
  void close() {
    for (const auto &bridge : bridges)
      bridge->close();
    bridges.clear();
  }
};

PhSignalDeviceInputNode::PhSignalDeviceInputNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Audio Input");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addSignalOutput("out");
}

PhSignalDeviceInputNode::~PhSignalDeviceInputNode() { _impl->close(); }

PhRef<PhMicrophoneResource> PhSignalDeviceInputNode::input() const {
  return _impl->input.shared();
}
void PhSignalDeviceInputNode::setInput(PhRef<PhMicrophoneResource> input) {
  if (_impl->input.shared() == input.shared())
    return;
  _impl->input = input.shared();
  notifyPropertyChanged("input");
}

float PhSignalDeviceInputNode::latency() const { return _impl->latency; }
void PhSignalDeviceInputNode::setLatency(float seconds) {
  seconds = std::isfinite(seconds) ? std::clamp(seconds, 0.001f, 1.0f) : 0.02f;
  if (_impl->latency == seconds)
    return;
  _impl->latency = seconds;
  for (const auto &bridge : _impl->bridges)
    bridge->setTargetLatency(seconds);
  notifyPropertyChanged("latency");
}

void PhSignalDeviceInputNode::process() { _impl->prune(); }

void PhSignalDeviceInputNode::onStop() { _impl->close(); }

std::unique_ptr<PhAudioProcessor>
PhSignalDeviceInputNode::createProcessor(const PhAudioProcessSetup &) const {
  auto bridge = std::make_shared<PhAudioInputBridge>();
  auto *resource = _impl->input.get();
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (resource && server) {
    bridge->setTargetLatency(_impl->latency);
    bridge->open(*server, resource->id(), resource->channel(),
                 resource->channels(), false);
    _impl->bridges.push_back(bridge);
  }
  return std::make_unique<DeviceInputProcessor>(std::move(bridge));
}

int PhSignalDeviceInputNode::outputChannels(int, int) const {
  const auto *resource = _impl->input.get();
  return resource ? std::max(1, resource->channels()) : 1;
}

// Which input it is and which of its channels: another one is listened to anew.
uint64_t PhSignalDeviceInputNode::processorSignature() const {
  const auto *resource = _impl->input.get();
  if (!resource)
    return 0;
  uint64_t seed = std::hash<std::string>{}(resource->id());
  seed = seed * 1099511628211ull + static_cast<uint64_t>(resource->channel());
  return seed * 1099511628211ull + static_cast<uint64_t>(resource->channels());
}

PH_REGISTRATION {
  PhType<PhSignalDeviceInputNode>("SignalDeviceInputNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A microphone or a line, straight into the patch: it is heard "
                "only where the patch sends it.")
      .property("input", &PhSignalDeviceInputNode::input,
                &PhSignalDeviceInputNode::setInput)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::Description,
            "A microphone asset, which says which channels of its device it "
            "is.")
      .property("latency", &PhSignalDeviceInputNode::latency,
                &PhSignalDeviceInputNode::setLatency)
      .meta(PhMeta::Description,
            "How much is kept in hand when the input is another device than "
            "the output. On the same device there is nothing to wait for.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.001);
}
