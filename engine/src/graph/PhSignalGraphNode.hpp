#pragma once

#include "audio/dsp/PhAudioParameters.hpp"
#include "audio/dsp/PhAudioProcessor.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>

// What a signal node is in the compiled chain. The two ends are named because
// the patch has to say where audio comes from and where it goes -- an implicit
// destination would mean adding one node could silently take the engine's mix
// away, and there would be nothing on screen saying so.
enum class PhSignalRole {
  Processor,    // reads a bus, writes a bus
  DeviceInput,  // what else is on the bus, entering the patch
  DeviceOutput, // what the bus is given
};

// The two halves of a node that a loop runs through
// (PhSignalGraphNode::createLoopEnds).
struct PhSignalLoopEnds {
  // Before the loop; given every signal input but the first.
  std::unique_ptr<PhAudioProcessor> read;
  // After it; given the first, and has no output.
  std::unique_ptr<PhAudioProcessor> write;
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
 * where audio goes. Each is a pin of the processor's own (PhAudioPort), in the
 * order they are declared: what is wired to one is not heard on another, and
 * several wires into one are summed. Connecting them is what rebuilds the
 * chain -- which is why they cannot be crossed with a control pin, `any` or
 * not.
 */
class PH_API PhSignalGraphNode : public PhGraphNode {
public:
  PhSignalGraphNode() = default;
  explicit PhSignalGraphNode(const std::string &name) : PhGraphNode(name) {}

  // The port data type that marks a pin as carrying audio rather than a value.
  static constexpr const char *kSignalType = "signal";
  // And one that carries what is played (PhAudioEvent): notes, knobs, each at
  // its sample.
  static constexpr const char *kEventsType = "events";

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
  //
  // For a node with several inputs, `inputChannels` is the first's: a key or a
  // modulation does not widen what it is applied to.
  virtual int outputChannels(int inputChannels, int deviceChannels) const {
    (void)deviceChannels;
    return inputChannels;
  }
  // The same for a node whose outputs differ, or that is as wide as the widest
  // of what reaches it: `inputs` is the width at each signal input.
  virtual int outputPortChannels(int output, std::span<const int> inputs,
                                 int deviceChannels) const {
    (void)output;
    return outputChannels(inputs.empty() ? deviceChannels : inputs.front(),
                          deviceChannels);
  }

  // Whether a loop may run through this node's first signal input, which it
  // then holds back by a block or more (a delay line). A chain runs a block at
  // a time, so a loop with no such node in it means nothing.
  virtual bool canCloseLoop() const { return false; }
  // Asked in place of createProcessor() when one does: the two ends share what
  // is held, one giving what the last blocks left and one keeping this one's.
  virtual PhSignalLoopEnds
  createLoopEnds(const PhAudioProcessSetup & /*setup*/) const {
    return {};
  }

  // By how many frames what it gives is later than what it was given: it looks
  // at a stretch of sound before it says anything. What is wired around it is
  // held back by as much, so that both are heard at once. Mixed into
  // processorSignature() where it can change.
  virtual int latency(const PhAudioProcessSetup & /*setup*/) const { return 0; }

  // Whether it works for what it hears rather than for what it gives: a
  // recorder, a meter. Such a node runs with nothing wired to its outputs,
  // which is all that would otherwise bring it into the chain.
  virtual bool isListener() const { return false; }

  // Why there cannot be one for each voice of a Voices, empty when there can.
  virtual std::string whyNotVoice() const { return {}; }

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
  // Counted apart from the signal pins (PhAudioProcessBlock::eventsIn).
  PhGraphPort *addEventInput(const std::string &name) {
    return addDataInput(name, kEventsType);
  }
  PhGraphPort *addEventOutput(const std::string &name) {
    return addDataOutput(name, kEventsType);
  }
};
