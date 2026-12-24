#pragma once

#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Finds the beat of music (PhBeatTracker): its tempo, a pulse on each beat, and
// how far into it the music is. It knows when the next one comes, so that it
// can also tell of it early, for a lamp that is late.
//
// It takes either kind of sound there is in a graph, as an Audio Spectrum does.
class PH_API PhBeatTrackerNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhBeatTrackerNode();
  ~PhBeatTrackerNode() override;

  // Beats a minute.
  double slowest() const;
  void setSlowest(double tempo);
  double fastest() const;
  void setFastest(double tempo);
  // How long before a beat it tells of it, in seconds.
  double ahead() const;
  void setAhead(double seconds);
  // Whether the musical clock goes along with it.
  bool leads() const;
  void setLeads(bool leads);

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override;

protected:
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
};
