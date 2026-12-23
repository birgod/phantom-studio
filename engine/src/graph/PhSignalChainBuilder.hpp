#pragma once

#include "audio/dsp/PhAudioChain.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhContainerNode;
class PhGraphContainer;

/**
 * @brief What compiling the signal nodes of a container produced
 *
 * `chain` is null only when the graph cannot be compiled at all, and `error`
 * says why: a group that cannot be folded, or a loop with no node in it that
 * holds its sound back (PhSignalGraphNode::canCloseLoop).
 *
 * A patch with no output node compiles to an empty program rather than an
 * error. That is what leaves the engine's own mix alone until something says
 * where audio should go.
 */
struct PhSignalChainBuild {
  std::unique_ptr<PhAudioChain> chain;
  uint64_t signature = 0;
  // Frames between a sound's coming in and its going out: those of the slowest
  // way through it.
  int latency = 0;
  std::string error;
};

/**
 * @brief Compile the signal-connected nodes of a container into a chain
 *
 * Max rebuilds its DSP chain when the patch changes; this is that compile. The
 * result is one flat, immutable object to hand to the audio thread, and the
 * mapping is many nodes to possibly fewer processors -- a node contributing
 * nothing simply is not there.
 *
 * A group's nodes are in it as if they were here, but for one that is all
 * per-sample operators, which is folded into one processor.
 *
 * What is compiled is what reaches the outputs of one bus, as `setup` says it
 * is: a patch that plays to several is a chain for each (phSignalBuses).
 */
//
// Where a sound goes two ways and one of them is slower
// (PhSignalGraphNode::latency), the other is held back, and so is what is
// played. Nothing in a loop is: it would be a longer one. `latency` is how late
// it is to be at least, for a patch whose other buses are.
PH_API PhSignalChainBuild phBuildSignalChain(const PhGraphContainer &container,
                                             const PhAudioProcessSetup &setup,
                                             const std::string &bus = {},
                                             int latency = 0);

// Tell the outputs to `bus` how late they are heard.
PH_API void phShowSignalLatency(const PhGraphContainer &container,
                                const std::string &bus, double seconds);

// The buses the outputs of a container name, each once; the master mix when it
// has none but something in it listens. Empty when there is nothing to run.
//
// What listens runs with the first of them.
PH_API std::vector<std::string>
phSignalBuses(const PhGraphContainer &container);

// Why these cannot be the contents of a voice (PhVoicesNode); empty when they
// can. What listens, or has the bus, is there once and not for each note.
PH_API std::string phWhyNotVoice(const PhGraphContainer &container);
// And why this cannot work on spectra (PhSpectralNode): sound itself, and what
// is played, stay outside.
PH_API std::string phWhyNotSpectral(const PhContainerNode &group);

/**
 * @brief A cheap hash of the signal topology and what each node is set to
 *
 * Compared against the last one to decide whether the chain needs rebuilding.
 * Derived by walking rather than by a flag someone has to remember to set:
 * a missed flag is a graph that quietly keeps playing the old patch, and there
 * is no way to notice from the failing side.
 */
PH_API uint64_t phSignalChainSignature(const PhGraphContainer &container);
