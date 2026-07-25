#include "PhMicrophoneNode.hpp"
#include "PhAudioBuffer.hpp"
#include "PhGraphPort.hpp"
#include "PhMicrophoneResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"

struct PhMicrophoneNode::Impl {
  PhResourceRef<PhMicrophoneResource> microphone;
};

PhMicrophoneNode::PhMicrophoneNode() : _impl(std::make_unique<Impl>()) {
  setName("Microphone");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("audio", "audio");
  addOutput("capturing", "bool");
}

PhMicrophoneNode::~PhMicrophoneNode() = default;

PhSharedRef<PhMicrophoneResource> PhMicrophoneNode::microphone() const {
  return _impl->microphone.shared();
}

void PhMicrophoneNode::setMicrophone(
    PhSharedRef<PhMicrophoneResource> microphone) {
  if (_impl->microphone.shared() == microphone.shared())
    return;
  _impl->microphone.set(microphone.shared());
  notifyPropertyChanged("microphone");
}

void PhMicrophoneNode::onLoad() { _impl->microphone.setActive(true); }
void PhMicrophoneNode::onUnload() { _impl->microphone.setActive(false); }

void PhMicrophoneNode::process() {
  auto outs = getOutputs();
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
  PhType<PhMicrophoneNode>("PhMicrophoneNode")
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Audio")
      .property("microphone", &PhMicrophoneNode::microphone,
                &PhMicrophoneNode::setMicrophone);
}
