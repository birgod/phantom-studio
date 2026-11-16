#pragma once

#include "audio/dsp/PhAudioParameters.hpp"
#include "audio/dsp/PhAudioProcessor.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

// What a signal node is in the compiled chain. The two ends are named because
// the patch has to say where audio comes from and where it goes -- an implicit
// destination would mean adding one node could silently take the engine's mix
// away, and there would be nothing on screen saying so.
enum class PhSignalRole {
  Processor,    // reads a bus, writes a bus
  DeviceInput,  // what the rest of the engine is playing, entering the patch
  DeviceOutput, // what the device will hear
};

/**
 * @brief A node that contributes to the signal-rate chain
 *
 * The editing face of a piece of DSP. The node is what is drawn, serialized,
 * shown in the property panel and edited; the processor it builds is what the
 * audio thread runs. They are deliberately not the same object -- one lives on
 * the control thread and may allocate, the other may not, and a flattened
 * sub-graph turns many of the first into one of the second.
 *
 * `process()` stays what it is for the control-rate graph. A signal node does
 * no per-sample work there: the audio thread already has its processor.
 *
 * Ports declared with addSignalInput / addSignalOutput carry no value. They say
 * where audio goes, and connecting them is what rebuilds the chain -- which is
 * why they cannot be crossed with a control pin, `any` or not.
 */
class PH_API PhSignalGraphNode : public PhGraphNode {
public:
  PhSignalGraphNode() = default;
  explicit PhSignalGraphNode(const std::string &name) : PhGraphNode(name) {}

  // The port data type that marks a pin as carrying audio rather than a value.
  static constexpr const char *kSignalType = "signal";

  // Control thread, while the chain is being compiled. Build a processor
  // carrying a snapshot of whatever the node is currently set to; null
  // contributes nothing, which is what a node with no work to do should say.
  //
  // `setup` is what the processor will be prepared with, bus widths included,
  // so a node that has to size something to the speaker layout can. It is
  // passed rather than remembered because outputChannels() is asked first and
  // depending on that order would be a rule nobody could see.
  //
  // Called again on every rebuild, so this must not hand out a processor the
  // audio thread might still be running.
  virtual std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const = 0;

  // Where this node sits in the compiled chain. The two device roles build no
  // processor: they name a bus the chain already has.
  virtual PhSignalRole signalRole() const { return PhSignalRole::Processor; }

  // How wide this node's output is, given what reaches it and what the device
  // wants. Passing the width through is what an effect does; a tone generator
  // says one, a spatialiser says as many as there are speakers.
  virtual int outputChannels(int inputChannels, int deviceChannels) const {
    (void)deviceChannels;
    return inputChannels;
  }

  // Numbers the processor reads every block. A node that has these can change
  // what it sounds like without the chain being rebuilt -- which is the only
  // way a value that moves every frame, like a position, can be followed at
  // all. Null means every change goes through a rebuild instead.
  virtual std::shared_ptr<const PhAudioParameters> parameters() const {
    return nullptr;
  }

  // Anything that changes what createProcessor() would build. Mixed into the
  // chain signature, so editing a value actually reaches the audio thread.
  //
  // Rebuilding a whole chain to change a number is the blunt version of this;
  // the parameter block in PhAudioProcessBlock is the one that does not stop to
  // recompile, and a node that uses it can leave this at zero.
  virtual uint64_t processorSignature() const { return 0; }

protected:
  PhGraphPort *addSignalInput(const std::string &name) {
    return addDataInput(name, kSignalType);
  }
  PhGraphPort *addSignalOutput(const std::string &name) {
    return addDataOutput(name, kSignalType);
  }
};
