#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Audio as a list of numbers, for the nodes that work on lists, and a list as
// audio. A block at a time, as a graph sees it: not for what has to sound
// without a gap, which signal nodes are for.

// The samples of one channel, from a time on.
class PH_API PhAudioToListNode : public PhGraphNode {
private:
  int _channel = 0;

public:
  // More than this many are left out.
  static constexpr int kMost = 1 << 20;

  PhAudioToListNode();

  // 1 is the first; 0 is the middle of all of them.
  int channel() const { return _channel; }
  void setChannel(int channel);

  void process() override;
};

// A list of numbers is one channel. A list of lists has one for each, as long
// as the longest.
class PH_API PhListToAudioNode : public PhGraphNode {
private:
  int _sampleRate = 48000;

public:
  PhListToAudioNode();

  int sampleRate() const { return _sampleRate; }
  void setSampleRate(int rate);

  void process() override;
};
