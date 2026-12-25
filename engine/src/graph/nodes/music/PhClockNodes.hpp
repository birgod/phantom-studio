#pragma once

#include "audio/PhMusicalScale.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Leads the musical clock (PhMusicalClock), of which there is one: its tempo,
// its time signature, and when it plays. One pulse that starts it and a player
// starts both on one sample.
//
// Pulses at `tap`, in time with the music, set the tempo (PhTapTempo): a tap a
// beat. One at `rewind` on the first beat of a bar puts the bars there too.
// With a `quantize`, a stop and a rewind wait for the next such line.
class PH_API PhClockControlNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhClockControlNode();
  ~PhClockControlNode() override;

  double tempo() const;
  void setTempo(double tempo);
  int beatsPerBar() const;
  void setBeatsPerBar(int beats);
  int beatUnit() const;
  void setBeatUnit(int unit);
  // What it is in: 0 is C, 11 is B.
  int root() const;
  void setRoot(int root);
  PhMusicalScale scale() const;
  void setScale(PhMusicalScale scale);
  bool playOnStart() const;
  void setPlayOnStart(bool playOnStart);
  // A length of the music ("1 bar"), or nothing: at once.
  const std::string &quantize() const;
  void setQuantize(const std::string &quantize);
  std::string quantizeOptions() const;

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};

// Where the music is, for whatever is to move with it.
class PH_API PhClockNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhClockNode();
  ~PhClockNode() override;

  // How often `ticked` fires (PhMusicalLength).
  const std::string &every() const;
  void setEvery(const std::string &every);
  std::string everyOptions() const;

  void process() override;

protected:
  void onStart() override;
};

// A length of the music in seconds, for whatever takes a time: a Timer, a
// Delay Line, a Tween. It follows the tempo.
class PH_API PhNoteDurationNode : public PhGraphNode {
private:
  std::string _length = "1/8";

public:
  PhNoteDurationNode();

  const std::string &length() const { return _length; }
  void setLength(const std::string &length);
  std::string lengthOptions() const;

  void process() override;
};
