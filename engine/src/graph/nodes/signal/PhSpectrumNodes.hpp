#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <atomic>
#include <memory>
#include <span>

// What there is for a spectrum, in a Spectral (PhSpectralNode). Elsewhere they
// give silence, and say so.
class PH_API PhSpectrumNode : public PhSignalSettingsNode {
private:
  mutable std::atomic<bool> _astray{false};

public:
  using PhSignalSettingsNode::PhSignalSettingsNode;

  PhDiagnostic status() const;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const final;

protected:
  virtual std::unique_ptr<PhAudioProcessor>
  createSpectral(const PhAudioProcessSetup &setup) const = 0;
};

// How loud each frequency is, and where in its round it is.
class PH_API PhSpectrumSplitNode : public PhSpectrumNode {
public:
  PhSpectrumSplitNode();
  int outputPortChannels(int port, std::span<const int> inputs,
                         int deviceChannels) const override;

protected:
  std::unique_ptr<PhAudioProcessor>
  createSpectral(const PhAudioProcessSetup &setup) const override;
};

// The spectrum that is so loud, and so far round.
class PH_API PhSpectrumJoinNode : public PhSpectrumNode {
public:
  PhSpectrumJoinNode();
  int outputPortChannels(int port, std::span<const int> inputs,
                         int deviceChannels) const override;

protected:
  std::unique_ptr<PhAudioProcessor>
  createSpectral(const PhAudioProcessSetup &setup) const override;
};

// Which frequency each sample is.
class PH_API PhSpectrumBinsNode : public PhSpectrumNode {
public:
  PhSpectrumBinsNode();
  int outputPortChannels(int port, std::span<const int> inputs,
                         int deviceChannels) const override;

protected:
  std::unique_ptr<PhAudioProcessor>
  createSpectral(const PhAudioProcessSetup &setup) const override;
};

// Each frequency on its way to how loud it is now: what flickers is steadied,
// and a sound dies away.
class PH_API PhSpectrumSmoothNode : public PhSpectrumNode {
public:
  PhSpectrumSmoothNode();

  float rise() const { return setting(0); }
  void setRise(float seconds) { setSetting(0, seconds, 0.0f, 60.0f, "rise"); }
  float fall() const { return setting(1); }
  void setFall(float seconds) { setSetting(1, seconds, 0.0f, 60.0f, "fall"); }

protected:
  std::unique_ptr<PhAudioProcessor>
  createSpectral(const PhAudioProcessSetup &setup) const override;
};

// A sound held as it is at one moment, for as long as wanted.
class PH_API PhSpectrumFreezeNode : public PhSpectrumNode {
public:
  PhSpectrumFreezeNode();

  bool freeze() const { return setting(0) != 0.0f; }
  void setFreeze(bool freeze) {
    setSetting(0, freeze ? 1.0f : 0.0f, 0.0f, 1.0f, "freeze");
  }

  int outputPortChannels(int port, std::span<const int> inputs,
                         int deviceChannels) const override;

protected:
  std::unique_ptr<PhAudioProcessor>
  createSpectral(const PhAudioProcessSetup &setup) const override;
};
