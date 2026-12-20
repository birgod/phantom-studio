#include "graph/nodes/audio/PhMicrophoneNode.hpp"

#include "audio/PhAudioBuffer.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhMicrophoneResource.hpp"

struct PhMicrophoneNode::Impl {
  PhRef<PhMicrophoneResource> microphone;
};

PhMicrophoneNode::PhMicrophoneNode() : _impl(std::make_unique<Impl>()) {
  setName("Microphone");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("audio", "audio");
  addOutput("capturing", "bool");
}

PhMicrophoneNode::~PhMicrophoneNode() = default;

PhRef<PhMicrophoneResource> PhMicrophoneNode::microphone() const {
  return _impl->microphone.shared();
}

void PhMicrophoneNode::setMicrophone(PhRef<PhMicrophoneResource> microphone) {
  if (_impl->microphone.shared() == microphone.shared())
    return;
  _impl->microphone = microphone.shared();
  notifyPropertyChanged("microphone");
}

void PhMicrophoneNode::process() {
  auto outs = outputs();
  if (auto *mic = _impl->microphone.get()) {
    auto block = mic->acquireAudioBuffer();
    if (!outs.empty())
      outs[0]->setValue(block ? PhVariant(block) : PhVariant());
    if (outs.size() > 1)
      outs[1]->setValue(PhVariant(mic->isCapturing()));
  } else {
    if (!outs.empty())
      outs[0]->setValue(PhVariant());
    if (outs.size() > 1)
      outs[1]->setValue(PhVariant(false));
  }
}

PH_REGISTRATION {
  PhType<PhMicrophoneNode>("MicrophoneNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Audio")
      .type_meta(PhMeta::LiveOnly)
      .property("microphone", &PhMicrophoneNode::microphone,
                &PhMicrophoneNode::setMicrophone);
}
